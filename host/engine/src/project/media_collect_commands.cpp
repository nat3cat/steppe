// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// project.media.collect (docs/specs/project-transfer.md): copies the recordings that lie
// outside the project folder into it. A check writes nothing; an approved write puts each copy at
// exactly the name the check gave, then relinks the sources in one edit that can be replayed and
// undone. The original files, other branches and earlier versions stay as they are.
#include <map>
#include <set>

#include "commands/command_helpers.h"
#include "music/music_hash.h"
#include "project/media_collect_plan.h"
#include "project/media_files.h"
#include "project/media_import.h"
#include "project/new_media.h"
#include "supple/base/sha256.h"
#include "supple/model/schemas.h"

namespace supple::engine {
namespace {
namespace plan = media_collect;
using json::Value;
using music_code::hashArg;

constexpr const char* kCommand = "project.media.collect";

struct Options {
    bool dry = true, job = false;
    std::optional<std::string> expected;
};
struct Commit {
    std::vector<plan::Link> links;
};

schema::Schema<Options> optionsSchema() {
    return schema::object<Options>("project_media_collect")
        .field(
            "dry_run", &Options::dry,
            schema::boolean().doc("Check without writing. Set false with expect_hash to copy and "
                                  "relink exactly the approved plan."))
        .defaultValue(true)
        .field("expect_hash", &Options::expected,
               hashArg("The plan_hash from a successful check of this project."))
        .field("job", &Options::job,
               schema::boolean().doc("Answer {job} at once and work in the background: job.status "
                                     "has the reply, job.cancel stops it."))
        .defaultValue(false)
        .build();
}
const schema::Schema<Commit>& commitSchema() {
    using plan::Link;
    static const auto schema = [] {
        auto link = schema::object<Link>("project_media_link")
                        .field("source", &Link::source, model::idSchema())
                        .field("from", &Link::from, schema::string().minLength(1))
                        .field("to", &Link::to, schema::string().minLength(1))
                        .field("hash", &Link::hash, hashArg("The bytes both files hold."))
                        .field("other_content", &Link::otherContent,
                               schema::boolean().doc("The new file is other audio, which the "
                                                     "source describes from here on."))
                        .build();
        return schema::object<Commit>("project_media_collect_commit")
            .field("links", &Commit::links, schema::arrayOf(link).minItems(1))
            .build();
    }();
    return schema;
}

Error staleError() {
    return Error("project.stale",
                 "the active branch, its recordings or the media folder changed "
                 "since the check",
                 "/expect_hash", "check the project's media again before collecting");
}
Error commitStale() {
    return Error("project.media_stale", "a source no longer names the file the copy was made from",
                 "/links", "check the project's media again (project.media.collect)");
}

// The approved copies, each to have exactly its approved name. Nobody else finds one before the
// relink that needs it, so one that is not needed goes without anyone missing it.
Status copy(const plan::Plan& approved, NewMedia& media, const JobRun& job) {
    const auto stop = [&] { return job.cancelled(); };
    std::set<std::string> names;
    double done = 0;
    for (const auto& [from, name, hash] : approved.copies) {
        job.progress(done++ / static_cast<double>(approved.copies.size()),
                     "Copying " + from.filename().string());
        if (!names.insert(name).second) continue;  // two files with the same bytes share one
        model::MediaSource source;
        source.path = name;
        source.hash = hash;
        const auto added = media.addCopy(from, std::move(source), stop);
        if (stop()) return plan::cancelledError();
        if (!added) return added.error().code == "media.changed" ? staleError() : added.error();
    }
    return {};
}

struct Collected {
    plan::Plan plan;
    NewMedia media;
};
// The check, and with `expected` the copies it approved: an approved plan is worked out again,
// whole, and must come out the same. Away from the model thread in a job.
Result<Collected> prepare(const plan::Song& song, const std::optional<std::string>& expected,
                          NewMedia media, const JobRun& job) {
    auto checked = plan::check(song, job);
    if (!checked) return std::move(checked).error();
    Collected out{std::move(*checked), std::move(media)};
    if (!expected) return out;
    if (out.plan.report["plan_hash"] != *expected) return staleError();
    if (out.plan.blocked) return *out.plan.blocked;
    SUPPLE_TRY(copy(out.plan, out.media, job));
    return out;
}

Result<Value> publish(EngineApp& host, cmd::Dispatcher& bus, const cmd::Origin& origin,
                      Collected made) {
    Value report = std::move(made.plan.report);
    const auto links = static_cast<std::int64_t>(made.plan.links.size());
    if (links) {
        // A command of its own: replaying it needs only the project's own files.
        const auto relinked = made.media.attach(host, [&](const auto&) {
            return bus.execute(
                {plan::kCommit, plan::commitArgs(std::move(made.plan.links)), origin});
        });
        if (!relinked) {
            const auto& code = relinked.error().code;
            const bool stale =
                code == "project.media_stale" || code == "media.changed" || code == "media.moved";
            return stale ? staleError() : relinked.error();
        }
    }
    const auto created = made.media.created();
    const auto copies = static_cast<std::int64_t>(made.plan.copies.size());
    report["written"] =
        Value::object({{"copies", created}, {"reused", copies - created}, {"relinked", links}});
    report["version"] = host.head().version;
    report["unsaved"] = host.projectUnsaved();
    return report;
}

Result<Value> collect(const Options& options, Context& ctx) {
    EngineApp& host = app(ctx);
    if (!options.dry && !options.expected)
        return plan::mediaError("check the project's media before collecting", "/expect_hash",
                                "pass plan_hash as expect_hash");
    auto song = plan::songOf(host);
    if (!song) return std::move(song).error();
    const auto approved = options.dry ? std::nullopt : options.expected;
    auto work = [song = std::move(*song), approved,
                 media = NewMedia(host)](const JobRun& job) mutable {
        return prepare(song, approved, std::move(media), job);
    };
    auto finish = [&host, &bus = ctx.service<cmd::Dispatcher>(), origin = ctx.origin(),
                   dry = options.dry](Collected made) -> Result<Value> {
        if (dry) return std::move(made.plan.report);
        return publish(host, bus, origin, std::move(made));
    };
    if (options.job || ctx.canAnswerLater()) {
        auto job = startJob(ctx, std::move(work), std::move(finish), staleError());
        if (!options.job) return ctx.answerLater({.job = std::move(job)});
        return Value::object({{"job", std::move(job)}});
    }
    auto made = work({});
    if (!made) return std::move(made).error();
    return finish(std::move(*made));
}

// The edit: every link names a source that still has `from` (and either no
// digest or `hash`), and a file in the media folder that holds `hash`. Only
// the source's path (and a missing digest) change.
Result<Value> relink(const Commit& c, Context& ctx) {
    auto& host = app(ctx);
    const auto song = host.view();
    const fs::path root = host.projectDir();
    if (root.empty() || !plan::folderUnsafe(root, song.project->mediaDir).empty())
        return plan::mediaError("the media folder is not inside the project folder",
                                "/project/media_dir",
                                "save the project, then collect its media again");
    const fs::path media = host.mediaDir();
    std::map<fs::path, std::string> verified;
    Value out = Value::array();
    std::set<Id> seen;
    for (std::size_t i = 0; i < c.links.size(); ++i) {
        const auto& link = c.links[i];
        const auto at = "/links/" + std::to_string(i);
        if (!seen.insert(link.source).second)
            return plan::mediaError("a source is relinked twice", at + "/source", "list it once");
        const auto* source = song.media.find(link.source);
        const bool other = link.otherContent.value_or(false);
        if (!source || source->path != link.from ||
            (!other && !source->hash.empty() && source->hash != link.hash))
            return commitStale();
        const fs::path to(link.to);
        if (to.is_absolute() || to.has_parent_path() || to.filename() != to || to == "." ||
            to == "..")
            return plan::mediaError("a copy must be a file name in the media folder", at + "/to",
                                    "check the project's media again");
        const fs::path file = media / to;
        if (!verified.contains(file)) {
            auto id = plan::entryIdentity(file);
            if (!id || id->empty() || !detail::resolvedInside(root, file)) return commitStale();
            auto bytes = host.knownHashes().of(file);
            if (!bytes) return bytes.error();
            verified[file] = *bytes;
        }
        if (verified[file] != link.hash) return commitStale();
        std::optional<audio::FileInfo> info;
        if (other) {
            auto read = host.knownHashes().inspect(file);
            if (!read) return read.error();
            info = *read;
        }
        host.txn().modify<model::MediaSource>(link.source, [&](model::MediaSource& md) {
            md.path = link.to;
            md.hash = link.hash;
            if (!info) return;
            md.format = formatName(info->container);
            md.sampleRate = info->sampleRate;
            md.channels = info->channels;
            md.frames = info->frames;
        });
        out.push_back(Value::object({{"source", link.source.str()}, {"path", link.to}}));
    }
    return Value::object({{"relinked", std::move(out)}});
}

void addCommit(cmd::Registry& registry) {
    Command<Commit, Value> c(plan::kCommit, Kind::Edit, cmd::Exposure::Internal);
    c.summary = "Relink sources to their copies in the project's media folder.";
    c.args = commitSchema();
    c.errors = {{"project.media_stale", "a source no longer names the file that was copied",
                 "check the project's media again"},
                {"project.media", "a copy is not a file in the project's media folder",
                 "check the project's media again"}};
    c.run = relink;
    addChecked(registry, std::move(c));
}

void addCollect(cmd::Registry& registry) {
    Command<Options, Value> c(kCommand, Kind::Action);
    c.summary = "Copy recordings outside the project into it and relink them, with undo.";
    c.description =
        "Check the active branch's media sources. Inspect rows, ready and remaining. With "
        "dry_run=false and expect_hash from plan_hash, copy each external file whose bytes "
        "match its recorded hash into the media folder (never replacing a file) and relink "
        "its sources in one undoable edit. Originals and other branches are left unchanged.";
    c.args = optionsSchema();
    c.tags = {"project", "media"};
    c.errors = {{"project.media", "unsaved project, unsafe media folder or unchecked write",
                 "save the project, then check its media"},
                {"project.stale", "the branch, its recordings or the media folder changed",
                 "check again before collecting"}};
    c.examples = {{"Check which recordings live outside the project", Value::object(),
                   Value("<any>"), "saved"}};
    c.run = collect;
    // Not through addChecked: the relink it runs is the edit.
    registry.add(std::move(c));
}
}  // namespace

json::Value media_collect::commitArgs(std::vector<Link> links) {
    return commitSchema().encode(Commit{std::move(links)});
}

void registerMediaCollectCommands(cmd::Registry& registry) {
    addCollect(registry);
    addCommit(registry);
}
}  // namespace supple::engine

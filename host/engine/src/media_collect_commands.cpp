// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// project.media.collect (docs/specs/project-media-collect.md): copies the recordings that lie
// outside the project folder into it. A check writes nothing; an approved write puts each copy at
// exactly the name the check gave, then relinks the sources in one edit that can be replayed and
// undone. The original files, other branches and earlier versions stay as they are.
#include <map>
#include <set>

#include "command_helpers.h"
#include "media_collect_plan.h"
#include "media_files.h"
#include "music_hash.h"
#include "supple/base/files.h"
#include "supple/base/sha256.h"
#include "supple/model/schemas.h"

namespace supple::engine {
namespace {
namespace plan = media_collect;
using json::Value;
using music_code::hashArg;

constexpr const char* kCommand = "project.media.collect";
constexpr const char* kCommit = "project.media.collect.commit";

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

// The copies of one plan. Those it made go again unless the relink that needs them succeeds.
class Copies {
  public:
    Copies() = default;
    ~Copies() {
        std::error_code ec;
        for (const auto& file : created_) fs::remove(file, ec);
    }
    Copies(Copies&& other) noexcept = default;
    Copies& operator=(Copies&&) = delete;

    // Each at exactly the approved name. A name another entry has taken since (other bytes,
    // another case), or an original that changed, means the plan is no longer the approved one.
    Status make(const plan::Plan& approved, const fs::path& root, const JobRun& job) {
        const auto stop = [&] { return job.cancelled(); };
        for (const auto& [from, name, hash] : approved.copies) {
            if (stop()) return plan::cancelledError();
            job.progress(
                static_cast<double>(read_.size()) / static_cast<double>(approved.copies.size()),
                "Copying " + from.filename().string());
            const fs::path to = approved.media / name;
            bool fresh = false;
            const auto copied = detail::copyIntoFolderAs(from, approved.media, name, &fresh);
            if (fresh) created_.push_back(to);
            if (!copied)
                return copied.error().code == "media.conflict" ? staleError() : copied.error();
            const auto stamp = FileStamp::of(to);
            const auto bytes = sha256File(to, stop);
            if (stop()) return plan::cancelledError();
            if (!stamp || !bytes || *bytes != hash || !detail::resolvedInside(root, to))
                return staleError();
            read_.push_back({to, *stamp, hash});
        }
        return {};
    }
    // The model thread need not read them again.
    void remember(KnownHashes& known) const {
        for (const auto& [file, stamp, hash] : read_) known.remember(file, stamp, hash);
    }
    // Keeps them; how many were made and how many were there.
    std::pair<std::int64_t, std::int64_t> keep() {
        const auto made = static_cast<std::int64_t>(created_.size());
        created_.clear();
        return {made, static_cast<std::int64_t>(read_.size()) - made};
    }

  private:
    struct Read {
        fs::path file;
        FileStamp stamp;
        std::string hash;
    };
    std::vector<fs::path> created_;
    std::vector<Read> read_;
};

struct Collected {
    plan::Plan plan;
    Copies copies;
};
// The check, and with `expected` the copies it approved: an approved plan is worked out again,
// whole, and must come out the same. Away from the model thread in a job.
Result<Collected> prepare(const plan::Song& song, const std::optional<std::string>& expected,
                          const JobRun& job) {
    auto checked = plan::check(song, job);
    if (!checked) return std::move(checked).error();
    Collected out{std::move(*checked), {}};
    if (!expected) return out;
    if (out.plan.report["plan_hash"] != *expected) return staleError();
    if (out.plan.blocked) return *out.plan.blocked;
    SUPPLE_TRY(out.copies.make(out.plan, song.root, job));
    return out;
}

Result<Value> publish(EngineApp& host, cmd::Dispatcher& bus, const cmd::Origin& origin,
                      Collected made) {
    Value report = std::move(made.plan.report);
    std::pair<std::int64_t, std::int64_t> written{0, 0};
    const auto links = static_cast<std::int64_t>(made.plan.links.size());
    if (links) {
        made.copies.remember(host.knownHashes());
        // A command of its own: replaying it needs only the project's own files.
        const auto relinked = bus.execute(
            {kCommit, commitSchema().encode(Commit{std::move(made.plan.links)}), origin});
        if (!relinked)
            return relinked.error().code == "project.media_stale" ? staleError() : relinked.error();
        written = made.copies.keep();
    }
    report["written"] =
        Value::object({{"copies", written.first}, {"reused", written.second}, {"relinked", links}});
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
    auto work = [song = std::move(*song), approved](const JobRun& job) {
        return prepare(song, approved, job);
    };
    auto finish = [&host, &bus = ctx.service<cmd::Dispatcher>(), origin = ctx.origin(),
                   dry = options.dry](Collected made) -> Result<Value> {
        if (dry) return std::move(made.plan.report);
        return publish(host, bus, origin, std::move(made));
    };
    if (options.job)
        return Value::object(
            {{"job", startJob(ctx, std::move(work), std::move(finish), staleError())}});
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
        if (!source || source->path != link.from ||
            (!source->hash.empty() && source->hash != link.hash))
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
        host.txn().modify<model::MediaSource>(link.source, [&](model::MediaSource& md) {
            md.path = link.to;
            md.hash = link.hash;
        });
        out.push_back(Value::object({{"source", link.source.str()}, {"path", link.to}}));
    }
    return Value::object({{"relinked", std::move(out)}});
}

void addCommit(cmd::Registry& registry) {
    Command<Commit, Value> c(kCommit, Kind::Edit, cmd::Exposure::Internal);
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

void registerMediaCollectCommands(cmd::Registry& registry) {
    addCollect(registry);
    addCommit(registry);
}
}  // namespace supple::engine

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
    bool dry = true;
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
    explicit Copies(fs::path folder) : folder_(std::move(folder)) {}
    ~Copies() {
        std::error_code ec;
        for (const auto& file : created_) fs::remove(file, ec);
    }
    Copies(const Copies&) = delete;
    Copies& operator=(const Copies&) = delete;

    // Each at exactly the approved name. A name another entry has taken since (other bytes,
    // another case) means the folder changed under the plan.
    Status make(const plan::Plan& approved, const fs::path& root) {
        for (const auto& [file, name] : approved.copies) {
            bool fresh = false;
            const auto copied = detail::copyIntoFolderAs(file, folder_, name, &fresh);
            if (fresh) created_.push_back(folder_ / name);
            if (!copied)
                return copied.error().code == "media.conflict" ? staleError() : copied.error();
            if (!detail::resolvedInside(root, folder_ / name)) return staleError();
            if (!fresh) ++reused_;
        }
        return {};
    }
    // Keeps them; how many were made and how many were there.
    std::pair<std::int64_t, std::int64_t> keep() {
        const auto made = static_cast<std::int64_t>(created_.size());
        created_.clear();
        return {made, reused_};
    }

  private:
    fs::path folder_;
    std::vector<fs::path> created_;
    std::int64_t reused_ = 0;
};

Result<Value> collect(const Options& options, Context& ctx) {
    EngineApp& host = app(ctx);
    if (!options.dry && !options.expected)
        return plan::mediaError("check the project's media before collecting", "/expect_hash",
                                "pass plan_hash as expect_hash");
    // An approved plan is worked out again, whole, and must come out the same.
    auto approved = plan::check(host);
    if (!approved) return approved.error();
    auto report = std::move(approved->report);
    if (options.dry) return report;
    if (report["plan_hash"] != *options.expected) return staleError();
    if (approved->blocked) return *approved->blocked;
    if (approved->links.empty()) {
        report["written"] = Value::object({{"copies", 0}, {"reused", 0}, {"relinked", 0}});
        report["version"] = host.head().version;
        return report;
    }
    if (!plan::folderUnsafe(host.projectDir(), host.head().project->mediaDir).empty())
        return staleError();
    Copies copies(approved->media);
    SUPPLE_TRY(copies.make(*approved, host.projectDir()));
    // A command of its own: replaying it needs only the project's own files.
    const Commit commit{std::move(approved->links)};
    const auto relinked = ctx.service<cmd::Dispatcher>().execute(
        {kCommit, commitSchema().encode(commit), ctx.origin()});
    if (!relinked)
        return relinked.error().code == "project.media_stale" ? staleError() : relinked.error();
    const auto [made, reused] = copies.keep();
    report["written"] =
        Value::object({{"copies", made},
                       {"reused", reused},
                       {"relinked", static_cast<std::int64_t>(commit.links.size())}});
    report["version"] = host.head().version;
    report["unsaved"] = host.projectUnsaved();
    return report;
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
            auto bytes = sha256File(file);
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

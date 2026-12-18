// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// project.media.collect (docs/specs/project-media-collect.md): the explicit
// step project.collect points to for recordings outside the project folder.
// A check reads the active branch head and writes nothing. An approved write
// copies the listed files into the media folder the way an import does
// (copyIntoFolder: never replaces, reuses the same bytes), then relinks the
// sources in one replayable, undoable edit. The original files, other
// branches and earlier versions are left as they are.
#include <functional>
#include <map>
#include <set>

#include "command_helpers.h"
#include "file_platform.h"
#include "media_files.h"
#include "music_hash.h"
#include "supple/base/sha256.h"
#include "supple/model/schemas.h"

namespace supple::engine {
namespace {
using json::Value;
using music_code::hashArg;
using music_code::sha256Text;

constexpr const char* kCommand = "project.media.collect";
constexpr const char* kCommit = "project.media.collect.commit";

struct Options {
    bool dry = true;
    std::optional<std::string> expected;
};
struct Link {
    Id source;
    std::string from, to, hash;
};
struct Commit {
    std::vector<Link> links;
};

auto optionsSchema() {
    auto b = schema::object<Options>("project_media_collect");
    b.field("dry_run", &Options::dry,
            schema::boolean().doc("Check without writing. Set false with expect_hash to copy and "
                                  "relink exactly the approved plan."))
        .defaultValue(true);
    b.field("expect_hash", &Options::expected,
            hashArg("The plan_hash from a successful check of this project."));
    return b.build();
}
const auto& commitSchema() {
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

Error mediaError(std::string message, std::string path, std::string hint) {
    return Error("project.media", std::move(message), std::move(path), std::move(hint));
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

// What is at `file`: "" when nothing, the identity of an ordinary file, or
// nothing at all for a link, a folder or an entry it cannot read. A plan
// never relies on a link: copyIntoFolder would follow it.
std::optional<std::string> entryIdentity(const fs::path& file) {
    std::error_code ec;
    const auto status = fs::symlink_status(file, ec);
    if (status.type() == fs::file_type::not_found) return std::string{};
    if (ec || status.type() != fs::file_type::regular) return std::nullopt;
    return detail::files::identity(file, true);
}

// Why the media folder may not receive copies, "" when it may: as for a
// replayed import (replayMayWriteMedia), it names no ".." and resolves inside
// the project folder.
std::string folderUnsafe(const fs::path& root, const std::string& setting) {
    const fs::path named(setting);
    if (named.is_absolute()) return "is not inside the project folder";
    for (const auto& part : named)
        if (part == "..") return "names '..'";
    if (!detail::resolvedInside(root, root / named)) return "is outside the project folder";
    return {};
}

Value names(const std::set<std::string>& values) {
    Value out = Value::array();
    for (const auto& v : values) out.push_back(v);
    return out;
}
Value errorJson(const Error& e) {
    return Value::object(
        {{"code", e.code}, {"message", e.message}, {"path", e.path}, {"hint", e.hint}});
}

struct Plan {
    Value report;
    Commit commit;
    fs::path media;
    std::vector<std::pair<fs::path, std::string>> copies;  // file, planned name (in order)
    std::optional<Error> blocked;
};

// Every source of one session, by the file it resolves to.
struct Use {
    std::set<std::string> spellings, hashes, branches;
    std::vector<std::pair<Id, std::string>> sources;  // id, its path as written
};
std::map<fs::path, Use> uses(const model::Session& song, const fs::path& media,
                             const std::string& branch) {
    std::map<fs::path, Use> out;
    for (const auto& row : song.media) {
        const auto& source = *row.value;
        const fs::path named(source.path);
        const auto file = (named.is_absolute() ? named : media / named).lexically_normal();
        auto& use = out[file];
        use.spellings.insert(source.path);
        if (!source.hash.empty()) use.hashes.insert(source.hash);
        use.branches.insert(branch);
        use.sources.emplace_back(row.id, source.path);
    }
    return out;
}

// present, missing, not_file or external: where the file stands, read
// without opening it.
std::string where(const fs::path& root, const fs::path& file) {
    std::error_code ec;
    const auto status = fs::symlink_status(file, ec);
    if (status.type() == fs::file_type::not_found) return "missing";
    if (ec || status.type() != fs::file_type::regular) return "not_file";
    return detail::resolvedInside(root, file) ? "present" : "external";
}

std::string hintFor(const std::string& status) {
    if (status == "missing") return "find the file and import it again";
    if (status == "changed")
        return "the file no longer has the recorded bytes: restore it or import it again";
    if (status == "external") return "switch to that branch and collect its media there";
    if (status == "blocked") return "move the conflicting entry in the media folder aside";
    return "replace it with an ordinary audio file";
}

Result<Plan> check(EngineApp& host, const std::function<bool()>& cancel = {}) {
    if (host.replaying())
        return mediaError("cannot collect media during replay", {},
                          "finish the merge, then check again");
    if (host.projectPath().empty())
        return mediaError("the song has no project file yet", "/project",
                          "save the project in a folder of its own first");
    const fs::path root = host.projectDir();
    const auto& song = host.head();
    const std::string setting = song.project->mediaDir;
    Plan plan;
    plan.media = host.mediaDir();
    if (auto why = folderUnsafe(root, setting); !why.empty())
        return mediaError("the media folder " + plan.media.string() + " " + why,
                          "/project/media_dir",
                          "set media_dir to a folder inside the project without '..'");

    const auto& versions = host.versions();
    const std::string branch = versions.branch();
    const auto heads = versions.heads();
    std::map<fs::path, std::string> files;       // every file the plan relied on: identity or ""
    std::map<std::string, std::string> claimed;  // new copy name: its hash
    Value rows = Value::array(), remaining = Value::array();
    std::size_t copies = 0, relinks = 0;
    auto remain = [&](const std::string& path, const std::set<std::string>& branches,
                      const std::string& status) {
        remaining.push_back(Value::object({{"kind", "media"},
                                           {"key", path},
                                           {"status", status},
                                           {"branches", names(branches)},
                                           {"hint", hintFor(status)}}));
    };

    // The copy name copyIntoFolder will choose, foreseen: the first free
    // name, or one already holding the same bytes. Every name looked at is
    // part of the guard.
    auto destination = [&](const fs::path& file,
                           const std::string& hash) -> Result<std::pair<std::string, bool>> {
        const std::string stem = file.stem().string(), ext = file.extension().string();
        for (int n = 1; n < 10000; ++n) {
            const std::string name = n == 1 ? stem + ext : stem + "-" + std::to_string(n) + ext;
            if (auto it = claimed.find(name); it != claimed.end()) {
                if (it->second == hash) return std::pair{name, true};
                continue;
            }
            const fs::path target = plan.media / name;
            auto id = entryIdentity(target);
            if (!id)
                return mediaError(
                    "the media folder holds a link, a folder or an unreadable "
                    "entry named " +
                        name,
                    {}, "move it aside, then check again");
            files[target] = *id;
            if (id->empty()) {
                claimed.emplace(name, hash);
                return std::pair{name, false};
            }
            auto bytes = sha256File(target, cancel);
            if (!bytes)
                return mediaError("cannot read " + target.string(), {},
                                  "make it readable or move it aside, then check again");
            if (*bytes == hash) return std::pair{name, true};
        }
        return mediaError("too many files named like " + file.filename().string(), {},
                          "rename some files in the media folder, then check again");
    };

    for (const auto& [file, use] : uses(song, plan.media, branch)) {
        if (cancel && cancel())
            return Error("job.cancelled", "media collection cancelled", {}, "check again");
        const auto at = "/rows/" + std::to_string(rows.asArray().size());
        const std::string path = *use.spellings.begin();
        Value sources = Value::array();
        for (const auto& [id, spelled] : use.sources) sources.push_back(id.str());
        Value row = Value::object({{"path", path}, {"file", file.string()}, {"sources", sources}});
        if (use.hashes.size() == 1) row["hash"] = *use.hashes.begin();
        std::string state = where(root, file);
        auto collect = [&]() -> Status {
            auto identity = entryIdentity(file);
            if (!identity || identity->empty()) {
                state = "unreadable";
                return {};
            }
            files[file] = *identity;
            auto bytes = sha256File(file, cancel);
            if (!bytes) {
                if (cancel && cancel())
                    return Error("job.cancelled", "media collection cancelled", {}, "check again");
                state = "unreadable";
                return {};
            }
            // Two sources naming one file with different digests cannot
            // both hold the recorded bytes.
            for (const auto& expected : use.hashes)
                if (expected != *bytes) {
                    state = "changed";
                    return {};
                }
            auto name = destination(file, *bytes);
            if (!name) return name.error();
            state = "collect";
            row["hash"] = *bytes;
            row["to"] = name->first;
            row["reuse"] = name->second;
            if (use.hashes.empty()) row["fills_hash"] = true;
            if (!name->second) ++copies;
            plan.copies.emplace_back(file, name->first);
            for (const auto& [id, spelled] : use.sources) {
                plan.commit.links.push_back({id, spelled, name->first, *bytes});
                ++relinks;
            }
            return {};
        };
        if (state == "external") {
            if (auto done = collect(); !done) {
                if (done.error().code == "job.cancelled") return done.error();
                auto e = done.error();
                e.path = at;
                row["error"] = errorJson(e);
                state = "blocked";
                if (!plan.blocked) plan.blocked = std::move(e);
            }
        }
        row["status"] = state;
        if (state != "present" && state != "collect") remain(path, use.branches, state);
        rows.push_back(std::move(row));
    }

    // Other branch heads keep their own sources: what they name outside the
    // folder stays a dependency until collected on that branch.
    std::map<fs::path, Use> elsewhere;
    for (const auto& name : versions.branches()) {
        if (name == branch) continue;
        const auto head = versions.head(name);
        if (!head) continue;
        for (auto& [file, use] : uses(*head, plan.media, name)) {
            auto& into = elsewhere[file];
            into.spellings.insert(use.spellings.begin(), use.spellings.end());
            into.branches.insert(use.branches.begin(), use.branches.end());
        }
    }
    for (const auto& [file, use] : elsewhere) {
        const auto state = where(root, file);
        if (state != "present") remain(*use.spellings.begin(), use.branches, state);
    }

    auto report =
        Value::object({{"operation", kCommand},
                       {"scope", "active_branch"},
                       {"branch", branch},
                       {"project", host.projectPath().string()},
                       {"folder", plan.media.string()},
                       {"rows", std::move(rows)},
                       {"create", Value::object({{"copies", static_cast<std::int64_t>(copies)},
                                                 {"relinks", static_cast<std::int64_t>(relinks)}})},
                       {"ready", !plan.blocked.has_value()},
                       {"remaining", remaining}});
    Value guard = Value::array();
    guard.push_back(heads.current);
    for (const auto& [name, version] : heads.heads)
        guard.push_back(name + "@" + std::to_string(version));
    guard.push_back(setting);
    for (const auto& [file, identity] : files) {
        guard.push_back(file.string());
        guard.push_back(identity);
    }
    report["plan_hash"] = sha256Text(json::writeCanonical(guard) + json::writeCanonical(report));
    report["portable_media"] = !plan.blocked && remaining.asArray().empty();
    report["unsaved"] = host.projectUnsaved();
    plan.report = std::move(report);
    return plan;
}

Result<Value> collect(const Options& options, Context& ctx) {
    auto& host = app(ctx);
    if (!options.dry && !options.expected)
        return mediaError("check the project's media before collecting", "/expect_hash",
                          "pass plan_hash as expect_hash");
    auto plan = check(host);
    if (!plan) return plan.error();
    if (options.dry) return std::move(plan->report);
    // The check is made again, whole, and must be the approved one.
    if (plan->report["plan_hash"] != *options.expected) return staleError();
    if (plan->blocked) return *plan->blocked;
    auto report = std::move(plan->report);
    const auto before = host.head().version;
    if (plan->commit.links.empty()) {
        report["written"] = Value::object({{"copies", 0}, {"reused", 0}, {"relinked", 0}});
        report["version"] = before;
        return report;
    }
    if (auto why = folderUnsafe(host.projectDir(), host.head().project->mediaDir); !why.empty())
        return staleError();

    // Copies first, through the import path. A copy that lands under another
    // name than the check foresaw means the folder changed under it.
    std::vector<fs::path> created;
    auto discard = [&] {
        std::error_code ec;
        for (const auto& file : created) fs::remove(file, ec);
    };
    std::int64_t made = 0, reused = 0;
    for (const auto& [file, planned] : plan->copies) {
        bool fresh = false;
        auto name = detail::copyIntoFolder(file, plan->media, &fresh);
        if (fresh && name) created.push_back(plan->media / *name);
        if (!name || *name != planned) {
            discard();
            if (!name) return name.error();
            return staleError();
        }
        if (!detail::resolvedInside(host.projectDir(), plan->media / *name)) {
            discard();
            return staleError();
        }
        fresh ? ++made : ++reused;
    }
    // Then the relink: one edit, undoable, replayable from the project's own
    // files alone.
    auto relinked = ctx.service<cmd::Dispatcher>().execute(
        {kCommit, commitSchema().encode(plan->commit), ctx.origin()});
    if (!relinked) {
        discard();
        auto e = relinked.error();
        if (e.code == "project.media_stale") return staleError();
        return e;
    }
    report["written"] =
        Value::object({{"copies", made},
                       {"reused", reused},
                       {"relinked", static_cast<std::int64_t>(plan->commit.links.size())}});
    report["version"] = host.head().version;
    report["unsaved"] = host.projectUnsaved();
    return report;
}

// The edit: every link names a source that still has `from` (and either no
// digest or `hash`), and a file in the media folder that holds `hash`. Only
// the source's path (and a missing digest) change.
Result<Value> commit(const Commit& c, Context& ctx) {
    auto& host = app(ctx);
    const auto song = host.view();
    const fs::path root = host.projectDir();
    if (root.empty() || !folderUnsafe(root, song.project->mediaDir).empty())
        return mediaError("the media folder is not inside the project folder", "/project/media_dir",
                          "save the project, then collect its media again");
    const fs::path media = host.mediaDir();
    std::map<fs::path, std::string> verified;
    Value out = Value::array();
    std::set<Id> seen;
    for (std::size_t i = 0; i < c.links.size(); ++i) {
        const auto& link = c.links[i];
        const auto at = "/links/" + std::to_string(i);
        if (!seen.insert(link.source).second)
            return mediaError("a source is relinked twice", at + "/source", "list it once");
        const auto* source = song.media.find(link.source);
        if (!source || source->path != link.from ||
            (!source->hash.empty() && source->hash != link.hash))
            return commitStale();
        const fs::path to(link.to);
        if (to.is_absolute() || to.has_parent_path() || to.filename() != to || to == "." ||
            to == "..")
            return mediaError("a copy must be a file name in the media folder", at + "/to",
                              "check the project's media again");
        const fs::path file = media / to;
        if (!verified.contains(file)) {
            auto id = entryIdentity(file);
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
}  // namespace

void registerMediaCollectCommands(cmd::Registry& registry) {
    {
        Command<Commit, Value> c(kCommit, Kind::Edit, cmd::Exposure::Internal);
        c.summary = "Relink sources to their copies in the project's media folder.";
        c.args = commitSchema();
        c.errors = {{"project.media_stale", "a source no longer names the file that was copied",
                     "check the project's media again"},
                    {"project.media", "a copy is not a file in the project's media folder",
                     "check the project's media again"}};
        c.run = commit;
        addChecked(registry, std::move(c));
    }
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
    registry.add(std::move(c));
}
}  // namespace supple::engine

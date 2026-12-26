// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// project.collect (docs/specs/project-transfer.md): one guarded plan for
// everything a song needs elsewhere: the generated instruments (exactly
// music.collect), the user's rack module sources (as project.save copies
// them), DSP script sources, media and other plug-ins. Anything that cannot
// travel in the folder is listed, never left out.
#include "music/music_hash.h"
#include "music/music_transfer.h"
#include "project/media_files.h"
#include "rack/module_library.h"

#include <supple/base/files.h>
#include <supple/base/sha256.h>
#include <supple/engine/music.h>
#include <supple/script_compiler.h>
#include <algorithm>
#include <set>

namespace supple::engine::music_code {
using namespace transfer;
namespace {
using json::Value;

// What the song needs beyond its generated instruments, read from the branch
// heads on the main thread.
struct ProjectPart {
    model::VersionStore::Heads heads;
    std::shared_ptr<const rack::Catalog> catalog;
    fs::path root, modules, scriptsTo, media;
    std::vector<fs::path> scriptsFrom;  // the library, then those the open project plays from
    std::map<std::string, std::set<std::string>> moduleTypes;  // type id: branches
    struct MediaUse {
        std::string path;
        std::set<std::string> hashes, branches;
    };
    std::map<std::pair<fs::path, std::string>, MediaUse> mediaUses;
    std::vector<ProjectPlugin> plugins;
    bool catalogueEmpty = false;
    // Filled by the check and guarded on publication.
    Files files;  // every file the plan relied on: identity, or "" when absent
    std::vector<std::string> moduleWrites;             // types saveProjectModules should write
    std::map<fs::path, std::string> scriptWrites;      // new script copies
    std::vector<dsp_commands::ScriptLibrary> scripts;  // of each scriptsFrom
    std::optional<Error> blocked;
    Value instruments;  // music.collect's own report, for its own guard
};

Error projectError(std::string message, std::string hint, std::string path) {
    return Error("project.collect", std::move(message), std::move(path), std::move(hint));
}
Error projectStale() {
    return Error("project.stale", "the project or its files changed since the check",
                 "/expect_hash", "check the project again before collecting");
}

// The identity of an ordinary file, "" when nothing is there. A link, a
// folder or an unreadable entry is a conflict: the plan never relies on one.
Result<std::string> stamp(const fs::path& file) {
    auto exists = present(file);
    if (!exists) return exists.error();
    if (!*exists) return std::string{};
    auto id = fileIdentity(file, true);
    if (!id) return conflict(file);
    return std::move(*id);
}

std::shared_ptr<ProjectPart> projectPart(EngineApp& host, const Snapshot& song) {
    auto part = std::make_shared<ProjectPart>();
    part->heads = host.versions().heads();
    part->catalog = host.modules();
    part->root = song.project.parent_path();
    part->modules = part->root / "modules";
    part->scriptsFrom = host.plugins().scriptFolders();
    part->media = host.mediaDir();
    part->scriptsTo = part->media / "scripts";
    for (const auto& name : host.versions().branches()) {
        const auto head = host.versions().head(name);
        if (!head) continue;
        for (const auto& row : head->modules) part->moduleTypes[row.value->type].insert(name);
        for (const auto& row : head->media) {
            const auto& source = *row.value;
            // As playback finds it: on Windows a root without a drive is one of the project's
            // drive.
            const auto file = (part->media / source.path).lexically_normal();
            auto& use = part->mediaUses[{file, source.path}];
            use.path = source.path;
            if (!source.hash.empty()) use.hashes.insert(source.hash);
            use.branches.insert(name);
        }
    }
    auto plugins = host.currentPlugins();
    part->plugins = std::move(plugins.plugins);
    part->catalogueEmpty = plugins.catalogueEmpty;
    return part;
}

Value names(const std::set<std::string>& values) {
    Value out = Value::array();
    for (const auto& value : values) out.push_back(value);
    return out;
}
Value names(const std::vector<std::string>& values) {
    return names(std::set<std::string>(values.begin(), values.end()));
}
Value errorJson(const Error& e) {
    return Value::object(
        {{"code", e.code}, {"message", e.message}, {"path", e.path}, {"hint", e.hint}});
}

Status inspectProject(Transfer& work, ProjectPart& part, const Cancel& cancel) {
    const auto cancelled = [] {
        return Error("job.cancelled", "project collection cancelled", {}, "check again");
    };
    // music.collect's own reply stays whole for its own guard on publication.
    part.instruments = work.report;
    Value instruments = work.report;
    for (const auto* key : {"other_plugins", "catalogue_empty", "missing_plugins", "unsaved"})
        instruments.asObject().erase(key);
    bool ready = instruments["ready"] == true;
    Value unresolved = Value::array();
    auto unresolve = [&](const std::string& kind, const std::string& key, const std::string& status,
                         const std::string& hint) {
        unresolved.push_back(
            Value::object({{"kind", kind}, {"key", key}, {"status", status}, {"hint", hint}}));
    };
    for (const auto& [key, row] : work.rows)
        if (row.error)
            unresolve("instrument", key, "blocked",
                      "check music.bring for a collected copy or restore the original voice");
    auto block = [&](Value& row, Error e, std::string path) {
        e.path = std::move(path);
        if (e.hint.empty()) e.hint = "check the project again";
        row["status"] = "blocked";
        row["error"] = errorJson(e);
        if (const auto* type = row.find("type"))
            unresolve("module", type->asString(), "blocked", e.hint);
        else
            unresolve("script", row["plugin"].asString(), "blocked", e.hint);
        if (!part.blocked) part.blocked = std::move(e);
        ready = false;
    };

    // Rack modules: the user's sources, as project.save copies them.
    Value modules = Value::array();
    std::map<std::string, std::string> claimed;  // folder name: type id
    std::size_t moduleCopies = 0;
    for (const auto& [id, branches] : part.moduleTypes) {
        if (cancel && cancel()) return cancelled();
        const auto at = "/modules/rows/" + std::to_string(modules.asArray().size());
        Value row = Value::object({{"type", id}, {"branches", names(branches)}});
        auto check = [&]() -> Status {
            const auto* entry = part.catalog ? part.catalog->find(id) : nullptr;
            if (!entry) {
                row["status"] = "missing";
                unresolve("module", id, "missing",
                          "install this module in the module library, or open the project "
                          "where its copy is kept");
                return {};
            }
            const auto& type = *entry->type;
            row["origin"] = std::string(rack::originName(type.origin()));
            if (type.origin() != rack::Origin::Library && type.origin() != rack::Origin::Project) {
                row["status"] = "builtin";
                return {};
            }
            const auto name = detail::moduleName(type);
            if (name.empty() || type.source().empty())
                return projectError("the module " + id + " has no source to copy",
                                    "write it into the module library again", {});
            row["name"] = name;
            row["source_hash"] = sha256Text(type.source());
            SUPPLE_TRY(checkInside(part.root, part.modules, "module"));
            auto folder = detail::availableModuleName(part.modules, name, id);
            if (!folder) return folder.error();
            SUPPLE_TRY(checkInside(part.root, part.modules / *folder, "module"));
            if (auto [it, fresh] = claimed.emplace(*folder, id); !fresh && it->second != id)
                return projectError("two modules would share the folder name " + *folder,
                                    "fork one of them under another name with module.fork", {});
            const auto file = detail::modulePath(part.modules, *folder);
            row["file"] = file.string();
            auto identity = stamp(file);
            if (!identity) return identity.error();
            part.files[file] = *identity;
            if (identity->empty()) {
                row["status"] = "collect";
            } else if (auto old = readTextFile(file, scriptc::kMaxScriptBytes);
                       old && *old == type.source()) {
                row["status"] = "collected";
                return {};
            } else {
                // The same module, changed in the library since the copy was
                // made: project.save replaces it too. Name what it replaces.
                row["status"] = "update";
                row["replaces"] = old ? Value(sha256Text(*old)) : Value();
            }
            part.moduleWrites.push_back(id);
            ++moduleCopies;
            return {};
        };
        if (auto checked = check(); !checked) block(row, checked.error(), at);
        modules.push_back(std::move(row));
    }

    // DSP scripts the song plays, and every other plug-in it names.
    // One in the library has to reach the project; one the project keeps is there.
    part.scripts.clear();
    for (const auto& folder : part.scriptsFrom) {
        auto scripts = dsp_commands::inspectLibrary(folder, cancel);
        if (!scripts) return scripts.error();
        part.scripts.push_back(std::move(*scripts));
    }
    const auto ours = [&](const fs::path& folder) {
        std::error_code ec;
        return fs::equivalent(folder, part.root / "scripts", ec) ||
               fs::equivalent(folder, part.scriptsTo, ec);
    };
    // The first script with the id, as the player takes it: which folder, and its name there.
    struct Script {
        std::size_t folder;
        std::string name;
        std::ptrdiff_t count;  // more than one: which plays is anyone's guess
        fs::path file(const ProjectPart& p) const {
            return p.scriptsFrom[folder] / name / (name + ".cpp");
        }
    };
    const auto scriptWithId = [&](const std::string& id, bool inProject) -> std::optional<Script> {
        for (std::size_t i = 0; i < part.scripts.size(); ++i)
            if (const auto [first, last] = part.scripts[i].owners.equal_range(id);
                first != last && (!inProject || ours(part.scriptsFrom[i])))
                return Script{i, first->second, std::distance(first, last)};
        return std::nullopt;
    };
    Value scripts = Value::array(), plugins = Value::array();
    for (const auto& p : part.plugins) {
        if (cancel && cancel()) return cancelled();
        if (isMusicInstrument({p.format, p.id, p.name, p.vendor, p.version}))
            continue;  // an instrument row above
        Value row = Value::object({{"plugin", p.id},
                                   {"format", p.format},
                                   {"name", p.name},
                                   {"branches", names(p.branches)},
                                   {"disabled", p.mode == LoadMode::Disable}});
        if (!p.vendor.empty()) row["vendor"] = p.vendor;
        if (!p.version.empty()) row["version"] = p.version;
        if (const auto script = p.format == "clap" ? scriptWithId(p.id, false) : std::nullopt) {
            const auto at = "/scripts/rows/" + std::to_string(scripts.asArray().size());
            auto check = [&]() -> Status {
                if (script->count > 1)
                    return projectError("more than one DSP script has the id " + p.id,
                                        "give each script its own id", {});
                const auto from = script->file(part);
                // Where the other studio finds it: a copy the project has already, or a new one.
                const auto kept = scriptWithId(p.id, true);
                const auto to = kept ? kept->file(part)
                                     : part.scriptsTo / script->name / (script->name + ".cpp");
                row["script"] = script->name;
                row["file"] = to.string();
                auto source = readTextFile(from, std::size_t(1) << 20);
                if (!source)
                    return projectError("cannot read the DSP script " + from.string(),
                                        "check the script library", {});
                row["source_hash"] = sha256Text(*source);
                auto origin = stamp(from);
                if (!origin) return origin.error();
                part.files[from] = *origin;
                SUPPLE_TRY(checkInside(part.root, to.parent_path(), "script"));
                auto identity = stamp(to);
                if (!identity) return identity.error();
                part.files[to] = *identity;
                if (identity->empty()) {
                    row["status"] = "collect";
                    part.scriptWrites[to] = std::move(*source);
                    return {};
                }
                auto copy = readTextFile(to, std::size_t(1) << 20);
                if (!copy || *copy != *source) return conflict(to);
                row["status"] = "collected";
                return {};
            };
            if (auto checked = check(); !checked) block(row, checked.error(), at);
            scripts.push_back(std::move(row));
            continue;
        }
        std::string status = "external";
        if (p.stock)
            status = "stock";
        else if (part.catalogueEmpty)
            status = "unchecked";
        else if (!p.resolved)
            status = "missing";
        row["status"] = status;
        if (status == "external")
            unresolve("plugin", p.id, status, "install " + p.name + " in the other studio too");
        else if (status == "missing")
            unresolve("plugin", p.id, status,
                      "this studio does not list it either: install it or replace it");
        else if (status == "unchecked")
            unresolve("plugin", p.id, status, "scan plug-ins, then check again");
        plugins.push_back(std::move(row));
    }

    // Media the heads name. Only an ordinary file inside the project folder,
    // with the bytes the project recorded, travels with it. A path from a root
    // does not, also one without a drive ("/take.wav" on Windows is not absolute).
    Value media = Value::array();
    for (const auto& [key, use] : part.mediaUses) {
        const auto& file = key.first;
        if (cancel && cancel()) return cancelled();
        Value row = Value::object(
            {{"path", use.path}, {"file", file.string()}, {"branches", names(use.branches)}});
        if (use.hashes.size() == 1) row["hash"] = *use.hashes.begin();
        std::error_code ec;
        const auto status = fs::symlink_status(file, ec);
        std::string state = "present";
        if (status.type() == fs::file_type::not_found)
            state = "missing";
        else if (ec || !fs::is_regular_file(status))
            state = "not_file";
        else if (fs::path(use.path).has_root_path() || !detail::resolvedInside(part.root, file))
            state = "external";
        else if (auto identity = fileIdentity(file, true); !identity)
            state = "unreadable";
        else {
            part.files[file] = *identity;
            for (const auto& expected : use.hashes) {
                auto actual = sha256File(file, cancel);
                if (!actual) {
                    if (cancel && cancel()) return cancelled();
                    state = "unreadable";
                    break;
                }
                if (*actual != expected) {
                    state = "changed";
                    break;
                }
            }
        }
        row["status"] = state;
        if (state == "missing")
            unresolve("media", use.path, state,
                      "find it with project.media.locate, or import it again");
        else if (state == "external")
            unresolve("media", use.path, state,
                      "collect it on the branches that name it with project.media.collect, "
                      "or import it again");
        else if (state == "changed")
            unresolve("media", use.path, state,
                      "the file no longer has the recorded bytes: restore or import it again");
        else if (state != "present")
            unresolve("media", use.path, state, "replace it with an ordinary audio file");
        media.push_back(std::move(row));
    }

    if (const auto* limit = instruments.find("limit"))
        unresolve("instruments", {}, "limit", limit->asString());
    auto report = Value::object(
        {{"operation", "project.collect"},
         {"scope", "branch_heads"},
         {"branch", work.song.branch},
         {"project", work.song.project.string()},
         {"instruments", std::move(instruments)},
         {"modules", Value::object({{"folder", part.modules.string()}, {"rows", modules}})},
         {"scripts", Value::object({{"folder", part.scriptsTo.string()}, {"rows", scripts}})},
         {"media", Value::object({{"folder", part.media.string()}, {"rows", media}})},
         {"ready", ready},
         {"create",
          Value::object({{"instruments", static_cast<std::int64_t>(work.create)},
                         {"modules", static_cast<std::int64_t>(moduleCopies)},
                         {"scripts", static_cast<std::int64_t>(part.scriptWrites.size())}})}});
    Value guard = Value::array();
    for (const auto& [branch, version] : part.heads.heads)
        guard.push_back(branch + "@" + std::to_string(version));
    for (const auto& [file, identity] : part.files) {
        guard.push_back(file.string());
        guard.push_back(identity);
    }
    report["plan_hash"] = sha256Text(json::writeCanonical(guard) + json::writeCanonical(report));
    // Neither saving nor installing a plug-in changes what this would write.
    const bool unsaved = work.unsaved;
    if (unsaved) unresolve("project", {}, "unsaved", "save the project before sending its folder");
    report["plugins"] = std::move(plugins);
    report["catalogue_empty"] = part.catalogueEmpty;
    report["unsaved"] = unsaved;
    report["portable"] = ready && unresolved.asArray().empty();
    report["unresolved"] = std::move(unresolved);
    work.report = std::move(report);
    return {};
}

Status writeScript(const ProjectPart& part, const fs::path& to, const std::string& text) {
    std::error_code ec;
    fs::create_directories(to.parent_path(), ec);
    if (ec)
        return projectError("cannot create " + to.parent_path().string(),
                            "check project folder permissions", "/scripts");
    SUPPLE_TRY(checkInside(part.root, to.parent_path(), "script"));
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(text.data());
    if (auto written = writeFileNew(to, std::span(bytes, text.size())); !written) {
        if (written.error().code == "file.exists") return conflict(to);
        return written.error();
    }
    return {};
}

bool scriptsCurrent(const ProjectPart& part) {
    for (std::size_t i = 0; i < part.scripts.size(); ++i)
        if (!part.scripts[i].current(part.scriptsFrom[i])) return false;
    return true;
}

Result<Value> publishProject(EngineApp& host, Transfer& work, ProjectPart& part) {
    if (work.options.dry) return work.report;
    if (work.report["plan_hash"] != *work.options.expected) return projectStale();
    for (const auto& [key, row] : work.rows)
        if (row.error) return *row.error;
    if (part.blocked) return *part.blocked;
    if (work.report["ready"] != true)
        return projectError("the project has too many new instruments to collect at once",
                            "collect them in parts with music.collect and only, then check again",
                            "/instruments");
    if (work.newRecordings && !work.options.recordings)
        return projectError("the project includes entire recordings",
                            "confirm the durations and set include_recordings=true to share them",
                            "/include_recordings");
    // Nothing is written unless every file the plan relied on is as it was.
    if (host.history().replaying() || host.versions().heads() != part.heads ||
        host.modules() != part.catalog || !scriptsCurrent(part))
        return projectStale();
    for (const auto& [file, identity] : part.files) {
        auto now = stamp(file);
        if (!now || *now != identity) return projectStale();
    }
    if (!part.moduleWrites.empty()) SUPPLE_TRY(checkInside(part.root, part.modules, "module"));
    for (const auto& [to, text] : part.scriptWrites)
        SUPPLE_TRY(checkInside(part.root, to.parent_path(), "script"));

    Value report = std::move(work.report);
    work.report = part.instruments;
    work.options.expected = part.instruments["plan_hash"].asString();
    auto instruments = publishTransfer(host, work);
    work.report = std::move(report);
    if (!instruments) {
        if (instruments.error().code == "music.stale") return projectStale();
        return instruments.error();
    }
    for (const auto& [to, text] : part.scriptWrites) SUPPLE_TRY(writeScript(part, to, text));
    if (!part.moduleWrites.empty()) {
        std::error_code ec;
        fs::create_directories(part.modules, ec);
        if (ec)
            return projectError("cannot create " + part.modules.string(),
                                "check project folder permissions", "/modules");
        SUPPLE_TRY(checkInside(part.root, part.modules, "module"));
        SUPPLE_TRY(detail::saveProjectModules(*part.catalog, part.moduleWrites, part.modules));
    }
    work.report["written"] =
        Value::object({{"instruments", (*instruments)["written"]},
                       {"modules", static_cast<std::int64_t>(part.moduleWrites.size())},
                       {"scripts", static_cast<std::int64_t>(part.scriptWrites.size())}});
    work.report["version"] = host.head().version;
    return work.report;
}

Result<Value> collectProject(const Options& options, Context& context) {
    auto& host = app(context);
    if (!options.dry && !options.expected)
        return projectError("check the project before collecting", "pass plan_hash as expect_hash",
                            "/expect_hash");
    auto work = plan(host, Direction::Collect, options);
    if (!work) {
        auto e = work.error();
        if (e.code == "music.transfer") e.code = "project.collect";
        return e;
    }
    const auto part = projectPart(host, work->song);
    return run(std::move(*work), context,
               {[part](Transfer& w, const Cancel& cancel, const Progress& progress) -> Status {
                    SUPPLE_TRY(inspect(w, cancel, progress));
                    return inspectProject(w, *part, cancel);
                },
                [part](EngineApp& e, Transfer& w) { return publishProject(e, w, *part); },
                "Collecting the project"});
}

auto projectSchema() {
    auto b = schema::object<Options>("project_collect");
    b.field("dry_run", &Options::dry,
            schema::boolean().doc("Check without writing. Set false with expect_hash to collect "
                                  "exactly the approved plan."))
        .defaultValue(true);
    b.field("expect_hash", &Options::expected,
            hashArg("The plan_hash from a successful check of this project."));
    b.field("include_recordings", &Options::recordings,
            schema::boolean().doc(
                "Permit copying complete bound recordings into new instrument files."))
        .defaultValue(false);
    b.field("job", &Options::job,
            schema::boolean().doc("Run file, voice and media checks in a cancellable job."))
        .defaultValue(false);
    return b.build();
}
}  // namespace

void registerProjectCollect(cmd::Registry& registry) {
    Command<Options, Value> c("project.collect", Kind::Action);
    c.summary = "Check and gather what the project needs to open in another studio.";
    c.description =
        "Check every branch head: generated instruments, rack module sources, DSP scripts, "
        "media and other plug-ins. Inspect ready, portable and unresolved. With "
        "dry_run=false and expect_hash from plan_hash, write only the listed copies into the "
        "project folder. Set include_recordings=true for new instrument recordings.";
    c.args = projectSchema();
    c.tags = {"project", "music"};
    c.examples = {{"Check what the project needs in another studio", Value::object(),
                   Value("<any>"), "saved"}};
    c.run = [](const Options& o, Context& ctx) { return collectProject(o, ctx); };
    registry.add(std::move(c));
}
}  // namespace supple::engine::music_code

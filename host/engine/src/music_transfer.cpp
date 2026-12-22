// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio

// A studio handoff transfers the installed definitions, never settings
// baked into new defaults. Only an explicit request reads the documents.
// Project open, history and branch replay know nothing about installation.
#include "file_platform.h"
#include "media_files.h"
#include "module_library.h"
#include "music_hash.h"
#include "music_material.h"
#include "music_publish.h"

#include <supple/base/files.h>
#include <supple/base/sha256.h>
#include <supple/commands/dsp.h>
#include <supple/engine/music.h>
#include <supple/model/freeze.h>
#include <supple/model/schemas.h>
#include <algorithm>
#include <map>
#include <set>

namespace supple::engine::music_code {
namespace {
using json::Value;
using Cancel = std::function<bool()>;
constexpr std::size_t kGroupBytes = 256u << 20;
constexpr std::size_t kGroupLimit = 128;
enum class Direction { Collect, Bring };

Error transferError(std::string message, std::string hint, std::string path = "/instruments") {
    return Error("music.transfer", std::move(message), std::move(path), std::move(hint));
}

Error stale() {
    return Error("music.stale", "the instruments or their files changed", "/expect_hash",
                 "check the project instruments again before continuing");
}
Error conflict(const fs::path& file) {
    return transferError("a different file already exists at " + file.string(),
                         "keep the other file somewhere safe and check again");
}

struct Options {
    bool dry = true, job = false, recordings = false;
    std::optional<std::string> expected;
    std::optional<std::vector<std::string>> only;
};

auto transferSchema(Direction direction) {
    const bool collect = direction == Direction::Collect;
    auto b = schema::object<Options>(collect ? "music_collect" : "music_bring");
    b.field(
         "dry_run", &Options::dry,
         schema::boolean().doc(
             "Check without writing. Set false with expect_hash to carry out the approved plan."))
        .defaultValue(true);
    b.field("expect_hash", &Options::expected,
            hashArg("The plan_hash from a successful check of this selection."));
    b.field("only", &Options::only,
            schema::arrayOf(schema::string().minLength(1).maxLength(100))
                .minItems(1)
                .maxItems(kGroupLimit)
                .doc("Limit to these instrument keys from a check. Check again with this list "
                     "before writing."));
    if (collect)
        b.field("include_recordings", &Options::recordings,
                schema::boolean().doc(
                    "Permit copying the complete bound recordings into new instrument files."))
            .defaultValue(false);
    b.field("job", &Options::job,
            schema::boolean().doc("Run file and voice checks in a cancellable job."))
        .defaultValue(false);
    return b.build();
}

// Pre-ADR-0137 histories may contain a guarded spelling change.
std::string digestOf(std::string_view location) {
    constexpr std::string_view prefix = "material-", suffix = ".wav";
    const auto name = location.substr(location.find_last_of("/\\") + 1);
    if (location.find('\0') != location.npos || name.size() != prefix.size() + 64 + suffix.size() ||
        !name.starts_with(prefix) || !name.ends_with(suffix))
        return {};
    const auto hex = name.substr(prefix.size(), 64);
    if (hex.find_first_not_of("0123456789abcdef") != hex.npos) return {};
    return std::string(hex);
}
struct Use {
    std::string branch;
    Id id;
    std::string path;
    bool operator==(const Use&) const = default;
};
struct Group {
    std::string plugin, name, script, sample;
    std::vector<Use> uses;
    bool unsupported = false, disabled = false;
    bool operator==(const Group&) const = default;
};
struct Snapshot {
    fs::path project, folder, library;
    std::uint64_t generation;
    std::string branch;
    std::map<std::string, Group> groups;
    bool operator==(const Snapshot&) const = default;
};

Result<Snapshot> snapshot(EngineApp& host, Direction direction) {
    if (host.projectPath().empty())
        return transferError("the song has no project file yet",
                             "save the project in a folder of its own first", "/project");
    Snapshot result{host.projectPath(),       host.mediaDir() / "instruments", host.scriptDir(),
                    host.projectGeneration(), host.versions().branch(),        {}};
    // Collect every branch head, including muted parts, clips and inactive
    // takes. Do not share recordings found only by walking undo history.
    auto scan = [&](const std::string& branch, const model::Session& song) {
        for (const auto& row : song.fx) {
            const auto& fx = *row.value;
            if (!isMusicInstrument(fx.plugin)) continue;
            const auto digest = fx.plugin.id.substr(fx.plugin.id.size() - 32);
            const auto* material = fx.patch ? materialLocation(*fx.patch) : nullptr;
            auto path = material && material->isString() ? material->asString() : std::string{};
            auto hash = materialDigest("music_" + digest, path);
            const bool unsupported =
                fx.state || (material && hash.empty()) || (fx.patch && !fx.patch->isObject());
            auto key = digest + (unsupported ? "-unknown" : hash.empty() ? "" : "-" + hash);
            auto& group = result.groups[key];
            group.plugin = fx.plugin.id;
            group.name = fx.plugin.name;
            group.script = "music_" + digest;
            group.sample = hash;
            group.unsupported = unsupported;
            // Sending doesn't load a player. On receipt, check the local
            // override before writing anything, including at publication.
            group.disabled =
                direction == Direction::Bring && host.loadModeOf(fx.plugin) == LoadMode::Disable;
            group.uses.push_back({branch, row.id, std::move(path)});
        }
    };
    for (const auto& name : host.versions().branches())
        if (const auto head = host.versions().head(name)) scan(name, *head);
    return result;
}

using Files = std::map<fs::path, std::string>;
struct Row {
    Files files;
    Value info;
    std::optional<Error> error;
    std::optional<Export> file;
    std::optional<Live> install;
};
// project.collect (docs/specs/project-collect.md): what the song needs beyond
// its generated instruments, read from the branch heads on the main thread.
struct ProjectPart {
    model::VersionStore::Heads heads;
    std::shared_ptr<const rack::Catalog> catalog;
    fs::path root, modules, scriptsFrom, scriptsTo, media;
    std::map<std::string, std::set<std::string>> moduleTypes;  // type id: branches
    struct MediaUse {
        std::string path;
        std::set<std::string> hashes, branches;
    };
    std::map<std::pair<fs::path, std::string>, MediaUse> mediaUses;
    std::vector<EngineApp::ProjectPlugin> plugins;
    bool catalogueEmpty = false;
    // Filled by the check and guarded on publication.
    Files files;  // every file the plan relied on: identity, or "" when absent
    std::vector<std::string> moduleWrites;         // types saveProjectModules should write
    std::map<fs::path, std::string> scriptWrites;  // new script copies
    dsp_commands::ScriptLibrary scripts{};
    std::optional<Error> blocked;
    Value instruments;  // music.collect's own report, for its own guard
};

struct Transfer {
    Direction direction;
    Options options;
    Snapshot song;
    std::map<std::string, Row> rows;
    dsp_commands::ScriptLibrary library{};
    Value report = Value::object();
    std::size_t preparedBytes = 0;
    std::size_t create = 0, newRecordings = 0, existing = 0;
    double newSeconds = 0;
    bool unsaved = false, catalogueEmpty = false;
    Value otherPlugins = Value::array(), missingPlugins = Value::array();
    std::shared_ptr<ProjectPart> project = nullptr;
};

Result<Transfer> plan(EngineApp& host, Direction direction, const Options& options) {
    if (host.history().replaying())
        return transferError("cannot transfer instruments during replay",
                             "finish the merge and check the project instruments");
    if (!options.dry && !options.expected)
        return transferError("check the instruments before writing",
                             "pass plan_hash as expect_hash", "/expect_hash");
    auto song = snapshot(host, direction);
    if (!song) return song.error();
    Transfer work{direction, options, std::move(*song), {}};
    // This is a check of the open project. Do not probe a plug-in, or
    // compare musical edits unrelated to the approved instrument files.
    work.unsaved = host.projectUnsaved();
    auto dependencies = host.currentPlugins();
    work.catalogueEmpty = dependencies.catalogueEmpty;
    for (const auto& plugin : dependencies.plugins) {
        if (isMusicInstrument(
                {plugin.format, plugin.id, plugin.name, plugin.vendor, plugin.version}))
            continue;
        const bool disabled = plugin.mode == LoadMode::Disable;
        auto other = Value::object({{"plugin", plugin.id},
                                    {"format", plugin.format},
                                    {"name", plugin.name},
                                    {"disabled", disabled}});
        if (!work.catalogueEmpty) {
            other["listed"] = plugin.resolved.has_value();
            if (!plugin.resolved) work.missingPlugins.push_back(plugin.id);
        }
        work.otherPlugins.push_back(std::move(other));
    }
    if (options.only) {
        for (const auto& key : *options.only) {
            if (!work.song.groups.contains(key) || !work.rows.try_emplace(key).second)
                return transferError("unknown or repeated instrument key",
                                     "use each key from this song once", "/only");
        }
    } else
        for (const auto& [key, group] : work.song.groups) work.rows.try_emplace(key);
    return work;
}

// Reject links at the directory and leaf, including dangling links. A
// project can name its own media folder, so bound it before any file I/O.
Status checkInside(const fs::path& root, const fs::path& folder, const std::string& what) {
    auto rel = folder.lexically_relative(root);
    auto unsafe = [&] {
        return transferError("the " + what + " folder is outside the project or has a link",
                             "keep media and instruments in ordinary folders inside the project",
                             "/project/media_dir");
    };
    if (rel.empty() || rel.is_absolute()) return unsafe();
    auto current = root;
    for (const auto& segment : rel) {
        if (segment == "..") return unsafe();
        current /= segment;
        std::error_code ec;
        const auto status = fs::symlink_status(current, ec);
        if (status.type() == fs::file_type::not_found) continue;
        if (ec || !fs::is_directory(status)) return unsafe();
    }
    if (!detail::resolvedInside(root, folder)) return unsafe();
    return {};
}
Status checkFolders(const Snapshot& song) {
    return checkInside(song.project.parent_path(), song.folder, "instrument");
}
Result<bool> present(const fs::path& file) {
    std::error_code ec;
    const auto status = fs::symlink_status(file, ec);
    if (status.type() == fs::file_type::not_found) return false;
    if (ec || !fs::is_regular_file(status)) return conflict(file);
    return true;
}
Status sameFile(const fs::path& path, std::size_t size, const std::string& hash) {
    std::error_code ec;
    if (fs::file_size(path, ec) != size || ec) return conflict(path);
    auto actual = sha256File(path);
    if (!actual || *actual != hash) return conflict(path);
    return {};
}
fs::path materialPath(const Snapshot& song, const Group& group) {
    return song.library / group.script / ("material-" + group.sample + ".wav");
}

Status checkLibraryFolder(const fs::path& library, const std::string& script) {
    const auto dir = library / script;
    std::error_code ec;
    const auto status = fs::symlink_status(dir, ec);
    if (status.type() == fs::file_type::not_found) return {};
    if (ec || !fs::is_directory(status) || !detail::resolvedInside(library, dir))
        return conflict(dir);
    return {};
}

// The worker validates bytes and retains immutable output. Remember the
// files it relied on so a later publication cannot install an instrument
// that has since been removed or edited in another window.
Result<Files> watched(const Snapshot& song, const Group& group, const fs::path& file) {
    SUPPLE_TRY(checkLibraryFolder(song.library, group.script));
    Files files;
    auto watch = [&](const fs::path& path) -> Status {
        auto exists = present(path);
        if (!exists) return exists.error();
        if (!*exists) return {};
        auto stamp = detail::files::identity(path, true);
        if (!stamp) return conflict(path);
        files.emplace(path, std::move(*stamp));
        return {};
    };
    SUPPLE_TRY(watch(file));
    const auto dir = song.library / group.script;
    SUPPLE_TRY(watch(dir / (group.script + ".cpp")));
    SUPPLE_TRY(watch(dir / "voice.lua"));
    if (!group.sample.empty()) SUPPLE_TRY(watch(materialPath(song, group)));
    return files;
}

Status collect(Transfer& work, const Group& group, Row& row, const fs::path& file, bool exists,
               const Cancel& cancel) {
    Installed installed{
        group.uses.front().id, work.song.library, group.script, group.plugin, {}, {}, {}};
    if (!group.sample.empty()) {
        const auto local = materialPath(work.song, group);
        installed.patch =
            Value::object({{"properties", Value::object({{"material", local.string()}})}});
    }
    auto out = collectVoice(file, installed, cancel);
    if (!out) return out.error();
    row.info["name"] = out->name;
    row.info["voice_hash"] = out->hash;
    row.info["bytes"] = static_cast<std::int64_t>(out->bytes.size());
    if (out->seconds > 0) row.info["material_seconds"] = out->seconds;
    if (exists) {
        // A valid but hand-edited file could contain extra text the
        // player did not choose to share. Require the clean export here.
        SUPPLE_TRY(sameFile(file, out->bytes.size(), out->hash));
        row.info["status"] = "collected";
        ++work.existing;
    } else {
        row.info["status"] = "collect";
        ++work.create;
        work.preparedBytes += out->bytes.size();
        if (out->seconds > 0) {
            ++work.newRecordings;
            work.newSeconds += out->seconds;
        }
        if (!work.options.dry && work.preparedBytes <= kGroupBytes) row.file = std::move(*out);
    }
    return {};
}

// Verify generated local sources before installing anything. Never
// overwrite a local edit, even when a document has the expected ID.
Status checkInstallation(const fs::path& library, const Group& group, const Live& live,
                         std::size_t materialSize, bool& installed) {
    SUPPLE_TRY(checkLibraryFolder(library, group.script));
    const auto dir = library / group.script;
    const auto check = [&](const std::string& name, std::size_t bytes,
                           const std::string& hash) -> Status {
        const auto path = dir / name;
        auto exists = present(path);
        if (!exists) return exists.error();
        if (!*exists) {
            installed = false;
            return {};
        }
        return sameFile(path, bytes, hash);
    };
    installed = true;
    SUPPLE_TRY(check(group.script + ".cpp", live.instrument.source.size(),
                     sha256Text(live.instrument.source)));
    SUPPLE_TRY(check("voice.lua", live.origin.size(), sha256Text(live.origin)));
    if (!group.sample.empty())
        SUPPLE_TRY(
            check("material-" + group.sample + ".wav", materialSize, "sha256:" + group.sample));
    return {};
}

Status bring(Transfer& work, const Group& group, Row& row, const fs::path& file, bool exists,
             const Cancel& cancel) {
    const auto& library = work.song.library;
    auto local = materialPath(work.song, group);
    if (!exists) {
        // This studio may already have everything the song needs. Verify
        // its own saved definition, including the local WAV, independently
        // of the sending studio's spelling of the path.
        Installed here{group.uses.front().id, library, group.script, group.plugin, {}, {}, {}};
        if (!group.sample.empty())
            here.patch =
                Value::object({{"properties", Value::object({{"material", local.string()}})}});
        auto stored = collectVoice(file, here, cancel);
        if (!stored) {
            if (stored.error().code == "job.cancelled") return stored.error();
            return transferError(
                "no collected file and no matching local instrument",
                "collect in the sending studio and copy the project's media folder");
        }
        row.info["name"] = stored->name;
        if (stored->seconds > 0) row.info["material_seconds"] = stored->seconds;
        row.info["voice_hash"] = stored->hash;
        row.info["local_only"] = true;
        ++work.existing;
    } else {
        auto cache = makeVoiceCache();
        auto loaded = readVoiceFile(*cache, file.string(), {}, cancel);
        if (!loaded) return loaded.error();
        const auto& doc = **loaded;
        if ((doc.sound && doc.media.hash != "sha256:" + group.sample) ||
            (!doc.sound && !group.sample.empty()))
            return transferError("the file carries a different recording",
                                 "collect the original recording again");
        VoiceFile isolated;
        isolated.source = doc.source;
        isolated.instrument = doc.instrument;
        isolated.seed = doc.seed;
        isolated.sound = doc.sound;
        auto voice = validateVoice(isolated, cancel);
        if (!voice) return voice.error();
        if (voice->id != group.plugin || voice->script != group.script)
            return transferError(
                "the file builds a different instrument",
                "collect it again and check that both studios run the same version");
        SUPPLE_TRY(dsp_commands::checkInstrument(voice->source, voice->id));
        SUPPLE_TRY(checkLibraryFolder(library, group.script));
        auto origin = prepareOrigin(library, *voice, isolated.source, cancel);
        if (!origin) return origin.error();
        row.info["name"] = voice->name;
        row.info["voice_hash"] = doc.hash;
        if (doc.sound) row.info["material_seconds"] = doc.sound->seconds();
        Live live;
        live.instrument = std::move(*voice);
        live.instrument.material.reset();
        live.materialHash = group.sample;
        live.origin = std::move(*origin);

        bool installed = false;
        SUPPLE_TRY(checkInstallation(library, group, live, doc.wav.size(), installed));
        if (!installed) {
            work.preparedBytes +=
                doc.wav.size() + live.instrument.source.size() + live.origin.size();
            if (!work.options.dry && work.preparedBytes <= kGroupBytes) {
                live.material = doc.wav;
                row.install = std::move(live);
            }
            ++work.create;
            row.info["status"] = "install";
        } else
            ++work.existing;
    }
    if (!row.info.find("status")) row.info["status"] = "installed";
    return {};
}

// Both parts of the media folder can hold recordings no longer in use.
// Count ordinary files at every depth. A link or incomplete traversal must
// never produce a reassuring zero. Keep huge unrelated trees bounded.
Value otherFiles(const Transfer& work, bool instruments, const Cancel& cancel = {}) {
    const auto& folder = work.song.folder;
    std::error_code ec;
    std::int64_t count = 0;
    std::size_t visited = 0;
    fs::recursive_directory_iterator it(instruments ? folder : folder.parent_path(), ec), end;
    if (ec == std::errc::no_such_file_or_directory) return 0;
    for (; !ec && it != end; it.increment(ec)) {
        const auto& path = it->path();
        if (!instruments && path == folder) {
            it.disable_recursion_pending();
            continue;
        }
        if (++visited > 65536 || (cancel && cancel())) return {};
        const auto status = it->symlink_status(ec);
        if (ec || fs::is_symlink(status)) return {};
        if (fs::is_directory(status)) continue;
        if (instruments && it.depth() == 0 && path.extension() == ".instrument" &&
            work.rows.contains(path.stem().string()))
            continue;
        ++count;
    }
    return ec ? Value{} : Value(count);
}

Status inspectProject(Transfer& work, const Cancel& cancel);

Status inspect(Transfer& work, const Cancel& cancel = {},
               const std::function<void(double, const std::string&)>& progress = {}) {
    SUPPLE_TRY(checkFolders(work.song));
    auto& out = work.report;
    const bool collecting = work.direction == Direction::Collect;
    out["folder"] = work.song.folder.string();
    out["branch"] = work.song.branch;
    out["scope"] = "branch_heads";
    out["operation"] = collecting ? "collect" : "bring";
    out["instruments"] = Value::array();
    out["ready"] = true;
    if (!work.rows.empty() && work.rows.size() <= kGroupLimit) {
        auto library = dsp_commands::inspectLibrary(work.song.library, cancel);
        if (!library) return library.error();
        work.library = std::move(*library);
    }
    Value guard = Value::array();
    std::size_t index = 0;
    for (auto& [key, row] : work.rows) {
        if (cancel && cancel())
            return Error("job.cancelled", "instrument transfer cancelled", {}, "check again");
        const auto& group = work.song.groups.at(key);
        const auto path = work.song.folder / (key + ".instrument");
        auto& info = row.info;
        info = Value::object({{"key", key},
                              {"plugin", group.plugin},
                              {"name", group.name},
                              {"path", path.string()},
                              {"uses", Value::array()}});
        if (!group.sample.empty()) info["material_hash"] = "sha256:" + group.sample;
        for (const auto& use : group.uses) {
            info["uses"].push_back(Value::object({{"branch", use.branch}, {"fx", use.id.str()}}));
            guard.push_back(use.path);
        }
        if (progress)
            progress(.9 * static_cast<double>(index) / static_cast<double>(work.rows.size()),
                     "Checking " + group.name);
        auto check = [&]() -> Status {
            if (group.disabled)
                return LoadOverrides::disabled({.id = group.plugin, .name = group.name});
            if (group.unsupported)
                return transferError(
                    "this instrument has a custom recording or opaque settings",
                    "restore its original installed recording or freeze and send the audio");
            if (work.rows.size() > kGroupLimit || work.preparedBytes > kGroupBytes) {
                info["status"] = "unchecked";
                return {};
            }
            SUPPLE_TRY(work.library.available(group.plugin, group.script));
            auto files = watched(work.song, group, path);
            if (!files) return files.error();
            row.files = std::move(*files);
            const bool exists = row.files.contains(path);
            return collecting ? collect(work, group, row, path, exists, cancel)
                              : bring(work, group, row, path, exists, cancel);
        };
        if (auto checked = check(); !checked) {
            if (checked.error().code == "job.cancelled") return checked.error();
            row.error = checked.error();
            auto& e = *row.error;
            e.path = "/instruments/" + std::to_string(index);
            if (e.hint.empty()) e.hint = "check the original voice and its recording";
            info["error"] = Value::object(
                {{"code", e.code}, {"message", e.message}, {"path", e.path}, {"hint", e.hint}});
            info["status"] = "blocked";
            out["ready"] = false;
        }
        out["instruments"].push_back(info);
        ++index;
    }
    if (work.rows.size() > kGroupLimit || work.preparedBytes > kGroupBytes) {
        out["ready"] = false;
        out["limit"] =
            "Choose at most 128 instruments and 256 MiB of new files at a time with only.";
    }
    out["create"] = static_cast<std::int64_t>(work.create);
    out["existing"] = static_cast<std::int64_t>(work.existing);
    out["bytes"] = static_cast<std::int64_t>(work.preparedBytes);
    std::int64_t recordings = 0;
    double seconds = 0;
    for (const auto& [key, row] : work.rows)
        if (const auto* duration = row.info.find("material_seconds")) {
            ++recordings;
            seconds += duration->asDouble();
        }
    out["recordings"] = recordings;
    out["recording_seconds"] = seconds;
    if (collecting) {
        out["new_recordings"] = static_cast<std::int64_t>(work.newRecordings);
        out["new_recording_seconds"] = work.newSeconds;
        out["other_files"] = otherFiles(work, true, cancel);
    }
    guard.push_back(work.song.library.string());
    guard.push_back(work.song.project.string());
    out["plan_hash"] = sha256Text(json::writeCanonical(guard) + json::writeCanonical(out));
    if (collecting) out["media_files"] = otherFiles(work, false, cancel);
    out["unsaved"] = work.unsaved;
    out["other_plugins"] = work.otherPlugins;
    out["catalogue_empty"] = work.catalogueEmpty;
    out["missing_plugins"] = work.missingPlugins;
    if (work.project) return inspectProject(work, cancel);
    return {};
}

// Compatibility with the old edit. New installations never change a project.
// No plug-in lookup, installation or file access is necessary on replay.
struct Link {
    Id fx;
    std::string plugin, from, to;
};
const auto& linkSchema() {
    static const auto schema = schema::object<Link>("music_bring_commit")
                                   .field("fx", &Link::fx, model::idSchema())
                                   .field("plugin", &Link::plugin)
                                   .field("from", &Link::from)
                                   .field("to", &Link::to)
                                   .build();
    return schema;
}
Result<Value> applyLink(const Link& link, Context& context) {
    auto& host = app(context);
    const auto song = host.view();
    const auto* fx = song.fx.find(link.fx);
    if (!fx || fx->state || fx->plugin.id != link.plugin || !isMusicInstrument(fx->plugin))
        return stale();
    const auto* old = fx->patch ? materialLocation(*fx->patch) : nullptr;
    if (!old || *old != link.from || digestOf(link.from).empty() ||
        digestOf(link.from) != digestOf(link.to))
        return stale();
    if (model::frozenOwner(song, link.fx) || model::frozenRackHome(song, link.fx))
        return Error("track.frozen", "a frozen channel cannot be relinked", "/fx",
                     "unfreeze the channel first");
    host.txn().modify<model::FxInstance>(
        link.fx, [&](auto& target) { (*target.patch)["properties"]["material"] = link.to; });
    return Value::object({{"fx", link.fx.str()}});
}

Status install(EngineApp& host, Transfer& work) {
    if (work.rows.empty()) return {};
    const auto& song = work.song;
    std::set<std::string> seen;
    if (work.create) {
        std::error_code ec;
        fs::create_directories(song.library, ec);
        if (ec)
            return transferError("cannot create the script library",
                                 "check its location and permissions");
        for (const auto& [key, row] : work.rows) {
            if (!row.install) continue;
            const auto& group = song.groups.at(key);
            bool existing = false;
            SUPPLE_TRY(checkInstallation(song.library, group, *row.install,
                                         row.install->material.size(), existing));
        }
        const dsp_commands::Host owner(host, {.sampleRate = host.head().project->sampleRate},
                                       host.rendersDir());
        for (const auto& [key, row] : work.rows) {
            if (!row.install) continue;
            const auto& live = *row.install;
            if (seen.insert(live.instrument.id).second)
                SUPPLE_TRY(dsp_commands::storeInstrument(owner, live.instrument.script,
                                                         live.instrument.source));
            if (!live.materialHash.empty()) {
                auto file = saveMaterial(live, song.library);
                if (!file) return file.error();
            }
            SUPPLE_TRY(storeOrigin(song.library, live.instrument, live.origin));
        }
    }
    // Scan just once for the whole band. Explicit plug-in overrides
    // (including a disabled player) remain in force.
    auto plugins = host.plugins(host::Rescan::Changed);
    if (!plugins) return plugins.error();
    std::vector<Id> restart;
    for (const auto& [key, row] : work.rows) {
        const auto& group = song.groups.at(key);
        if (std::none_of(plugins->begin(), plugins->end(),
                         [&](const auto& p) { return p.format == "clap" && p.id == group.plugin; }))
            return Error("music.player", "saved " + group.name + " but the player did not list it",
                         "/instruments",
                         "add Script Player to the plug-in search path, rescan and try again");
        if (auto info = host.findPlugin(group.plugin); !info) return info.error();
        for (const auto& use : group.uses) {
            // Branches can reuse IDs. Retry a failed binding even when
            // another window already restored the WAV and we wrote nothing.
            if (use.branch == song.branch && (row.install || !host.instanceOf(use.id)))
                restart.push_back(use.id);
        }
    }
    if (host.engine()) host.restartPlayers(restart);
    return {};
}

Result<Value> publishTransfer(EngineApp& host, Transfer& work) {
    if (work.options.dry) return work.report;
    if (work.report["plan_hash"] != *work.options.expected) return stale();
    for (const auto& [key, row] : work.rows)
        if (row.error) return *row.error;
    if (work.report["ready"] != true)
        return transferError("the selection is too large", "choose fewer instruments with only");
    if (work.newRecordings && !work.options.recordings)
        return transferError("the selection includes entire recordings",
                             "confirm the durations and set include_recordings=true to share them",
                             "/include_recordings");
    auto now = snapshot(host, work.direction);
    if (!now || *now != work.song || host.history().replaying()) return stale();
    SUPPLE_TRY(checkFolders(work.song));
    if (!work.rows.empty() && !work.library.current(work.song.library)) return stale();
    for (const auto& [key, row] : work.rows) {
        auto files =
            watched(work.song, work.song.groups.at(key), work.song.folder / (key + ".instrument"));
        if (!files || *files != row.files) return stale();
    }
    if (work.direction == Direction::Collect) {
        if (work.report["other_files"] != otherFiles(work, true)) return stale();
        if (work.create) {
            std::error_code ec;
            fs::create_directories(work.song.folder, ec);
            if (ec)
                return transferError("cannot create the instruments folder",
                                     "check project folder permissions");
            SUPPLE_TRY(checkFolders(work.song));
            for (const auto& [key, row] : work.rows)
                if (row.file) SUPPLE_TRY(publishVoiceFile(*row.file));
        }
    } else
        SUPPLE_TRY(install(host, work));
    work.report["written"] = static_cast<std::int64_t>(work.create);
    work.report["version"] = host.head().version;
    return work.report;
}

// --- project.collect --------------------------------------------------------------------------
// One guarded plan for everything a song needs elsewhere: the generated
// instruments (exactly music.collect), the user's rack module sources (as
// project.save copies them), DSP script sources, media and other plug-ins.
// Anything that cannot travel in the folder is listed, never left out.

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
    auto id = detail::files::identity(file, true);
    if (!id) return conflict(file);
    return std::move(*id);
}

std::shared_ptr<ProjectPart> projectPart(EngineApp& host, const Snapshot& song) {
    auto part = std::make_shared<ProjectPart>();
    part->heads = host.versions().heads();
    part->catalog = host.modules();
    part->root = song.project.parent_path();
    part->modules = part->root / "modules";
    part->scriptsFrom = host.scriptDir();
    part->media = host.mediaDir();
    part->scriptsTo = part->media / "scripts";
    for (const auto& name : host.versions().branches()) {
        const auto head = host.versions().head(name);
        if (!head) continue;
        for (const auto& row : head->modules) part->moduleTypes[row.value->type].insert(name);
        for (const auto& row : head->media) {
            const auto& source = *row.value;
            const fs::path named = source.path;
            const auto file =
                (named.is_absolute() ? named : part->media / named).lexically_normal();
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

Status inspectProject(Transfer& work, const Cancel& cancel) {
    auto& part = *work.project;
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
            } else if (auto old = readTextFile(file, detail::kMaxModuleBytes);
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
    auto library = dsp_commands::inspectLibrary(part.scriptsFrom, cancel);
    if (!library) return library.error();
    part.scripts = std::move(*library);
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
        auto owners = part.scripts.owners.equal_range(p.id);
        if (p.format != "clap") owners.first = owners.second;
        const auto first = owners.first, last = owners.second;
        if (first != last) {
            const auto at = "/scripts/rows/" + std::to_string(scripts.asArray().size());
            auto check = [&]() -> Status {
                if (std::next(first) != last)
                    return projectError("more than one DSP script has the id " + p.id,
                                        "give each script its own id", {});
                const auto& script = first->second;
                const auto from = part.scriptsFrom / script / (script + ".cpp");
                const auto to = part.scriptsTo / script / (script + ".cpp");
                row["script"] = script;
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
    // with the bytes the project recorded, travels with it.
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
        else if (fs::path(use.path).is_absolute() || !detail::resolvedInside(part.root, file))
            state = "external";
        else if (auto identity = detail::files::identity(file, true); !identity)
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
            unresolve("media", use.path, state, "find the file and import it again");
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

Result<Value> publishProject(EngineApp& host, Transfer& work) {
    auto& part = *work.project;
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
        host.modules() != part.catalog || !part.scripts.current(part.scriptsFrom))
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

Result<Value> publish(EngineApp& host, Transfer& work) {
    return work.project ? publishProject(host, work) : publishTransfer(host, work);
}

Result<Value> run(Transfer&& planned, Context& context) {
    auto& host = app(context);
    auto& bus = context.service<cmd::Dispatcher>();
    const auto options = planned.options;
    auto work = std::optional<Transfer>(std::move(planned));
    if (!options.job) {
        SUPPLE_TRY(inspect(*work));
        return publish(host, *work);
    }
    auto& jobs = context.service<cmd::JobManager>();
    const auto origin = context.origin();
    const auto id = jobs.create(origin.type == cmd::Origin::Type::Ui && options.dry
                                    ? cmd::JobManager::Retention::Transient
                                    : cmd::JobManager::Retention::Public);
    auto flag = jobs.cancellationFlag(id);
    host.startJob([&host, &bus, &jobs, id, flag, work = std::move(*work)](StopToken stop) mutable {
        auto cancelled = [&] { return flag->load() || stop.stop_requested(); };
        auto progress = [&](double part, const std::string& message) {
            (void)jobs.progress(id, part, message);
        };
        auto checked = inspect(work, cancelled, progress);
        if (cancelled()) return;
        if (!checked) {
            (void)jobs.fail(id, checked.error());
            return;
        }
        if (work.options.dry) {
            (void)jobs.complete(id, work.report);
            return;
        }
        progress(.95, work.project                           ? "Collecting the project"
                      : work.direction == Direction::Collect ? "Collecting instruments"
                                                             : "Installing instruments");
        bus.post(
            "music.transfer.complete",
            [&host, &jobs, id, work = std::move(work)]() mutable -> Status {
                if (jobs.cancelled(id)) return {};
                auto result = publish(host, work);
                if (!result) return jobs.fail(id, result.error());
                return jobs.complete(id, *result);
            },
            cmd::Dispatcher::PostKind::Edit);
    });
    return Value::object({{"job", id}});
}

Result<Value> transfer(const Options& options, Direction direction, Context& context) {
    auto work = plan(app(context), direction, options);
    if (!work) return work.error();
    return run(std::move(*work), context);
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
    work->project = projectPart(host, work->song);
    return run(std::move(*work), context);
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

void registerTransfer(cmd::Registry& registry) {
    for (auto direction : {Direction::Collect, Direction::Bring}) {
        const bool collect = direction == Direction::Collect;
        Command<Options, Value> c(collect ? "music.collect" : "music.bring", Kind::Action);
        c.summary = collect ? "Pack the project's generated instruments with its media."
                            : "Install the project's collected instruments in this studio.";
        c.description =
            collect
                ? "Check the generated players on every branch head. Inspect ready, instruments, "
                  "unsaved, other_plugins, other_files and recording_seconds. With dry_run=false "
                  "and expect_hash from plan_hash, create independent .instrument files under "
                  "project media. Set include_recordings=true for new_recordings. Existing "
                  "recordings and other media always travel with that folder. Save before sending."
                : "Check collected instruments for all branches. Inspect ready and instruments, "
                  "then use dry_run=false with expect_hash from plan_hash. Installs verified "
                  "local players and recordings without editing the song. Other plug-ins are "
                  "listed separately. Check missing_plugins and catalogue_empty as well.";
        c.args = transferSchema(direction);
        c.tags = {"music", "code"};
        c.examples = {{collect ? "Check what the project would share"
                               : "Check the song before installing any instruments",
                       Value::object(), Value("<any>"), "saved"}};
        c.run = [direction](const Options& o, Context& ctx) { return transfer(o, direction, ctx); };
        registry.add(std::move(c));
    }
    {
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
    Command<Link, Value> command("music.bring.commit", Kind::Edit, cmd::Exposure::Internal);
    command.summary = "Relink one installed instrument recording on an existing player.";
    command.args = linkSchema();
    command.run = applyLink;
    addChecked(registry, std::move(command));
}
}  // namespace supple::engine::music_code

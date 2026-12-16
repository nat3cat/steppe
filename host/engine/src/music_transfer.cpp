// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio

// A studio handoff transfers the installed definitions, never settings
// baked into new defaults. Only an explicit request reads the documents.
// Project open, history and branch replay know nothing about installation.
#include "media_files.h"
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
            schema::string().pattern("^sha256:[a-f0-9]{64}$",
                                     "The plan_hash from a successful check of this selection."));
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

// Only the filename identifies a recording in another studio. Its parent
// can use either path separator. It is never a file the recipient opens.
const Value* materialLocation(const model::FxInstance& fx) {
    const auto* props = fx.patch && fx.patch->isObject() ? fx.patch->find("properties") : nullptr;
    return props && props->isObject() ? props->find("material") : nullptr;
}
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
    bool frozen;
    bool operator==(const Use&) const = default;
};
struct Group {
    std::string plugin, name, script, sample;
    std::vector<Use> uses;
    bool unsupported = false;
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
            const auto* material = materialLocation(fx);
            auto path = material && material->isString() ? material->asString() : std::string{};
            auto hash = digestOf(path);
            const bool unsupported =
                fx.state || (material && hash.empty()) || (fx.patch && !fx.patch->isObject());
            auto key = digest + (unsupported ? "-unknown" : hash.empty() ? "" : "-" + hash);
            auto& group = result.groups[key];
            group.plugin = fx.plugin.id;
            group.name = fx.plugin.name;
            group.script = "music_" + digest;
            group.sample = hash;
            group.unsupported = unsupported;
            group.uses.push_back({branch, row.id, std::move(path),
                                  !hash.empty() && (model::frozenOwner(song, row.id) ||
                                                    model::frozenRackHome(song, row.id))});
        }
    };
    if (direction == Direction::Bring)
        scan(result.branch, host.head());
    else
        for (const auto& name : host.versions().branches())
            if (const auto head = host.versions().head(name)) scan(name, *head);
    return result;
}

using Files = std::map<fs::path, std::pair<std::uintmax_t, fs::file_time_type>>;
struct Row {
    Files files;
    Value info;
    std::optional<Error> error;
    std::optional<Export> file;
    std::optional<Live> install;
    std::vector<Id> relink;
};
struct Transfer {
    Direction direction;
    Options options;
    Snapshot song;
    std::map<std::string, Row> rows;
    dsp_commands::ScriptLibrary library{};
    Value report = Value::object();
    std::size_t preparedBytes = 0;
    std::size_t create = 0, recordings = 0, relink = 0, existing = 0;
    double seconds = 0;
};

Result<Transfer> plan(EngineApp& host, Direction direction, const Options& options) {
    if (host.replaying())
        return transferError("cannot transfer instruments during replay",
                             "finish the merge and check the project instruments");
    if (!options.dry && !options.expected)
        return transferError("check the instruments before writing",
                             "pass plan_hash as expect_hash", "/expect_hash");
    auto song = snapshot(host, direction);
    if (!song) return song.error();
    Transfer work{direction, options, std::move(*song), {}};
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
Status checkFolders(const Snapshot& song) {
    const auto root = song.project.parent_path();
    auto rel = song.folder.lexically_relative(root);
    auto unsafe = [] {
        return transferError("the instrument folder is outside the project or has a link",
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
    if (!detail::resolvedInside(root, song.folder)) return unsafe();
    return {};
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
// files it relied on so a later publication cannot relink an instrument
// that has since been removed or edited in another window.
Result<Files> watched(const Snapshot& song, const Group& group, const fs::path& file) {
    SUPPLE_TRY(checkLibraryFolder(song.library, group.script));
    Files files;
    auto watch = [&](const fs::path& path) -> Status {
        auto exists = present(path);
        if (!exists) return exists.error();
        if (!*exists) return {};
        std::error_code ec;
        auto size = fs::file_size(path, ec);
        if (ec) return conflict(path);
        auto date = fs::last_write_time(path, ec);
        if (ec) return conflict(path);
        files.emplace(path, std::pair{size, date});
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
        for (const auto& use : group.uses) {
            std::error_code ec;
            const fs::path original = std::u8string(use.path.begin(), use.path.end());
            if (!original.is_absolute() || original.filename() != local.filename() ||
                (original.parent_path() != local.parent_path() &&
                 !fs::equivalent(original.parent_path(), local.parent_path(), ec)))
                return transferError("this recording isn't bound to its installed copy",
                                     "bring the instrument into this studio first or reinstall it "
                                     "from the original score");
        }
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
            ++work.recordings;
            work.seconds += out->seconds;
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
                     "sha256:" + sha256Hex(live.instrument.source)));
    SUPPLE_TRY(check("voice.lua", live.origin.size(), "sha256:" + sha256Hex(live.origin)));
    if (!group.sample.empty())
        SUPPLE_TRY(
            check("material-" + group.sample + ".wav", materialSize, "sha256:" + group.sample));
    return {};
}

Status bring(Transfer& work, const Group& group, Row& row, const fs::path& file, bool exists,
             const Cancel& cancel) {
    const auto& library = work.song.library;
    auto local = materialPath(work.song, group);
    for (const auto& use : group.uses) {
        if (use.path.empty() || use.path == local.string()) continue;
        if (use.frozen)
            return Error("track.frozen", "a frozen channel still uses the other studio's path",
                         "/fx/" + use.id.str(),
                         "unfreeze it before relinking or select other instruments");
        row.relink.push_back(use.id);
    }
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
                "collect it again and check that both studios use the same music generator");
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
    if (!row.info.find("status")) row.info["status"] = row.relink.empty() ? "installed" : "relink";
    work.relink += row.relink.size();
    row.info["relink"] = static_cast<std::int64_t>(row.relink.size());
    return {};
}

Result<std::int64_t> otherFiles(const Transfer& work) {
    std::int64_t extra = 0;
    std::error_code ec;
    for (fs::directory_iterator it(work.song.folder, ec), end; !ec && it != end; it.increment(ec)) {
        const auto& f = it->path();
        if (f.extension() != ".instrument" || !work.rows.contains(f.stem().string())) ++extra;
    }
    if (ec && ec != std::errc::no_such_file_or_directory)
        return transferError("cannot inspect the project's instruments folder",
                             "check folder permissions");
    return extra;
}

Status inspect(Transfer& work, const Cancel& cancel = {},
               const std::function<void(double, const std::string&)>& progress = {}) {
    SUPPLE_TRY(checkFolders(work.song));
    auto& out = work.report;
    const bool collecting = work.direction == Direction::Collect;
    out["folder"] = work.song.folder.string();
    out["branch"] = work.song.branch;
    out["scope"] = collecting ? "branch_heads" : "current_branch";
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
    if (collecting) {
        out["recordings"] = static_cast<std::int64_t>(work.recordings);
        out["recording_seconds"] = work.seconds;
        auto files = otherFiles(work);
        if (!files) return files.error();
        out["other_files"] = *files;
    } else
        out["relink"] = static_cast<std::int64_t>(work.relink);
    guard.push_back(work.song.library.string());
    guard.push_back(work.song.project.string());
    out["plan_hash"] =
        "sha256:" + sha256Hex(json::writeCanonical(guard) + json::writeCanonical(out));
    return {};
}

// The only project edit is a new spelling of the very same recording.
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
    const auto* old = materialLocation(*fx);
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

Status install(EngineApp& host, cmd::Dispatcher& bus, const cmd::Origin& origin, Transfer& work) {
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
    auto plugins = host.plugins(true);
    if (!plugins) return plugins.error();
    std::optional<Id> missing;
    for (const auto& [key, row] : work.rows) {
        const auto& group = song.groups.at(key);
        if (std::none_of(plugins->begin(), plugins->end(),
                         [&](const auto& p) { return p.format == "clap" && p.id == group.plugin; }))
            return Error("music.player", "saved " + group.name + " but the player did not list it",
                         "/instruments",
                         "add Script Player to the plug-in search path, rescan and try again");
        if (auto info = host.findPlugin(group.plugin); !info) return info.error();
        for (const auto& use : group.uses)
            if (!host.instanceOf(use.id)) missing = use.id;
    }
    if (work.relink) {
        auto edited = bus.transact("Relink instrument recordings", origin, [&]() -> Result<Value> {
            for (const auto& [key, row] : work.rows) {
                const auto& group = song.groups.at(key);
                for (Id id : row.relink) {
                    const auto* fx = host.head().fx.find(id);
                    if (!fx || !materialLocation(*fx)) return stale();
                    Link link{id, group.plugin, materialLocation(*fx)->asString(),
                              materialPath(song, group).string()};
                    auto made =
                        bus.execute({"music.bring.commit", linkSchema().encode(link), origin});
                    if (!made) return made.error();
                }
            }
            return Value::object();
        });
        if (!edited) return edited.error();
    } else if (missing && host.engine()) {
        // With no model edit a running plan still needs to discover all
        // the newly available players.
        host.restartFx(*missing);
    }
    return {};
}

Result<Value> publishTransfer(EngineApp& host, cmd::Dispatcher& bus, const cmd::Origin& origin,
                              Transfer& work) {
    if (work.options.dry) return work.report;
    if (work.report["plan_hash"] != *work.options.expected) return stale();
    for (const auto& [key, row] : work.rows)
        if (row.error) return *row.error;
    if (work.report["ready"] != true)
        return transferError("the selection is too large", "choose fewer instruments with only");
    if (work.recordings && !work.options.recordings)
        return transferError("the selection includes entire recordings",
                             "confirm the durations and set include_recordings=true to share them",
                             "/include_recordings");
    auto now = snapshot(host, work.direction);
    if (!now || *now != work.song || host.replaying()) return stale();
    SUPPLE_TRY(checkFolders(work.song));
    if (!work.rows.empty() && !work.library.current(work.song.library)) return stale();
    for (const auto& [key, row] : work.rows) {
        auto files =
            watched(work.song, work.song.groups.at(key), work.song.folder / (key + ".instrument"));
        if (!files || *files != row.files) return stale();
    }
    if (work.direction == Direction::Collect) {
        auto extra = otherFiles(work);
        if (!extra || work.report["other_files"] != *extra) return stale();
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
        SUPPLE_TRY(install(host, bus, origin, work));
    work.report["written"] = static_cast<std::int64_t>(work.create);
    work.report["version"] = host.head().version;
    return work.report;
}

Result<Value> transfer(const Options& options, Direction direction, Context& context) {
    auto& host = app(context);
    auto& bus = context.service<cmd::Dispatcher>();
    auto work = plan(host, direction, options);
    if (!work) return work.error();
    if (!options.job) {
        SUPPLE_TRY(inspect(*work));
        return publishTransfer(host, bus, context.origin(), *work);
    }
    auto& jobs = context.service<cmd::JobManager>();
    const auto origin = context.origin();
    const auto id = jobs.create(origin.type == cmd::Origin::Type::Ui && options.dry
                                    ? cmd::JobManager::Retention::Transient
                                    : cmd::JobManager::Retention::Public);
    auto flag = jobs.cancellationFlag(id);
    host.startJob(
        [&host, &bus, &jobs, origin, id, flag, work = std::move(*work)](StopToken stop) mutable {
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
            progress(.95, work.direction == Direction::Collect ? "Collecting instruments"
                                                               : "Installing instruments");
            bus.post(
                "music.transfer.complete",
                [&host, &bus, &jobs, origin, id, work = std::move(work)]() mutable -> Status {
                    if (jobs.cancelled(id)) return {};
                    auto result = publishTransfer(host, bus, origin, work);
                    if (!result) return jobs.fail(id, result.error());
                    return jobs.complete(id, *result);
                },
                cmd::Dispatcher::PostKind::Edit);
        });
    return Value::object({{"job", id}});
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
                ? "Check the original players on every branch head of the saved project. Inspect "
                  "ready, "
                  "instruments, other_files and recording_seconds. With dry_run=false and "
                  "expect_hash "
                  "from plan_hash, create independent .instrument files in the project's media "
                  "folder. "
                  "Set include_recordings=true to share complete recordings. Existing files stay "
                  "put."
                : "Check the current branch's collected .instrument files without installing them. "
                  "Inspect ready and instruments, then use dry_run=false with expect_hash from "
                  "plan_hash. "
                  "Installs verified local scripts, then relinks sample paths in one project undo "
                  "step. "
                  "Undo leaves the library intact. Use on each branch after moving a song.";
        c.args = transferSchema(direction);
        c.tags = {"music", "code"};
        c.examples = {{collect ? "Check what the project would share"
                               : "Check the song before installing any instruments",
                       Value::object(), Value("<any>"), "saved"}};
        c.run = [direction](const Options& o, Context& ctx) { return transfer(o, direction, ctx); };
        registry.add(std::move(c));
    }
    Command<Link, Value> command("music.bring.commit", Kind::Edit, cmd::Exposure::Internal);
    command.summary = "Relink one installed instrument recording on an existing player.";
    command.args = linkSchema();
    command.run = applyLink;
    addChecked(registry, std::move(command));
}
}  // namespace supple::engine::music_code

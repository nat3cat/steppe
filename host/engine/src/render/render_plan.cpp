// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "render/render_plan.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <set>
#include <tuple>

#include "commands/command_helpers.h"
#include "disk/disk_room.h"
#include "rack/rack_pool.h"
#include "render/render_host.h"
#include "render/render_names.h"
#include "supple/audio/audio_store.h"
#include "supple/base/files.h"
#include "supple/base/paths.h"
#include "supple/engine/app.h"
#include "supple/engine/media_cache.h"
#include "supple/model/env_curve.h"

namespace supple::engine {
namespace {

Error pathError(std::string message) {
    return Error("render.path", std::move(message), "/pattern",
                 "use a relative pattern beneath a readable and writable renders directory; "
                 "remove traversal components or symlinks that escape it");
}

Error coverError(std::string message, std::string hint) {
    return renderArgsError(std::move(message), "/metadata/cover", std::move(hint));
}

// metadata.cover: a PNG or JPEG of at most 10 MiB inside the project folder.
// Without `whole`, its size and first bytes are checked only.
Status readCover(EngineApp& app, const std::string& cover, bool whole, RenderPlan& out) {
    constexpr std::uintmax_t kMaxCover = 10u << 20;
    if (app.projectPath().empty())
        return coverError("a cover needs a saved project",
                          "save the project, then give the cover relative to its folder");
    const fs::path folder = app.projectDir();
    const fs::path rel = fs::path(cover).lexically_normal();
    std::error_code ec;
    const auto resolved = fs::weakly_canonical(folder / rel, ec);
    const auto inside = resolved.lexically_relative(fs::weakly_canonical(folder, ec));
    if (rel.empty() || rel.is_absolute() || ec || inside.empty() || *inside.begin() == "..")
        return coverError("the cover must be inside the project folder",
                          "copy the image into the project folder and name it relative to it");
    const auto unreadable = [&] {
        return coverError("cannot read the cover " + rel.generic_string(),
                          "give a PNG or JPEG of at most 10 MiB in the project folder");
    };
    const auto size = fs::file_size(resolved, ec);
    if (ec || size > kMaxCover) return unreadable();
    std::array<std::uint8_t, 8> b{};
    std::ifstream in(resolved, std::ios::binary);
    in.read(reinterpret_cast<char*>(b.data()), static_cast<std::streamsize>(b.size()));
    if (!in && !in.eof()) return unreadable();
    if (b[0] == 0x89 && b[1] == 'P' && b[2] == 'N' && b[3] == 'G')
        out.coverMime = "image/png";
    else if (b[0] == 0xFF && b[1] == 0xD8 && b[2] == 0xFF)
        out.coverMime = "image/jpeg";
    else
        return coverError("the cover is not a PNG or JPEG", "give a PNG or JPEG image");
    if (!whole) return {};
    auto bytes = readFile(resolved, kMaxCover);
    if (!bytes) return unreadable();
    out.cover = std::move(*bytes);
    return {};
}

std::uint64_t outputSeed(std::uint64_t seed, std::size_t index) {
    if (index == 0) return seed;  // the first output keeps the project's dither
    std::uint64_t z = seed + 0x9E3779B97F4A7C15ull * index;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

RenderEncoding encodingOf(const rs::Output& o, int chainRate, std::uint64_t seed,
                          std::size_t index) {
    RenderEncoding e;
    e.format = o.format;
    e.bitDepth = static_cast<int>(o.bitDepth.value_or(0));
    e.dither = o.dither.value_or(rs::Dither::Tpdf);  // ignored for float and lossy
    e.sampleRate = outputSampleRate(o, chainRate);
    if (o.mp3) {
        e.mp3Mode = o.mp3->mode.value_or(rs::Mp3Mode::Cbr);
        e.mp3Bitrate = static_cast<int>(o.mp3->bitrateKbps.value_or(320));
        e.mp3VbrQuality = static_cast<int>(o.mp3->vbrQuality.value_or(2));
    }
    e.vorbisQuality = o.vorbisQuality.value_or(6.0);
    e.ditherSeed = outputSeed(seed, index);
    return e;
}

// The text before a later output's extension when it gives none and an earlier
// output has the same extension: ".16", ".128k", ".q6".
std::string defaultSuffix(const RenderEncoding& e) {
    if (e.bitDepth) return "." + std::to_string(e.bitDepth);
    if (e.format == rs::Format::Mp3)
        return e.mp3Mode == rs::Mp3Mode::Cbr ? "." + std::to_string(e.mp3Bitrate) + "k"
                                             : ".V" + std::to_string(e.mp3VbrQuality);
    return ".q" + compactNumber(e.vorbisQuality);
}

// Whether audio is patched to a rack's Out. A source this build does not know,
// or a port it cannot find, counts as audio.
bool carriesAudio(const rack::Catalog& catalog, const model::Session& s, model::Id out) {
    return std::any_of(s.cables.begin(), s.cables.end(), [&](const auto& e) {
        const model::Cable& cable = *e.value;
        if (cable.to.object != out) return false;
        const model::RackModule* from = s.modules.find(cable.from.object);
        const auto* entry = from ? catalog.find(from->type) : nullptr;
        if (!entry) return true;
        for (const auto& port : entry->type->ports())
            if (port.output && port.key == cable.from.key)
                return port.signal == rack::sd::PortModel::Signal::Audio;
        return true;
    });
}

// A channel that can produce no audio, by what feeds it: it has racks, no Out of
// theirs has audio patched to it, and nothing else is on it or goes into it.
// `modulate`'s Modulators channel is the usual one. A channel without a rack is
// not one: it is silent only because nothing was put on it yet.
bool controlOnlyChannel(EngineApp& app, const model::Session& s, model::Id id) {
    const model::Track* track = s.tracks.find(id);
    if (!track || track->type != model::StripType::Channel || !track->chain.empty() ||
        !track->inputChain.empty() || !track->children.empty() || track->freeze ||
        track->record.midiInput)
        return false;
    for (const auto& item : s.items)
        if (item.value->track == id) return false;
    const rack::Catalog& catalog = *app.instances().racks().catalog();
    // Its record input is such a route too: another rack's Out, or a hardware input.
    for (const auto& route : s.routes)
        if (route.value->to.track == id &&
            (!route.value->from.module || carriesAudio(catalog, s, *route.value->from.module)))
            return false;
    bool racks = false;
    for (const auto& rack : s.racks) {
        if (rack.value->track != id) continue;
        racks = true;
        for (const auto& module : s.modules)
            if (module.value->rack == rack.id && module.value->type == model::kOutModule &&
                carriesAudio(catalog, s, module.id))
                return false;
    }
    return racks;
}

// How long the task's range lasts in its file, without the tail. A playrate
// envelope is summed over 5 ms steps: near enough for a list.
double fileSeconds(const RenderTask& task) {
    const model::Session& s = task.session;
    const double start = task.settings.startSeconds, end = task.settings.endSeconds;
    const auto envelope =
        task.settings.applyMasterPlayrate ? model::activePlayrateEnvelope(s) : std::nullopt;
    if (!envelope) return (end - start) / task.playrate();
    const auto points = model::playedPoints(s, *envelope);
    const bool timed = s.envelopes.find(*envelope)->timebase == model::Timebase::Time;
    const auto steps = static_cast<std::int64_t>(std::ceil((end - start) / 0.005));
    const double step = (end - start) / static_cast<double>(steps);
    double seconds = 0;
    for (std::int64_t i = 0; i < steps; ++i) {
        const double at = start + (static_cast<double>(i) + 0.5) * step;
        seconds += step / model::pointsValueAt(points, timed ? at : s.timeMap->beatAt(at),
                                               task.playrate());
    }
    return seconds;
}

double beatOf(const model::Session& s, double position, model::Timebase timebase) {
    return timebase == model::Timebase::Time ? s.timeMap->beatAt(position) : position;
}

class RenderPlanner {
  public:
    RenderPlanner(EngineApp& engine, const RenderInput& input)
        : app(engine), in(input), s(input.session), e(input.settings) {}

    Result<RenderPlan> run(bool dry) {
        out.operation = in.operation;
        out.settings = e;
        out.branch = in.branch;
        out.version = s.version;
        out.analyze = in.sel.analyze;
        out.performance = in.performance;
        if (e.metadata && e.metadata->cover)
            SUPPLE_TRY(readCover(app, *e.metadata->cover, !dry, out));
        for (std::size_t i = 0; i < e.outputs->size(); ++i)
            encodings.push_back(
                encodingOf((*e.outputs)[i], static_cast<int>(*e.sampleRate), s.project->seed, i));
        pattern = in.sel.name.value_or(in.operation == rs::Source::Mix     ? *e.pattern->mix
                                       : in.operation == rs::Source::Stems ? *e.pattern->stems
                                                                           : *e.pattern->regions);
        std::error_code ec;
        root = fs::weakly_canonical(app.rendersDir(), ec);
        if (ec) return pathError("cannot resolve renders directory");
        if (in.operation == rs::Source::Mix)
            SUPPLE_TRY(addMix());
        else if (in.operation == rs::Source::Stems)
            SUPPLE_TRY(addStems());
        else
            SUPPLE_TRY(addRegions());
        if (out.tasks.empty() && out.skipped.size() == 0)
            return Error("render.empty", "render selection produced no files", {},
                         "select at least one region or matrix cell");
        if (!dry) SUPPLE_TRY(checkRoom());
        return std::move(out);
    }

  private:
    // The mix's masters (ADR-0056): `master` for this call, else the settings'
    // masters, else the main master alone.
    Result<std::vector<Id>> mixMasters() const {
        if (in.sel.master) {
            auto id = master();
            if (!id) return std::move(id).error();
            return std::vector<Id>{*id};
        }
        if (!e.masters) return std::vector<Id>{model::kMaster};
        std::vector<Id> masters;
        for (const auto& text : *e.masters) {
            auto id = existing<model::Track>(s, text, "/masters");
            if (!id) return std::move(id).error();
            if (s.tracks.find(*id)->type != model::StripType::Master)
                return Error("render.masters", "not a master: " + text, "/masters",
                             "list master ids from track.list (type master)");
            if (std::find(masters.begin(), masters.end(), *id) == masters.end())
                masters.push_back(*id);
        }
        return masters;
    }
    Result<Id> master() const {
        auto id = existing<model::Track>(s, *in.sel.master, "/master");
        if (id && s.tracks.find(*id)->type != model::StripType::Master)
            return Error("track.strip_type", "mix output must be a master", "/master",
                         "choose a master id from track.list");
        return id;
    }

    Status addMix() {
        auto masters = mixMasters();
        if (!masters) return std::move(masters).error();
        SUPPLE_TRY(setRange());
        // The main master alone is no track of its own: {track} stays empty.
        if (*masters == std::vector<Id>{model::kMaster}) return add({}, {}, 0, 0);
        // Several masters: each file is told apart by its master's name.
        if (masters->size() > 1 && pattern.find("{track") == std::string::npos)
            pattern += "-{track}";
        int n = 0;
        for (const Id id : *masters) SUPPLE_TRY(add(id, {}, ++n, 0));
        return {};
    }

    Status addStems() {
        SUPPLE_TRY(setRange());
        std::vector<Id> ids;
        std::vector<Id> controlOnly;  // of the default selection: channels with no audio
        if (e.stems->tracks) {
            for (const auto& text : *e.stems->tracks) {
                auto id =
                    existing<model::Track>(s, text, in.sel.tracks ? "/tracks" : "/stems/tracks");
                if (!id) return std::move(id).error();
                ids.push_back(*id);
            }
        } else {
            for (const auto& entry : s.tracks)
                if (entry.value->parent == model::kMaster)
                    (controlOnlyChannel(app, s, entry.id) ? controlOnly : ids).push_back(entry.id);
        }
        if (ids.empty() && controlOnly.empty())
            return Error(
                "render.empty", "no stem tracks", "/tracks",
                "add a channel or select existing track ids with tracks before rendering stems");
        int n = 0;
        for (const Id id : ids) SUPPLE_TRY(add(id, {}, ++n, 0));
        // After the tasks, so a skipped track does not move the file counter.
        for (const Id id : controlOnly)
            out.skipped.push_back(json::Value::object(
                {{"track", id.str()},
                 {"reason", "no_audio"},
                 {"detail",
                  "its racks have no Out module, so only control signals leave them, and nothing "
                  "else feeds it; name it in tracks to render it anyway"}}));
        if (*e.normalize->scope == rs::Scope::Master &&
            e.normalize->mode != rs::NormalizeMode::None && !out.tasks.empty()) {
            RenderTask shared = out.tasks.front();
            shared.settings.track.reset();
            shared.settings.throughMaster.reset();
            shared.settings.tap = model::Tap::PostFader;
            shared.settings.master = model::kMaster;
            shared.channels = *e.channels == 1 ? 1 : 2;
            shared.outputs.clear();
            out.masterGain = std::move(shared);
        }
        return {};
    }

    // The render matrix's cells for one row, "project" or a region.
    const std::vector<std::string>* matrixRow(const std::string& name) const {
        if (!e.matrix) return nullptr;
        const auto row = e.matrix->find(name);
        return row == e.matrix->end() ? nullptr : &row->second;
    }
    Status addRow(const std::vector<std::string>& row, std::optional<Id> region, int number) {
        for (const auto& cell : row) {
            auto track = existing<model::Track>(s, cell, "/matrix");
            if (!track) return std::move(track).error();
            SUPPLE_TRY(add(*track, region, 0, number));
        }
        return {};
    }

    Status addRegions() {
        SUPPLE_TRY(setRange());  // the matrix's project row
        std::vector<Id> regions;
        if (in.sel.regions) {
            for (const auto& text : *in.sel.regions) {
                auto id = existing<model::Region>(s, text, "/regions");
                if (!id) return std::move(id).error();
                regions.push_back(*id);
            }
        } else {
            for (const auto& entry : s.regions) regions.push_back(entry.id);
        }
        const auto* projectRow = matrixRow("project");
        if (regions.empty() && !projectRow)
            return Error("render.empty", "no regions", "/regions",
                         "add a region with region.add or select existing ids from region.list");
        if (projectRow && !in.sel.regions) SUPPLE_TRY(addRow(*projectRow, {}, 0));
        int n = 0;
        for (const Id id : regions) {
            ++n;
            if (const auto* row = matrixRow(id.str()))
                SUPPLE_TRY(addRow(*row, id, n));
            else
                SUPPLE_TRY(add({}, id, 0, n));
        }
        return {};
    }

    // The range of the mix and the stems.
    Status setRange() {
        if (in.performance) {
            range = {in.performance->startBeat, in.performance->endBeat};
            return {};
        }
        switch (*e.bounds) {
            case rs::Bounds::Project:
                range = {0, model::lastItemBeat(s)};
                break;
            case rs::Bounds::Loop: {
                const auto& loop = app.transport().loop();
                if (!(loop.end > loop.start))
                    return Error(
                        "render.empty", "no loop is set", "/bounds",
                        "set a loop (transport.loop) or render the project or a custom range");
                range = {s.timeMap->beatAt(loop.start), s.timeMap->beatAt(loop.end)};
                break;
            }
            case rs::Bounds::Custom:
                range = {e.startBeat.value_or(0), e.endBeat.value_or(model::lastItemBeat(s))};
                break;
        }
        return {};
    }

    // One file, of a track or master or of everything, over a region or the range.
    Status add(std::optional<Id> track, std::optional<Id> region, int trackNumber,
               int regionNumber) {
        const model::Region* over = region ? s.regions.find(*region) : nullptr;
        const auto [first, last] = over ? std::pair(beatOf(s, over->start, over->timebase),
                                                    beatOf(s, over->end, over->timebase))
                                        : range;
        if (!(last > first))
            return Error("render.empty", "nothing to render", "/end_beat",
                         "add items or set an end beat");
        RenderTask task;
        task.session = s;
        task.pin = app.versions().pin(s.version);
        task.track = track;
        task.region = region;
        SUPPLE_TRY(setSource(task, first, last));
        const RenderNames names = namesOf(task, first, trackNumber, regionNumber);
        auto name = expandRenderName(pattern, names);
        if (!name) return std::move(name).error();
        if (e.metadata) SUPPLE_TRY(setTags(task, names));
        SUPPLE_TRY(checkSizes(task));
        auto placed = place(task, *name);
        if (!placed) return std::move(placed).error();
        if (*placed) out.tasks.push_back(std::move(task));
        return {};
    }

    // AIFF counts its bytes in 32 bits. Said before the hours it takes to find out.
    Status checkSizes(const RenderTask& task) const {
        for (std::size_t i = 0; i < encodings.size(); ++i) {
            const RenderEncoding& output = encodings[i];
            if (output.format == rs::Format::Aiff &&
                fileSeconds(task) * output.sampleRate * task.channels * (output.bitDepth / 8) >
                    static_cast<double>(UINT32_MAX))
                return Error("audio.encode", "the render is longer than the 4 GiB an AIFF can hold",
                             "/outputs/" + std::to_string(i),
                             "choose WAV or FLAC, or render a shorter range");
        }
        return {};
    }

    // The disks hold the files, and the longest sound while it is worked on, at the
    // least. How small a compressed file gets is not known before.
    Status checkRoom() const {
        double files = 0, longest = 0;
        for (const RenderTask& task : out.tasks) {
            const double seconds = fileSeconds(task);
            longest = std::max(longest, seconds * s.project->sampleRate * 2);
            for (const RenderFile& file : task.outputs)
                if (file.encoding.format == rs::Format::Wav ||
                    file.encoding.format == rs::Format::Aiff)
                    files += seconds * file.encoding.sampleRate * task.channels *
                             (file.encoding.bitDepth / 8);
        }
        const auto fits = [](const fs::path& folder, double bytes) -> Status {
            const auto lacks = shortOfRoom(folder, bytes);
            if (!lacks) return {};
            return Error("render.space", "the render " + *lacks, "/outputs",
                         "free some disk space, render a shorter range or choose a compressed "
                         "format");
        };
        SUPPLE_TRY(fits(root, files));
        if (longest <= static_cast<double>(audio::AudioStore::kHeld)) return {};
        return fits(MediaCache::scratchFolder(), longest * sizeof(float));
    }

    // What renders: the strip, its tap, and the seconds of it.
    Status setSource(RenderTask& task, double first, double last) const {
        OfflineSettings& o = task.settings;
        o.startSeconds = s.timeMap->secondsAt(first);
        o.endSeconds = s.timeMap->secondsAt(last);
        if (task.region && *e.handlesS > 0) {
            o.startSeconds = std::max(0.0, o.startSeconds - *e.handlesS);
            o.endSeconds += *e.handlesS;
        }
        o.projectDir = app.projectDir();
        o.modules = app.modules();
        o.tailSeconds = *e.tailS;
        if (e.pluginQuality == rs::PluginQuality::Export) o.renderMode = host::RenderMode::Offline;
        // A file that joins the project plays under the master playrate there.
        o.applyMasterPlayrate = !*e.addToProject;
        if (in.performance) applyPerformance(*in.performance, o);
        SUPPLE_TRY(checkRenderRange(s, o, *e.sampleRate, kFileFrames));
        const model::Track* strip = task.track ? s.tracks.find(*task.track) : nullptr;
        const bool ownMaster = strip && strip->type == model::StripType::Master;
        if (ownMaster) {
            o.master = *task.track;
        } else if (strip) {
            (*e.stems->mode == rs::StemMode::ThroughMaster ? o.throughMaster : o.track) =
                task.track;
            o.tap = *e.stems->tap == rs::StemTap::PreFx      ? model::Tap::PreFx
                    : *e.stems->tap == rs::StemTap::PreFader ? model::Tap::PreFader
                                                             : model::Tap::PostFader;
        } else if (in.sel.master) {
            auto id = master();
            if (!id) return std::move(id).error();
            o.master = *id;
        }
        task.channels = *e.channels != rs::kChannelsPerTrack          ? *e.channels
                        : strip && !ownMaster && strip->channels == 1 ? 1
                                                                      : 2;
        return {};
    }

    RenderNames namesOf(const RenderTask& task, double first, int trackNumber,
                        int regionNumber) const {
        const model::Track* strip = task.track ? s.tracks.find(*task.track) : nullptr;
        RenderNames names;
        names.project = s.project->name.empty() ? "project" : s.project->name;
        names.version = s.version;
        names.branch = out.branch;
        names.regionNumber = regionNumber;
        names.startBeats = first;
        names.startSeconds = task.settings.startSeconds;
        names.sampleRate = encodings.front().sampleRate;
        names.bitDepth = encodings.front().bitDepth;
        names.format = std::string(rs::formatName(encodings.front().format));
        names.counter = static_cast<int>(out.tasks.size() + out.skipped.size() + 1);
        if (task.region) names.region = s.regions.find(*task.region)->name;
        if (strip) {
            names.track = strip->name;
            names.trackNumber = trackNumber ? trackNumber : numberOf(*task.track);
            names.folderPath = folderPath(*strip);
        }
        double nearest = -1;
        for (const auto& marker : s.markers) {
            const double at = beatOf(s, marker.value->pos, marker.value->timebase);
            if (at > first || at < nearest) continue;
            nearest = at;
            names.marker = marker.value->name;
        }
        for (const auto& item : s.items) {
            if ((task.track && item.value->track != *task.track) ||
                model::itemSpan(s, *item.value).startBeat > first ||
                model::itemEndBeat(s, *item.value) <= first)
                continue;
            names.item = item.id.str();
            if (const auto active = item.value->activeTake)
                if (const auto* take = s.takes.find(*active))
                    names.take = take->name.empty() ? active->str() : take->name;
            break;
        }
        return names;
    }
    // Its place among the tracks, the main master aside.
    int numberOf(Id track) const {
        int n = 0;
        for (const auto& entry : s.tracks) {
            if (entry.id != model::kMaster) ++n;
            if (entry.id == track) break;
        }
        return n;
    }
    std::string folderPath(const model::Track& strip) const {
        std::string path;
        for (auto parent = strip.parent; parent && *parent != model::kMaster;) {
            const model::Track* folder = s.tracks.find(*parent);
            if (!folder) break;
            path = paths::portableName(folder->name) + (path.empty() ? "" : "/" + path);
            parent = folder->parent;
        }
        return path;
    }

    Status setTags(RenderTask& task, const RenderNames& names) const {
        const rs::Metadata& m = *e.metadata;
        for (const auto& [field, from, to] :
             {std::tuple{"title", &m.title, &task.tags.title},
              std::tuple{"artist", &m.artist, &task.tags.artist},
              std::tuple{"album", &m.album, &task.tags.album},
              std::tuple{"genre", &m.genre, &task.tags.genre},
              std::tuple{"comment", &m.comment, &task.tags.comment}}) {
            if (!*from) continue;
            auto text = expandRenderText(**from, names);
            if (!text) {
                auto error = std::move(text).error();
                error.path = std::string("/metadata/") + field;
                return error;
            }
            *to = std::move(*text);
        }
        task.tags.date = m.date.value_or("");
        task.tags.isrc = m.isrc.value_or("");
        if (m.trackNumber) task.tags.trackNumber = std::to_string(*m.trackNumber);
        return {};
    }

    // Each output's file: the base name, a suffix and the extension.
    std::vector<RenderFile> filesNamed(const std::string& base) const {
        std::vector<RenderFile> files;
        std::set<std::string> extensions;
        for (std::size_t i = 0; i < encodings.size(); ++i) {
            const std::string extension = encodings[i].extension();
            const bool taken = !extensions.insert(extension).second;
            const auto& given = (*e.outputs)[i].suffix;
            const std::string suffix = i == 0  ? ""
                                       : given ? *given
                                       : taken ? defaultSuffix(encodings[i])
                                               : "";
            files.push_back(
                {app.rendersDir() / fs::path(base + suffix + extension).lexically_normal(),
                 encodings[i]});
        }
        return files;
    }
    static bool anyExists(const std::vector<RenderFile>& files) {
        std::error_code ec;
        return std::any_of(files.begin(), files.end(), [&](const RenderFile& f) {
            return fs::exists(fs::symlink_status(f.path, ec));
        });
    }

    // Gives the task its files, as if_exists decides; false when it is skipped.
    Result<bool> place(RenderTask& task, const std::string& name) {
        task.label = name;
        task.outputs = filesNamed(name);
        task.exists = anyExists(task.outputs);
        const std::string first = task.outputs.front().path.string();
        if (task.exists && *e.ifExists == rs::IfExists::Error)
            return Error("render.exists", first + " exists", "/if_exists",
                         "choose another file name, or if_exists overwrite, number or skip");
        if (task.exists && *e.ifExists == rs::IfExists::Skip) {
            json::Value skip = json::Value::object();
            if (task.track) skip["track"] = task.track->str();
            if (task.region) skip["region"] = task.region->str();
            skip["path"] = first;
            skip["reason"] = "exists";
            out.skipped.push_back(std::move(skip));
            return false;
        }
        if (task.exists && *e.ifExists == rs::IfExists::Number) SUPPLE_TRY(number(task, name));
        for (const RenderFile& file : task.outputs) SUPPLE_TRY(claim(file.path));
        return true;
    }
    Status number(RenderTask& task, const std::string& name) const {
        for (int n = 2; n < 10000; ++n) {
            task.label = name + "-" + std::to_string(n);
            task.outputs = filesNamed(task.label);
            if (!anyExists(task.outputs) &&
                std::none_of(task.outputs.begin(), task.outputs.end(), [&](const RenderFile& f) {
                    return destinations.contains(f.path.lexically_normal());
                }))
                return {};
        }
        return Error("render.exists", "no free numbered name for " + name, "/if_exists",
                     "choose another file name");
    }
    // Keeps a destination for one file, inside the renders folder: an entry
    // already there (a symlink out of it) is followed for that check. Writing
    // replaces such an entry, so two files differ by their real folder and name.
    Status claim(const fs::path& path) {
        std::error_code ec;
        const auto resolved = fs::weakly_canonical(path, ec);
        if (ec) return pathError("cannot resolve the render path");
        const auto relative = resolved.lexically_relative(root);
        if (relative.empty() || *relative.begin() == ".." || relative.is_absolute())
            return pathError("render name escapes the renders directory");
        const auto folder = fs::weakly_canonical(path.parent_path(), ec);
        if (ec) return pathError("cannot resolve the render parent");
        if (!destinations.insert(folder / path.filename()).second)
            return Error("render.path", "two renders have the same destination", "/pattern",
                         "include track, region or counter in a pattern that gives each file "
                         "a unique destination, or give later outputs a suffix");
        destinations.insert(path.lexically_normal());
        return {};
    }

    EngineApp& app;
    const RenderInput& in;
    const model::Session& s;
    const rs::Settings& e;
    RenderPlan out;
    std::vector<RenderEncoding> encodings;
    std::string pattern;
    fs::path root;
    std::pair<double, double> range{0, 0};
    std::set<fs::path> destinations;
};

// The performance a call plays (render.md). "captured" renders by default
// the version its capture began on, which `version` then gives.
Result<std::optional<PerformanceRequest>> performanceRequest(EngineApp& app, const RenderArgs& a,
                                                             std::optional<std::int64_t>& version) {
    if (!a.sel.performance) {
        if (a.sel.asHeard)
            return renderArgsError("as_heard needs a performance", "/as_heard",
                                   "give performance (\"captured\", an object or from launcher), "
                                   "or leave as_heard out");
        return std::optional<PerformanceRequest>{};
    }
    auto request = decodePerformance(*a.sel.performance);
    if (!request) return std::move(request).error();
    if (request->kind == PerformanceRequest::Kind::Captured && !version && !a.sel.branch)
        if (const auto own = capturedVersion(app)) version = static_cast<std::int64_t>(*own);
    return std::optional(std::move(*request));
}

// A performance sets the range and has no regions.
Status checkPerformanceArgs(const RenderArgs& a, const RenderInput& in) {
    if (in.operation == rs::Source::Regions)
        return renderArgsError("a performance renders the mix or stems, not regions",
                               "/performance",
                               "render.mix or render.stems with performance (render.dry-run: "
                               "operation mix or stems), or regions without it");
    if (a.settings.bounds)
        return renderArgsError("a performance sets the range, so bounds does not apply",
                               "/performance", "leave bounds out: the range is the performance's");
    if (a.settings.startBeat || a.settings.endBeat)
        return renderArgsError(
            "a performance sets the range, so start_beat and end_beat do not apply",
            a.settings.startBeat ? "/start_beat" : "/end_beat",
            "leave them out: the range is the performance's (the launcher's range goes in "
            "performance: {from: \"launcher\", start_beat, end_beat})");
    if (*in.settings.seamlessLoop)
        return renderArgsError("seamless_loop cannot fold a performance", "/seamless_loop",
                               "set seamless_loop false for this call");
    return {};
}

// A command's own operation, or for render.dry-run the selectors' or else the
// settings' source.
rs::Source operationOf(std::string_view command, const RenderSelectors& sel,
                       const rs::Settings& effective) {
    if (command == "render.mix") return rs::Source::Mix;
    if (command == "render.stems") return rs::Source::Stems;
    if (command == "render.regions") return rs::Source::Regions;
    if (sel.operation) return *sel.operation;
    if (sel.regions) return rs::Source::Regions;
    if (sel.tracks) return rs::Source::Stems;
    // A saved regions source does not make a dry run refuse a performance.
    if (sel.performance && effective.source == rs::Source::Regions) return rs::Source::Mix;
    return effective.source.value_or(rs::Source::Mix);
}
}  // namespace

Result<RenderInput> renderInput(EngineApp& app, std::string_view command, const RenderArgs& a) {
    std::optional<std::int64_t> version = a.sel.version;
    auto request = performanceRequest(app, a, version);
    if (!request) return std::move(request).error();
    auto session = sessionToRender(app, a.sel.branch, version);
    if (!session) return std::move(session).error();
    auto resolved = resolveRenderArgs(app, *session, a);
    if (!resolved) return std::move(resolved).error();
    RenderInput in;
    in.session = std::move(*session);
    in.branch = a.sel.branchName.value_or(a.sel.branch.value_or(app.versions().branch()));
    in.operation = operationOf(command, a.sel, resolved->effective);
    in.settings = std::move(resolved->effective);
    in.sel = a.sel;
    SUPPLE_TRY(checkRenderSettings(in.settings, in.operation, resolved->from));
    if (!*request) return in;
    SUPPLE_TRY(checkPerformanceArgs(a, in));
    auto played = resolvePerformance(app, **request, in.session, in.session.project->sampleRate);
    if (!played) return std::move(played).error();
    if (in.settings.pluginQuality == rs::PluginQuality::Export) {
        played->notHeardBecause.push_back("plugin_quality");
        played->asHeard = false;
    }
    if (a.sel.asHeard && !played->asHeard) return notAsHeard(*played);
    in.performance = std::move(*played);
    return in;
}

Result<RenderPlan> planRender(EngineApp& app, const RenderInput& input, bool dry) {
    return RenderPlanner(app, input).run(dry);
}

json::Value plannedFiles(const RenderPlan& p) {
    json::Value list = json::Value::array();
    for (const auto& task : p.tasks) {
        json::Value outputs = json::Value::array();
        for (const auto& o : task.outputs) outputs.push_back(outputJson(o));
        list.push_back(json::Value::object(
            {{"path", task.outputs.front().path.string()},
             {"seconds",
              fileSeconds(task) + (*p.settings.seamlessLoop ? 0.0 : task.settings.tailSeconds)},
             {"exists", task.exists},
             {"outputs", std::move(outputs)}}));
    }
    for (const auto& skipped : p.skipped.asArray()) {
        json::Value entry = json::Value::object();
        if (const json::Value* path = skipped.find("path")) {
            entry["path"] = *path;
            entry["exists"] = true;
        } else {  // a channel that can produce no audio: no file to name
            entry["track"] = *skipped.find("track");
            entry["reason"] = *skipped.find("reason");
        }
        entry["skip"] = true;
        list.push_back(std::move(entry));
    }
    return list;
}

json::Value outputJson(const RenderFile& file) {
    auto out = json::Value::object({{"path", file.path.string()},
                                    {"format", std::string(rs::formatName(file.encoding.format))}});
    if (file.encoding.bitDepth) out["bit_depth"] = file.encoding.bitDepth;
    out["sample_rate"] = file.encoding.sampleRate;
    return out;
}

}  // namespace supple::engine

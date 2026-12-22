// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The render of a rack capture (rack.md §7.3, rack-capture.md): a copy of the project with a
// listener on the ports asked for, rendered offline and read back as notes or as a port's
// samples; and what rack.probe shares with it.
#include "rack_capture.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <set>

#include "command_helpers.h"
#include "music_midi.h"
#include "rack_links.h"
#include "rack_runtime.h"
#include "song_clock.h"
#include "supple/audio/audio_file.h"
#include "supple/base/sha256.h"
#include "supple/music/music.h"
#include "supple/time/timeline.h"

namespace supple::engine::rack_capture {

namespace sd = script::detail;

namespace {

// The most frames one signal capture writes: what buffer.input reads at once
// (music::kMaterialFrames), which also bounds the render's memory.
constexpr std::int64_t kSignalFrames = music::kMaterialFrames;

}  // namespace

const char* signalName(sd::PortModel::Signal signal) {
    static const char* const kinds[] = {"audio", "pitch", "gate", "cv", "unipolar", "phase"};
    return kinds[static_cast<int>(signal)];
}

Result<std::pair<model::CableEnd, const sd::PortModel*>> outputEnd(EngineApp& e,
                                                                   const model::Session& s, Id rack,
                                                                   const std::string& text,
                                                                   const std::string& path,
                                                                   const char* code) {
    const auto end = model::CableEnd::parse(text);
    const model::RackModule* m = end ? s.modules.find(end->object) : nullptr;
    if (!m || m->rack != rack)
        return Error(code, text + " is not a module of " + rack.str(), path,
                     "rack.get lists its modules");
    const auto* type = e.modules()->find(m->type);
    const int output = type ? type->type->output(end->key) : -1;
    if (output < 0) {
        std::string keys;
        if (type)
            for (int o : type->type->outputs())
                keys += (keys.empty() ? "" : ", ") +
                        type->type->ports()[static_cast<std::size_t>(o)].key;
        return Error(code, text + " is not an output", path,
                     keys.empty() ? "module.describe lists outputs"
                                  : end->object.str() + " has outputs " + keys);
    }
    return std::pair{*end, &type->type->output(output)};
}

Status addNotes(model::EditTxn& t, const model::Session& s, Id rack, const std::string& notes,
                double fromBeat) {
    auto midi = compileNotation(s, notes, fromBeat);
    if (!midi) {
        Error err = std::move(midi).error();
        err.path = "/notes";
        return err;
    }
    std::set<Id> tracks;
    for (const auto& m : s.modules)
        if (m.value->rack == rack && m.value->type == model::kNotesModule)
            tracks.insert(m.value->source.value_or(s.racks.find(rack)->track));
    for (Id track : tracks) {
        const Id source = t.create(midi->first);
        model::Take take;
        take.source = source;
        const Id tk = t.create(take);
        model::Item item;
        item.track = track;
        item.position = fromBeat;
        item.length = std::max(midi->second, 1e-3);
        item.takes = {tk};
        item.activeTake = tk;
        t.create(item);
    }
    return {};
}

Result<Render> prepare(EngineApp& e, const model::Session& s, const Spec& spec, bool snapshot,
                       OfflineSettings& settings) {
    const Id rack = spec.rack;
    if (!s.racks.contains(rack))
        return Error("rack.unknown", "no rack " + rack.str(), "/rack", "rack.list");
    const double start = s.timeMap->secondsAt(spec.fromBeat);
    const double seconds = s.timeMap->secondsAt(spec.fromBeat + spec.beats) - start;
    if (seconds > 600)
        return Error("rack.capture",
                     "the capture lasts " + std::to_string(static_cast<int>(seconds)) + " seconds",
                     "/beats", "capture at most 600 seconds at a time");
    // A copy with the listener cabled in.
    model::EditTxn copyTxn(s, s.version + 1);
    auto pitch = outputEnd(e, s, rack, spec.pitch, "/pitch", "rack.port");
    if (!pitch) return std::move(pitch).error();
    auto gate = outputEnd(e, s, rack, spec.gate, "/gate", "rack.port");
    if (!gate) return std::move(gate).error();
    model::RackModule listener;
    listener.rack = rack;
    listener.type = std::string(detail::kCaptureModule);
    listener.version = "1.0.0";
    listener.params = json::Value::object();
    listener.params["use_velocity"] = spec.velocity ? 1.0 : 0.0;
    const Id id = copyTxn.create(listener);
    copyTxn.create(model::Cable{pitch->first, {id, "pitch"}, std::nullopt, ""});
    copyTxn.create(model::Cable{gate->first, {id, "gate"}, std::nullopt, ""});
    if (spec.velocity) {
        auto velocity = outputEnd(e, s, rack, *spec.velocity, "/velocity", "rack.port");
        if (!velocity) return std::move(velocity).error();
        copyTxn.create(model::Cable{velocity->first, {id, "velocity"}, std::nullopt, ""});
    }
    if (spec.notes) SUPPLE_TRY(addNotes(copyTxn, s, rack, *spec.notes, spec.fromBeat));
    if (spec.silence && s.items.contains(*spec.silence))
        copyTxn.modify<model::Item>(*spec.silence, [](model::Item& item) { item.mute = true; });
    auto copy = copyTxn.commit();
    if (!copy) return std::move(copy).error();
    InstancePool::Resolver resolver;
    if (!snapshot)
        resolver = [&e](const model::PluginRef& ref) { return e.findPlugin(ref.id); };
    else {
        std::vector<host::PluginInfo> catalogue;
        if (!copy->fx.empty()) {
            auto plugins = e.plugins();
            if (!plugins) return plugins.error();
            catalogue.assign(plugins->begin(), plugins->end());
        }
        resolver = [catalogue = std::move(catalogue)](const model::PluginRef& ref) {
            return EngineApp::findPlugin(catalogue, ref.id);
        };
    }
    auto catalog = std::make_shared<rack::Catalog>(*e.modules());
    catalog->add(detail::captureModuleType());
    settings.startSeconds = start;
    settings.endSeconds = start + seconds;
    settings.projectDir = e.projectDir();
    settings.modules = std::move(catalog);
    return Render([copy = std::move(*copy), resolver = std::move(resolver),
                   identity = e.options().identity, overrides = e.loadOverrides(), id, spec,
                   start](const OfflineSettings& renderSettings) -> Result<Notes> {
        const double fromBeat = spec.fromBeat, beats = spec.beats;
        InstancePool pool(resolver, identity);
        pool.setOverrides(overrides);
        // The listener's frames are running frames: under a master playrate they are not
        // song time, so the render says what song position each block plays.
        OfflineSettings withClock = renderSettings;
        std::vector<std::pair<std::int64_t, double>> clock;
        withClock.songClock = &clock;
        auto rendered = renderOffline(copy, pool, withClock);
        if (!rendered) return std::move(rendered).error();
        const rack::Instance* in = pool.racks().find(id);
        const auto* capture = in ? dynamic_cast<const detail::CaptureModule*>(in->host()) : nullptr;
        if (!capture) return Error("rack.capture", "the listener did not run", "/rack", "");
        // Events to notes, in beats from the capture's start.
        const double rate = copy.project->sampleRate;
        midi::Sequence seq;
        const double ppq = seq.ppq;
        auto beatOf = [&](std::int64_t frame) {
            return copy.timeMap->beatAt(
                       songSecondsAt(clock, static_cast<double>(frame), start, rate)) -
                   fromBeat;
        };
        auto snap = [&](double beat) {
            return spec.quantize ? std::round(beat / *spec.quantize) * *spec.quantize : beat;
        };
        struct Open {
            bool on = false;
            double beat = 0;
            int pitch = 60, velocity = 96;
        };
        std::array<Open, detail::kCaptureVoices> open{};
        std::set<int> voices;
        auto close = [&](Open& o, double endBeat) {
            o.on = false;
            const double from = std::max(0.0, snap(o.beat));
            double until = std::min(beats, snap(endBeat));
            if (spec.quantize) until = std::max(until, from + *spec.quantize);
            if (from >= beats || until <= from) return;
            until = std::min(until, beats);
            midi::Note n;
            n.start = std::llround(from * ppq);
            n.length = std::max<std::int64_t>(1, std::llround(until * ppq) - n.start);
            n.pitch = static_cast<std::uint8_t>(o.pitch);
            n.velocity = static_cast<std::uint8_t>(o.velocity);
            seq.notes.push_back(n);
        };
        for (const auto& ev : capture->events) {
            Open& o = open[static_cast<std::size_t>(ev.voice)];
            const double beat = beatOf(ev.frame);
            if (o.on) close(o, beat);
            if (!ev.on) continue;
            o.on = true;
            o.beat = beat;
            o.pitch = rack::host::noteKey(ev.pitch);
            o.velocity = rack::host::noteVelocity(ev.velocity, ev.hasVelocity);
            voices.insert(ev.voice);
        }
        for (Open& o : open)
            if (o.on) close(o, beats);
        seq.length = std::llround(beats * ppq);
        seq.canonicalize();
        Notes result;
        result.sequence = std::move(seq);
        result.voices = static_cast<std::int64_t>(voices.size());
        if (capture->full)
            result.warnings.push_back("more than " + std::to_string(detail::kCaptureEvents) +
                                      " gate changes: the later ones are left out");
        for (const auto& warning : rendered->warnings) result.warnings.push_back(warning);
        return result;
    });
}

void SignalFile::drop() {
    std::error_code ec;
    if (!published.empty()) std::filesystem::remove(published, ec);
    if (!pending.empty()) {
        std::filesystem::remove(pending, ec);
        std::filesystem::remove(pending.parent_path(), ec);  // only when empty
    }
}

Status publishSignal(Signal& signal, const std::filesystem::path& mediaDir) {
    std::error_code ec;
    const auto output = mediaDir / signal.file->pending.filename();
    if (std::filesystem::exists(output, ec))
        return Error("rack.capture_media", "the capture's file name is already in use", "/track",
                     "capture again to reserve a new name");
    std::filesystem::rename(signal.file->pending, output, ec);
    if (ec)
        return Error("rack.capture_media", ec.message(), "/track",
                     "check the media folder's permissions and free space");
    signal.file->published = output;
    return {};
}

void keepSignal(EngineApp& e, const std::shared_ptr<SignalFile>& file) {
    file->kept = true;
    // Joined an outer batch or script: the file goes if that does not commit.
    if (e.history().open()) e.history().onRollback([file] { file->drop(); });
}

Status checkSignalMedia(EngineApp& e, const model::Session& s, const model::MediaSource& media,
                        const std::string& path) {
    const double rate = s.project->sampleRate;
    if (media.sampleRate != rate || media.channels != 1 || media.frames < 1)
        return Error("rack.capture_stale", "the capture's rate no longer matches", path,
                     "submit rack.capture again at the project's rate");
    // The file must be the one the capture wrote (undo/redo and branch replay read it).
    std::filesystem::path file = media.path;
    if (file.is_relative()) file = e.mediaDir() / file;
    auto hash = sha256File(file);
    auto info = hash ? audio::inspect(file) : Result<audio::FileInfo>(hash.error());
    if (!hash || !info || *hash != media.hash || info->truncated || info->frames != media.frames ||
        info->sampleRate != media.sampleRate || info->channels != media.channels)
        return Error("rack.capture_media", "the capture's file is missing or changed", path,
                     "restore " + file.string() + " or capture again");
    return {};
}

// A copy of the project in which a new Out module carries the port into a new channel, whose
// pre-fader output is rendered at unity playrate with the plan's delay compensation, so frame k
// of the file is the port at project frame samplesAt(start) + k. The new channel and Out are
// the copy's alone; the project is not changed until a commit attaches the file.
Result<SignalRender> prepareSignal(EngineApp& e, const model::Session& s, const SignalSpec& spec,
                                   bool snapshot, OfflineSettings& settings) {
    const Id rack = spec.rack;
    if (!s.racks.contains(rack))
        return Error("rack.unknown", "no rack " + rack.str(), "/rack", "rack.list");
    auto port = outputEnd(e, s, rack, spec.port, "/port", "rack.port");
    if (!port) return std::move(port).error();
    const double rate = s.project->sampleRate;
    const double start = s.timeMap->secondsAt(spec.fromBeat);
    const double end = s.timeMap->secondsAt(spec.fromBeat + spec.beats);
    if (end - start > 600)
        return Error(
            "rack.capture",
            "the capture lasts " + std::to_string(static_cast<int>(end - start)) + " seconds",
            "/beats", "capture at most 600 seconds at a time");
    const std::int64_t first = time::samplesAt(start, rate);
    const std::int64_t frames = time::samplesAt(end, rate) - first;
    if (frames < 1)
        return Error("rack.capture", "the capture holds no frames", "/beats",
                     "capture a longer span");
    if (frames > kSignalFrames)
        return Error("rack.capture_size",
                     "the capture would hold " + std::to_string(frames) + " frames at " +
                         std::to_string(std::llround(rate)) + " Hz; the limit is " +
                         std::to_string(kSignalFrames),
                     "/beats",
                     "capture fewer beats (what buffer.input reads at once), in several parts");

    model::EditTxn copyTxn(s, s.version + 1);
    model::RackModule out;
    out.rack = rack;
    out.type = std::string(model::kOutModule);
    out.version = "1.0.0";
    out.params = json::Value::object();
    const Id outId = copyTxn.create(out);
    copyTxn.create(model::Cable{port->first, {outId, "l"}, std::nullopt, ""});
    model::Track listen;
    listen.name = "capture";
    listen.parent = model::kMaster;
    const Id listenId = copyTxn.create(listen);
    copyTxn.modify<model::Track>(model::kMaster,
                                 [&](model::Track& m) { m.children.push_back(listenId); });
    model::Route route;
    route.from.module = outId;
    route.to.track = listenId;
    const Id routeId = copyTxn.create(route);
    copyTxn.modify<model::Track>(listenId, [&](model::Track& x) { x.record.input = routeId; });
    // Linear summing: the channel's strip adds no console curve to the port's values.
    auto project = copyTxn.project();
    project.consoleEncode = project.consoleDecode = model::ConsoleAlgorithm::None;
    copyTxn.setProject(std::move(project));
    if (spec.notes) SUPPLE_TRY(addNotes(copyTxn, s, rack, *spec.notes, spec.fromBeat));
    // A refresh's own item never plays into the render (ADR-0156).
    if (spec.silence && s.items.contains(*spec.silence))
        copyTxn.modify<model::Item>(*spec.silence, [](model::Item& item) { item.mute = true; });
    auto copy = copyTxn.commit();
    if (!copy) return std::move(copy).error();

    InstancePool::Resolver resolver;
    if (!snapshot)
        resolver = [&e](const model::PluginRef& ref) { return e.findPlugin(ref.id); };
    else {
        std::vector<host::PluginInfo> catalogue;
        if (!copy->fx.empty()) {
            auto plugins = e.plugins();
            if (!plugins) return plugins.error();
            catalogue.assign(plugins->begin(), plugins->end());
        }
        resolver = [catalogue = std::move(catalogue)](const model::PluginRef& ref) {
            return EngineApp::findPlugin(catalogue, ref.id);
        };
    }
    settings.applyMasterPlayrate = false;  // song time: frame k is project frame first + k
    settings.track = listenId;
    settings.tap = model::Tap::PreFader;
    settings.startSeconds = start;
    settings.endSeconds = end;
    settings.projectDir = e.projectDir();
    settings.modules = e.modules();

    static std::atomic<std::uint64_t> serial{0};
    const std::string stem =
        "rack-capture-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" +
        std::to_string(serial.fetch_add(1));
    const std::filesystem::path mediaDir = e.mediaDir();
    const bool relative = !e.projectDir().empty();  // a first save moves scratch media
    return SignalRender([copy = std::move(*copy), resolver = std::move(resolver),
                         identity = e.options().identity, overrides = e.loadOverrides(), frames,
                         rate, mediaDir, relative, stem, signal = signalName(port->second->signal)](
                            const OfflineSettings& renderSettings) -> Result<Signal> {
        InstancePool pool(resolver, identity);
        pool.setOverrides(overrides);
        auto rendered = renderOffline(copy, pool, renderSettings);
        if (!rendered) return std::move(rendered).error();
        // One channel: the Out's right input is normalled to its left.
        audio::AudioData data;
        data.sampleRate = rate;
        data.channels.assign(1, std::vector<float>(static_cast<std::size_t>(frames), 0.f));
        if (!rendered->audio.channels.empty()) {
            const auto& left = rendered->audio.channels.front();
            std::copy_n(left.begin(), std::min(left.size(), data.channels[0].size()),
                        data.channels[0].begin());
        }
        double peak = 0;
        for (float x : data.channels[0]) peak = std::max(peak, static_cast<double>(std::fabs(x)));
        Signal result;
        result.signal = signal;
        result.peak = std::round(peak / 1e-4) * 1e-4;
        for (const auto& warning : rendered->warnings) result.warnings.push_back(warning);
        result.file = std::make_shared<SignalFile>();
        const std::string name = stem + ".wav";
        result.file->pending = mediaDir / ".rack-capture-pending" / name;
        std::error_code ec;
        std::filesystem::create_directories(result.file->pending.parent_path(), ec);
        if (ec)
            return Error("rack.capture_media", ec.message(), "/track",
                         "choose a writable project media folder");
        audio::WavOptions wav;
        wav.format = audio::SampleFormat::Float32;
        SUPPLE_TRY(audio::writeWav(result.file->pending, data, wav));
        auto hash = sha256File(result.file->pending);
        if (!hash) return hash.error();
        result.media = {
            relative ? name : (mediaDir / name).string(), *hash, "wav", rate, 1, frames};
        return result;
    });
}

Spec specOf(const model::RackCapture& link) {
    Spec spec;
    spec.rack = link.rack;
    const auto port = [&](const char* role) -> std::optional<std::string> {
        const auto found = link.ports.find(role);
        if (found == link.ports.end()) return std::nullopt;
        return found->second;
    };
    spec.pitch = port("pitch").value_or("");
    spec.gate = port("gate").value_or("");
    spec.velocity = port("velocity");
    spec.notes = link.notes;
    spec.fromBeat = link.fromBeat;
    spec.beats = link.beats;
    spec.quantize = link.quantize;
    return spec;
}

SignalSpec signalSpecOf(const model::RackCapture& link) {
    SignalSpec spec;
    spec.rack = link.rack;
    if (const auto found = link.ports.find("audio"); found != link.ports.end())
        spec.port = found->second;
    spec.notes = link.notes;
    spec.fromBeat = link.fromBeat;
    spec.beats = link.beats;
    return spec;
}

model::RackCapture signalLink(const rack::Catalog& catalog, const model::Session& s,
                              const SignalSpec& spec, const std::string& mediaHash,
                              std::optional<Id> except) {
    model::RackCapture out;
    out.kind = "audio";
    out.rack = spec.rack;
    out.ports["audio"] = spec.port;
    out.fromBeat = spec.fromBeat;
    out.beats = spec.beats;
    out.notes = spec.notes;
    out.outputHash = mediaHash;
    out.fingerprint = fingerprint(catalog, s, out, except);
    return out;
}

model::RackCapture link(const rack::Catalog& catalog, const model::Session& s, const Spec& spec,
                        const midi::Sequence& sequence, std::optional<Id> except) {
    model::RackCapture out;
    out.kind = "midi";
    out.rack = spec.rack;
    out.ports["pitch"] = spec.pitch;
    out.ports["gate"] = spec.gate;
    if (spec.velocity) out.ports["velocity"] = *spec.velocity;
    out.fromBeat = spec.fromBeat;
    out.beats = spec.beats;
    out.quantize = spec.quantize;
    out.notes = spec.notes;
    out.outputHash = music_code::midiHash(sequence);
    out.fingerprint = fingerprint(catalog, s, out, except);
    return out;
}

}  // namespace supple::engine::rack_capture

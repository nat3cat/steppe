// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The render of a rack capture (music-racks.md#capture): a copy of the project with a
// listener on the ports asked for, rendered offline and read back as notes or as a port's
// samples; and what rack.probe shares with it.
#include "rack/rack_capture.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <set>
#include <string_view>

#include "commands/command_helpers.h"
#include "playrate/song_clock.h"
#include "rack/rack_links.h"
#include "rack/rack_listeners.h"
#include "rack/rack_pool.h"
#include "supple/music/music.h"
#include "supple/time/timeline.h"

namespace supple::engine::rack_capture {

namespace sd = script::detail;

namespace {

// The most frames one signal capture writes: what buffer.input reads at once
// (music::kMaterialFrames), which also bounds the render's memory.
constexpr std::int64_t kSignalFrames = music::kMaterialFrames;

// What a finished render of the copy is read back from.
struct Heard {
    const model::Session& copy;
    InstancePool& pool;
    const OfflineResult& render;
    // The song position each block played: under a master playrate a listener's frames are
    // device time, not song time.
    const std::vector<std::pair<std::int64_t, double>>& clock;
};
using Reader = std::function<Result<Rendered>(const Heard&)>;

// The port `role` of `what`, as an output of its rack.
Result<std::pair<model::CableEnd, const sd::PortModel*>> portOf(EngineApp& e,
                                                                const model::Session& s,
                                                                const model::RackCapture& what,
                                                                const std::string& role) {
    const auto port = what.ports.find(role);
    return outputEnd(e, s, what.rack, port == what.ports.end() ? std::string() : port->second,
                     role == "audio" ? "/port" : "/" + role, "rack.port");
}

// The listener's events as notes, in beats from the capture's start.
Rendered notesOf(const detail::CaptureModule& capture, const model::RackCapture& what,
                 const Heard& heard) {
    const double rate = heard.copy.project->sampleRate, beats = what.beats;
    const double start = heard.copy.timeMap->secondsAt(what.fromBeat);
    midi::Sequence seq;
    const double ppq = seq.ppq;
    auto beatOf = [&](std::int64_t frame) {
        return heard.copy.timeMap->beatAt(
                   songSecondsAt(heard.clock, static_cast<double>(frame), start, rate)) -
               what.fromBeat;
    };
    auto snap = [&](double beat) {
        return what.quantize ? std::round(beat / *what.quantize) * *what.quantize : beat;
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
        if (what.quantize) until = std::max(until, from + *what.quantize);
        if (from >= beats || until <= from) return;
        until = std::min(until, beats);
        midi::Note n;
        n.start = std::llround(from * ppq);
        n.length = std::max<std::int64_t>(1, std::llround(until * ppq) - n.start);
        n.pitch = static_cast<std::uint8_t>(o.pitch);
        n.velocity = static_cast<std::uint8_t>(o.velocity);
        seq.notes.push_back(n);
    };
    for (const auto& ev : capture.events) {
        Open& o = open[static_cast<std::size_t>(ev.voice)];
        const double beat = beatOf(ev.frame - capture.latencyOffset);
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
    Rendered out;
    out.sequence = std::move(seq);
    out.voices = static_cast<std::int64_t>(voices.size());
    if (capture.full)
        out.warnings.push_back("more than " + std::to_string(detail::kCaptureEvents) +
                               " gate changes: the later ones are left out");
    return out;
}

// Cables a note listener to the pitch, gate and velocity ports of the copy.
Result<Reader> listenForNotes(EngineApp& e, const model::Session& s, const model::RackCapture& what,
                              model::EditTxn& copy, OfflineSettings& settings) {
    const bool velocity = what.ports.contains("velocity");
    model::RackModule listener;
    listener.rack = what.rack;
    listener.type = std::string(detail::kCaptureModule);
    listener.version = "1.0.0";
    listener.params = json::Value::object();
    listener.params["use_velocity"] = velocity ? 1.0 : 0.0;
    const Id id = copy.create(listener);
    for (const char* role : {"pitch", "gate", "velocity"}) {
        if (!velocity && std::string_view(role) == "velocity") continue;
        auto end = portOf(e, s, what, role);
        if (!end) return std::move(end).error();
        copy.create(model::Cable{end->first, {id, role}, std::nullopt, ""});
    }
    auto catalog = std::make_shared<rack::Catalog>(*e.modules());
    catalog->add(detail::captureModuleType());
    settings.modules = std::move(catalog);
    return Reader([id, what](const Heard& heard) -> Result<Rendered> {
        const rack::Instance* in = heard.pool.racks().find(id);
        const auto* capture = in ? dynamic_cast<const detail::CaptureModule*>(in->host()) : nullptr;
        if (!capture) return Error("rack.capture", "the listener did not run", "/rack", "");
        return notesOf(*capture, what, heard);
    });
}

// Carries the port into a new channel of the copy, whose pre-fader output is rendered at unity
// playrate with the plan's delay compensation, so frame k of the file is the port at project
// frame samplesAt(start) + k.
Result<Reader> listenForSamples(EngineApp& e, const model::Session& s,
                                const model::RackCapture& what, model::EditTxn& copy,
                                OfflineSettings& settings) {
    auto port = portOf(e, s, what, "audio");
    if (!port) return std::move(port).error();
    const double rate = s.project->sampleRate;
    const std::int64_t frames =
        time::samplesAt(settings.endSeconds, rate) - time::samplesAt(settings.startSeconds, rate);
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
    model::RackModule out;
    out.rack = what.rack;
    out.type = std::string(model::kOutModule);
    out.version = "1.0.0";
    out.params = json::Value::object();
    const Id outId = copy.create(out);
    copy.create(model::Cable{port->first, {outId, "l"}, std::nullopt, ""});
    model::Track listen;
    listen.name = "capture";
    listen.parent = model::kMaster;
    const Id listenId = copy.create(listen);
    copy.modify<model::Track>(model::kMaster,
                              [&](model::Track& m) { m.children.push_back(listenId); });
    model::Route route;
    route.from.module = outId;
    route.to.track = listenId;
    const Id routeId = copy.create(route);
    copy.modify<model::Track>(listenId, [&](model::Track& x) { x.record.input = routeId; });
    // Linear summing: the channel's strip adds no console curve to the port's values.
    auto project = copy.project();
    project.consoleEncode = project.consoleDecode = model::ConsoleAlgorithm::None;
    copy.setProject(std::move(project));
    settings.applyMasterPlayrate = false;  // song time: frame k is project frame first + k
    settings.track = listenId;
    settings.tap = model::Tap::PreFader;
    settings.modules = e.modules();

    return Reader(
        [frames, rate, media = NewMedia(e), name = model::rackLabel(s, what.rack) + " capture",
         signal =
             signalName(port->second->signal)](const Heard& heard) mutable -> Result<Rendered> {
            // One channel: the Out's right input is normalled to its left.
            audio::AudioData data;
            data.sampleRate = rate;
            data.channels.assign(1, std::vector<float>(static_cast<std::size_t>(frames), 0.f));
            auto& samples = data.channels.front();
            if (!heard.render.audio.channels.empty()) {
                const auto& left = heard.render.audio.channels.front();
                std::copy_n(left.begin(), std::min(left.size(), samples.size()), samples.begin());
            }
            double peak = 0;
            for (float x : samples) peak = std::max(peak, static_cast<double>(std::fabs(x)));
            SUPPLE_TRY(media.add(data, name));
            Rendered result;
            result.samples = std::move(media);
            result.signal = signal;
            result.peak = std::round(peak / 1e-4) * 1e-4;
            return result;
        });
}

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

Result<Render> prepare(EngineApp& e, const model::Session& s, const model::RackCapture& what,
                       std::optional<Id> silence, bool snapshot, OfflineSettings& settings) {
    if (!s.racks.contains(what.rack))
        return Error("rack.unknown", "no rack " + what.rack.str(), "/rack", "rack.list");
    settings.startSeconds = s.timeMap->secondsAt(what.fromBeat);
    settings.endSeconds = s.timeMap->secondsAt(what.fromBeat + what.beats);
    settings.projectDir = e.projectDir();
    const double seconds = settings.endSeconds - settings.startSeconds;
    if (seconds > 600)
        return Error("rack.capture",
                     "the capture lasts " + std::to_string(static_cast<int>(seconds)) + " seconds",
                     "/beats", "capture at most 600 seconds at a time");
    // The listener is the copy's alone; the project does not change until a commit attaches
    // what the render wrote.
    model::EditTxn copyTxn(s, s.version + 1);
    auto reader = what.kind == "audio" ? listenForSamples(e, s, what, copyTxn, settings)
                                       : listenForNotes(e, s, what, copyTxn, settings);
    if (!reader) return std::move(reader).error();
    if (what.notes) SUPPLE_TRY(addNotes(copyTxn, s, what.rack, *what.notes, what.fromBeat));
    if (silence && s.items.contains(*silence))
        copyTxn.modify<model::Item>(*silence, [](model::Item& item) { item.mute = true; });
    auto copy = copyTxn.commit();
    if (!copy) return std::move(copy).error();
    InstancePool::Resolver resolver;
    if (!snapshot)
        resolver = [&e](const model::PluginRef& ref) { return e.plugins().find(ref.id); };
    else {
        std::vector<host::PluginInfo> catalogue;
        if (!copy->fx.empty()) {
            auto plugins = e.plugins().catalogue();
            if (!plugins) return plugins.error();
            catalogue.assign(plugins->begin(), plugins->end());
        }
        resolver = [catalogue = std::move(catalogue)](const model::PluginRef& ref) {
            return host::requirePlugin(catalogue, ref.id, "plugin.unknown");
        };
    }
    return Render([copy = std::move(*copy), resolver = std::move(resolver),
                   identity = e.options().identity, overrides = e.plugins().overrides(),
                   read = std::move(*reader)](OfflineSettings renderSettings) -> Result<Rendered> {
        InstancePool pool(resolver, identity);
        pool.setOverrides(overrides);
        std::vector<std::pair<std::int64_t, double>> clock;
        renderSettings.songClock = &clock;
        auto rendered = renderOffline(copy, pool, renderSettings);
        if (!rendered) return std::move(rendered).error();
        auto out = read({copy, pool, *rendered, clock});
        if (out)
            out->warnings.insert(out->warnings.end(), rendered->warnings.begin(),
                                 rendered->warnings.end());
        return out;
    });
}

model::RackCapture linked(const rack::Catalog& catalog, const model::Session& s,
                          model::RackCapture what, std::string outputHash,
                          std::optional<Id> except) {
    what.outputHash = std::move(outputHash);
    what.fingerprint = fingerprint(catalog, s, what, except);
    return what;
}

}  // namespace supple::engine::rack_capture

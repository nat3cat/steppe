// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// MIDI to and between plug-ins.
#include <doctest/doctest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <supple/host/bridge.h>
#include <supple/test/result.h>

#include "../../../../tests/file_platform.h"
#include "../../../clap-host/tests/lifecycle_gate.h"
#include "../../../clap-host/tests/shared_page.h"
#include "plugins/bridge_patience.h"
#include "realtime/realtime_support.h"

using namespace supple;
using namespace supple::engine;

using model::Id;
using model::kMaster;

namespace {

using supple::engine::test::patient;

}  // namespace

TEST_CASE("MIDI sends: timeline chains null offline in both executors and all isolations" *
          doctest::description("rt")) {
    const auto reference = synthSession(-18.0, "com.suppleaudio.test.gain", 1);
    const auto source = reference.tracks.find(kMaster)->children.front();
    model::EditTxn t(reference, 2);
    model::Track relay;
    relay.parent = kMaster;
    relay.parentSend.enabled = false;
    const auto middle = t.create(relay);
    model::Track destination = *reference.tracks.find(source);
    destination.name = "Destination";
    destination.children.clear();
    const auto target = t.create(destination);
    t.modify<model::Track>(kMaster, [&](auto& master) {
        master.children.insert(master.children.end(), {middle, target});
    });
    t.modify<model::Track>(source, [](auto& track) {
        track.chain.clear();
        track.parentSend.enabled = false;
    });
    model::Route send;
    send.from.track = source;
    send.to.track = middle;
    send.midi = model::MidiRouting{};
    t.create(send);
    send.from.track = middle;
    send.to.track = target;
    t.create(send);
    const auto session = requireValue(t.commit());
    host::setBridgeExecutable(BRIDGE_PATH);
    auto referencePool = makePool();
    const auto offlineReference = requireValue(
        renderOffline(reference, referencePool, {.startSeconds = 0, .endSeconds = 2.0}));
    for (auto isolation : {model::Isolation::InProcess, model::Isolation::SharedBridge,
                           model::Isolation::Dedicated}) {
        model::EditTxn isolate(session, 3);
        for (const auto& fx : session.fx)
            isolate.modify<model::FxInstance>(fx.id, [&](auto& f) { f.isolation = isolation; });
        const auto isolated = requireValue(isolate.commit());
        auto pool = makePool();
        const auto offline =
            requireValue(renderOffline(isolated, pool, {.startSeconds = 0, .endSeconds = 2.0}));
        CHECK(offline.audio.channels == offlineReference.audio.channels);
        for (const auto& options : {patient(kInCallback), patient({.workers = 2})}) {
            CAPTURE(isolation);
            CAPTURE(options.anticipative);
            auto [rtPool, media, backend, engine] = ManualRig(
                options, {.sampleRate = 48000, .blockSize = 96}, {.captureFrames = 100096});
            REQUIRE(engine.load(isolated));
            engine.play();
            runCycles(engine, backend, options, 100096 / 96, 96);
            CHECK(engine.bridgeLateCycles() == 0);
            engine.stop();
            CHECK(engine.processErrors() == 0);
            for (int channel = 0; channel < 2; ++channel)
                CHECK(maxDiff(backend.capture().channels[static_cast<std::size_t>(channel)],
                              engine.outputLatency(),
                              offline.audio.channels[static_cast<std::size_t>(channel)],
                              96000) == 0.0);
        }
    }
}

TEST_CASE("MIDI sends: Notes destinations and compensated taps null offline in both executors" *
          doctest::description("rt")) {
    // The source plays a sine through a latency plug-in: post-FX sends wait
    // for its chain (PDC), a pre-FX send does not. A third send plays a rack
    // whose Notes gates a VCA on the transport's running signal.
    const auto base = synthSession(-18.0, "com.suppleaudio.test.gain", 1);
    const auto source = base.tracks.find(kMaster)->children.front();
    model::EditTxn t(base, 2);
    auto addTrack = [&](const char* name, bool synth) {
        model::Track track;
        track.name = name;
        track.parent = kMaster;
        const auto id = t.create(track);
        t.modify<model::Track>(kMaster, [&](auto& master) { master.children.push_back(id); });
        if (synth) {
            model::FxInstance fx;
            fx.plugin.id = "com.suppleaudio.test.sine";
            const auto f = t.create(fx);
            t.modify<model::Track>(id, [&](auto& x) { x.chain.push_back(f); });
        }
        return id;
    };
    auto send = [&](model::Route route, model::Tap tap) {
        route.from.track = source;
        route.midi = model::MidiRouting{};
        route.tap = tap;
        t.create(route);
    };
    model::Route to;
    to.to.track = addTrack("Post-fader", true);
    send(to, model::Tap::PostFader);
    to.to.track = addTrack("Pre-FX", true);
    send(to, model::Tap::PreFx);
    const auto keys = addTrack("Rack", false);
    const auto rack = t.create(model::Rack{keys, "Gate"});
    auto module = [&](std::string_view type) {
        model::RackModule m;
        m.rack = rack;
        m.type = std::string(type);
        m.version = "1.0.0";
        return t.create(m);
    };
    const auto notes = module(model::kNotesModule);
    t.modify<model::RackModule>(notes, [](auto& m) { m.sourceOff = true; });
    const auto clock = module("com.suppleaudio.rack.transport");
    const auto vca = module("com.suppleaudio.rack.vca");
    const auto out = module(model::kOutModule);
    t.create(model::Cable{{clock, "playing"}, {vca, "in"}, std::nullopt, ""});
    t.create(model::Cable{{notes, "gate"}, {vca, "cv"}, std::nullopt, ""});
    t.create(model::Cable{{vca, "out"}, {out, "l"}, std::nullopt, ""});
    model::Route input;
    input.from.module = out;
    input.to.track = keys;
    const auto record = t.create(input);
    t.modify<model::Track>(keys, [&](auto& track) { track.record.input = record; });
    model::Route gate;
    gate.to.module = notes;
    send(gate, model::Tap::PostFader);
    const auto session = requireValue(t.commit());
    auto pool = makePool();
    const auto offline =
        requireValue(renderOffline(session, pool, {.startSeconds = 0, .endSeconds = 2.0}));
    // Each destination sounds on its own: the comparison below is not of silence.
    for (const auto& entry : session.tracks) {
        if (entry.id == kMaster || entry.id == source) continue;
        auto own = makePool();
        OfflineSettings settings{.startSeconds = 0, .endSeconds = 2.0};
        settings.track = entry.id;
        const auto alone = requireValue(renderOffline(session, own, settings));
        float peak = 0;
        for (float v : alone.audio.channels[0]) peak = std::max(peak, std::abs(v));
        CAPTURE(entry.value->name);
        CHECK(peak > 0.01f);
    }
    for (const auto& options : {kInCallback, EngineOptions{.workers = 2}}) {
        CAPTURE(options.anticipative);
        auto [rtPool, media, backend, engine] =
            ManualRig(options, {.sampleRate = 48000, .blockSize = 96}, {.captureFrames = 100096});
        REQUIRE(engine.load(session));
        engine.play();
        runCycles(engine, backend, options, 100096 / 96, 96);
        engine.stop();
        CHECK(engine.processErrors() == 0);
        for (int channel = 0; channel < 2; ++channel)
            CHECK(maxDiff(backend.capture().channels[static_cast<std::size_t>(channel)],
                          engine.outputLatency(),
                          offline.audio.channels[static_cast<std::size_t>(channel)], 96000) == 0.0);
    }
}

TEST_CASE("MIDI bus: plug-in note output nulls offline in both executors and all isolations" *
          doctest::description("rt")) {
    // The source's echo plays its sine a fifth up, then a latent plug-in;
    // a post-fader send carries the echo's notes to a channel's sine and to
    // a rack whose Notes plays a sine module (ADR-0068). Variants: replace,
    // merge, and the source's chain without a bus (chain_midi: instrument).
    for (int variant : {0, 1, 2}) {
        CAPTURE(variant);
        const auto mode =
            variant == 1 ? model::MidiOutputMode::Merge : model::MidiOutputMode::Replace;
        const auto base = synthSession(-18.0, "com.suppleaudio.test.gain", 1);
        const auto source = base.tracks.find(kMaster)->children.front();
        model::EditTxn t(base, 2);
        model::FxInstance echo;
        echo.plugin.id = "com.suppleaudio.test.note-echo";
        echo.midiOutput = mode;
        const auto echoId = t.create(echo);
        t.modify<model::Track>(source, [&](auto& tr) {
            tr.chain.insert(tr.chain.begin(), echoId);
            if (variant == 2) tr.chainMidi = model::ChainMidi::Instrument;
        });
        auto addTrack = [&] {
            model::Track track;
            track.parent = kMaster;
            const auto id = t.create(track);
            t.modify<model::Track>(kMaster, [&](auto& master) { master.children.push_back(id); });
            return id;
        };
        model::FxInstance sine;
        sine.plugin.id = "com.suppleaudio.test.sine";
        const auto channel = addTrack();
        const auto synth = t.create(sine);
        t.modify<model::Track>(channel, [&](auto& tr) { tr.chain = {synth}; });
        const auto racked = addTrack();
        const auto rack = t.create(model::Rack{racked, ""});
        auto module = [&](std::string_view type, std::optional<Id> fx = {}) {
            model::RackModule m;
            m.rack = rack;
            m.type = std::string(type);
            m.version = "1.0.0";
            m.fx = fx;
            return t.create(m);
        };
        const auto notes = module(model::kNotesModule);
        const auto voice = module(model::kPluginModule, t.create(sine));
        const auto out = module(model::kOutModule);
        for (const char* port : {"pitch", "gate", "velocity"})
            t.create(model::Cable{{notes, port}, {voice, port}, std::nullopt, ""});
        t.create(model::Cable{{voice, "out_l"}, {out, "l"}, std::nullopt, ""});
        model::Route input;
        input.from.module = out;
        input.to.track = racked;
        const auto inputId = t.create(input);
        t.modify<model::Track>(racked, [&](auto& tr) { tr.record.input = inputId; });
        model::Route send;
        send.from.track = source;
        send.midi = model::MidiRouting{};
        send.to.track = channel;
        t.create(send);
        send.to = {};
        send.to.module = notes;
        t.create(send);
        const auto session = requireValue(t.commit());
        host::setBridgeExecutable(BRIDGE_PATH);
        auto referencePool = makePool();
        const auto reference = requireValue(
            renderOffline(session, referencePool, {.startSeconds = 0, .endSeconds = 2.0}));
        double peak = 0;
        for (float x : reference.audio.channels[0]) peak = std::max(peak, double(std::fabs(x)));
        REQUIRE(peak > 0.01);
        for (auto isolation : {model::Isolation::InProcess, model::Isolation::SharedBridge,
                               model::Isolation::Dedicated}) {
            CAPTURE(isolation);
            model::EditTxn isolate(session, 3);
            for (const auto& fx : session.fx)
                isolate.modify<model::FxInstance>(fx.id, [&](auto& f) { f.isolation = isolation; });
            const auto isolated = requireValue(isolate.commit());
            auto pool = makePool();
            const auto offline =
                requireValue(renderOffline(isolated, pool, {.startSeconds = 0, .endSeconds = 2.0}));
            CHECK(pool.failedErrors().empty());  // a killed bridge fails as killed, not as audio
            CHECK(offline.audio.channels == reference.audio.channels);
            // Bridged plug-ins run in the callback too (ADR-0081).
            for (const auto& options : {patient(kInCallback), patient({.workers = 2})}) {
                CAPTURE(options.anticipative);
                auto [rtPool, media, backend, engine] = ManualRig(
                    options, {.sampleRate = 48000, .blockSize = 96}, {.captureFrames = 100096});
                REQUIRE(engine.load(isolated));
                engine.play();
                runCycles(engine, backend, options, 100096 / 96, 96);
                CHECK(engine.bridgeLateCycles() == 0);
                engine.stop();
                CHECK(engine.processErrors() == 0);
                CHECK(rtPool.failedErrors().empty());
                for (int c = 0; c < 2; ++c)
                    CHECK(maxDiff(backend.capture().channels[static_cast<std::size_t>(c)],
                                  engine.outputLatency(),
                                  offline.audio.channels[static_cast<std::size_t>(c)],
                                  96000) == 0.0);
            }
        }
    }
}

TEST_CASE("a bridged note plug-in's lost block ends the notes its output held" *
          doctest::description("rt")) {
    // ADR-0088. The echo plays key 60 as 67 (with CC 74) to a hardware MIDI
    // send. Key 119, at 60's end, makes the echo's block wait on a gate in
    // shared memory that the test opens only after the run: that block, which
    // held the echo's 67 off, is lost however loaded the machine is, and the
    // 1 s deadline keeps every healthy block on time. The host must end 67
    // and reset the controllers itself. (A shorter pair of times would
    // let a loaded machine skip the check.)
    host::setBridgeExecutable(BRIDGE_PATH);
    // The gate: a page the bridge maps too (a file on POSIX, a section on Windows).
    const std::string gateName = supple::test::SharedPage::nameFor("supple-echo-gate");
    supple::test::SharedPage page = supple::test::SharedPage::create(gateName);
    REQUIRE(page);
    auto* gate = static_cast<std::atomic<unsigned>*>(page.data());
    for (int i = 0; i < 3; ++i) new (gate + i) std::atomic<unsigned>(0);
    // Only a guard against a bridge that died: the gate orders the test.
    auto reached = [&](int word) {
        const auto giveUp = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        while (!gate[word].load(std::memory_order_acquire) &&
               std::chrono::steady_clock::now() < giveUp)
            std::this_thread::yield();
        return gate[word].load(std::memory_order_acquire) != 0;
    };
    // Opens the gate however the test ends (after the engine, declared later,
    // has stopped); the page is unmapped, and its file removed, after that.
    struct Release {
        std::atomic<unsigned>* words;
        ~Release() { words[1].store(1, std::memory_order_release); }
    } release{gate};
    REQUIRE(supple::test::environment("SUPPLE_TEST_ECHO_GATE", gateName.c_str()) == 0);
    model::EditTxn t(model::Session::create(model::Project::linear()), 1);
    model::Track tr;
    tr.parent = kMaster;
    const Id track = t.create(tr);
    t.modify<model::Track>(kMaster, [&](model::Track& m) { m.children.push_back(track); });
    model::FxInstance echo;
    echo.plugin.id = "com.suppleaudio.test.note-echo";
    echo.midiOutput = model::MidiOutputMode::Replace;
    echo.isolation = model::Isolation::SharedBridge;
    const Id echoId = t.create(echo);
    t.modify<model::Track>(track, [&](model::Track& x) { x.chain.push_back(echoId); });
    model::MidiSource src;
    src.sequence.ppq = 960;
    src.sequence.length = 4 * 960;
    src.sequence.notes.push_back({0, 960, 0, 60, 100, 0});
    src.sequence.notes.push_back({960, 240, 0, 119, 100, 0});
    model::Take take;
    take.source = t.create(src);
    model::Item item;
    item.track = track;
    item.length = 4.0;
    item.takes = {t.create(take)};
    item.activeTake = item.takes[0];
    t.create(item);
    model::Route send;
    send.from.track = track;
    send.to.midiDevice = "Synth";
    send.midi = model::MidiRouting{};
    t.create(send);
    const auto session = requireValue(t.commit());

    auto [pool, media, backend, engine] =
        ManualRig({.anticipative = false, .workers = 0, .liveBridgeDeadlineMs = 1000.0},
                  {.sampleRate = 48000, .blockSize = 128, .midiOutputs = true},
                  {.midiOutputPorts = {"Synth"}});
    auto port =
        json::Value::object({{"offset_ms", 0.0}, {"enabled", true}, {"reset_on_stop", true}});
    engine.setMidiPreferences({}, {{"Synth", port}});
    REQUIRE(engine.load(session));
    engine.play();
    supple::test::environment("SUPPLE_TEST_ECHO_GATE", nullptr);  // the bridge has it
    backend.run(180);                         // to 0.48 s: key 60 (the echo's 67) is held
    REQUIRE(engine.bridgeLateCycles() == 0);  // the healthy baseline
    backend.run(200);                         // through key 119's gated block, lost at its deadline
    CHECK(reached(0));
    CHECK(engine.bridgeLateCycles() >= 1);
    gate[1].store(1, std::memory_order_release);  // the echo answers
    CHECK(reached(2));
    backend.run(8);
    // Before stop, which ends held notes on the port anyway.
    std::vector<DummyBackend::CapturedMidi> heard(backend.midiCapture().begin(),
                                                  backend.midiCapture().end());
    engine.stop();
    auto is = [](const DummyBackend::CapturedMidi& m, std::uint8_t status, int d1) {
        return (m.event.bytes[0] & 0xf0) == status && m.event.bytes[1] == d1;
    };
    const auto on = std::find_if(heard.begin(), heard.end(), [&](const auto& m) {
        return is(m, 0x90, 67) && m.event.bytes[2] > 0;
    });
    REQUIRE(on != heard.end());
    CHECK(std::any_of(heard.begin(), heard.end(), [&](const auto& m) { return is(m, 0xb0, 74); }));
    const auto off = std::find_if(on, heard.end(), [&](const auto& m) {
        return is(m, 0x80, 67) || (is(m, 0x90, 67) && m.event.bytes[2] == 0);
    });
    REQUIRE(off != heard.end());  // the echo's own off was in the lost block
    CHECK(off->frame >= 23936);   // that block (60's end at 24000), not before
    CHECK(std::any_of(off, heard.end(), [&](const auto& m) { return is(m, 0xb0, 121); }));
    // Exactly one off: the echo's own, in its late answer, was discarded.
    CHECK(std::count_if(heard.begin(), heard.end(), [&](const auto& m) {
              return is(m, 0x80, 67) || (is(m, 0x90, 67) && m.event.bytes[2] == 0);
          }) == 1);
}

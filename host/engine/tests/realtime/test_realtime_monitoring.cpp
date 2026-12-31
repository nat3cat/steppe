// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Monitoring live inputs, in the callback and beside the anticipative renderer.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <supple/audio/audio_file.h>
#include <supple/engine/bench_probe.h>
#include <supple/engine/realtime.h>
#include <supple/host/bridge.h>
#include <supple/host/instance.h>
#include <supple/test/result.h>
#include <supple/test/wait.h>

#include "../../../../tests/file_platform.h"
#include "engine_fixture.h"
#include "engine_test_access.h"
#include "playback/plan.h"
#include "plugins/bridge_patience.h"
#include "realtime/realtime_support.h"

using namespace supple;
using namespace supple::engine;

using model::Id;
using model::kMaster;

namespace {

using supple::engine::test::patient;

}  // namespace

TEST_CASE("monitoring in the callback: the input is heard through the track, stopped or playing" *
          doctest::description("rt")) {
    auto [pool, media, backend, engine] = ManualRig(
        kInCallback, {.sampleRate = 48000, .blockSize = 256, .inputs = 2}, constantInput(48000));
    // The sine track, monitoring; its notes are silent at 1.75 s (between notes).
    REQUIRE(engine.load(monitoring(synthSession(-6.0206))));
    backend.run(4);  // stopped: input only, through the fader (-6 dB) and centre pan (-3 dB)
    const auto& cap = backend.capture();
    const double g = 0.5;
    CHECK(double(cap.channels[0][600]) == doctest::Approx(0.5 * g).epsilon(1e-4));
    CHECK(double(cap.channels[1][600]) == doctest::Approx(-0.25 * g).epsilon(1e-4));
    CHECK(engine.transport().sample == 0);  // stopped: time stands still
    engine.seek(1.75);
    engine.play();
    backend.run(4);
    CHECK(double(cap.channels[0][1024 + 600]) == doctest::Approx(0.5 * g).epsilon(1e-4));
    CHECK(engine.transport().sample == static_cast<std::int64_t>(1.75 * 48000) + 1024);
}

TEST_CASE("a delayed seek or pause drops the playing note but keeps its track's monitored input" *
          doctest::description("rt")) {
    for (bool pause : {false, true}) {
        CAPTURE(pause);
        auto [pool, media, backend, engine] =
            ManualRig({.workers = 0}, {.sampleRate = 48000, .blockSize = 64, .inputs = 2},
                      constantInput(48000));
        REQUIRE(engine.load(monitoring(synthSession())));
        REQUIRE(engine.awaitPlan());
        backend.run(8);
        const auto& heard = backend.capture().channels[0];
        const float input = heard[256];
        REQUIRE(input > 0);
        const auto inputOnly = [&](int first, int end) {
            return std::all_of(heard.begin() + first * 64, heard.begin() + end * 64,
                               [input](float v) { return v == input; });
        };
        engine.play();
        REQUIRE(engine.awaitTransport());
        backend.run(48);
        REQUIRE_FALSE(inputOnly(8, 56));
        auto before = EngineTestAccess::rendererEpoch(engine);
        if (pause)
            engine.pause();
        else
            engine.seek(1.75);  // between notes
        REQUIRE(engine.awaitTransport());
        auto placed = EngineTestAccess::rendererEpoch(engine);
        REQUIRE(before < placed);
        EngineTestAccess::placedEpoch(engine, before);
        backend.run(16);
        EngineTestAccess::placedEpoch(engine, placed);
        CHECK(inputOnly(56, 72));
        backend.run(12);
        CHECK(inputOnly(72, 84));
    }
}

TEST_CASE("monitoring needs the arm; auto hears the input stopped, the timeline playing" *
          doctest::description("rt")) {
    auto [pool, media, backend, engine] = ManualRig(
        kInCallback, {.sampleRate = 48000, .blockSize = 256, .inputs = 2}, constantInput(48000));
    const auto& cap = backend.capture();
    const double g = 0.5;
    // Monitor on, not armed: nothing is heard.
    REQUIRE(engine.load(monitoring(synthSession(-6.0206), model::Monitor::On, false)));
    backend.run(4);
    CHECK(double(cap.channels[0][600]) == 0.0);
    // Auto, armed: heard while stopped...
    REQUIRE(engine.load(monitoring(synthSession(-6.0206), model::Monitor::Auto, true)));
    backend.run(4);
    CHECK(double(cap.channels[0][1024 + 600]) == doctest::Approx(0.5 * g).epsilon(1e-4));
    // ...and not while playing without recording (1.75 s is between the notes).
    engine.seek(1.75);
    engine.play();
    backend.run(4);
    CHECK(double(cap.channels[0][2048 + 600]) == 0.0);
}

TEST_CASE("anticipative monitoring: live input and rendered playback, identical to the reference" *
          doctest::description("rt")) {
    model::Session s = withVocal(true);
    model::EditTxn mode(s, 10);
    auto project = mode.project();
    project.setConsole9(true);
    project.seed = 5723;
    mode.setProject(project);
    // The main master on outputs 3/4: the live executor writes them.
    mode.modify<model::Track>(kMaster, [](auto& m) { m.hwOutput = std::vector<int>{3, 4}; });
    s = mode.commit().value();
    constexpr std::int64_t kCycles = 400;  // 102400 frames at 256
    audio::AudioData reference;
    std::optional<Id> vocalTrack;
    for (const auto& e : s.tracks)
        if (e.value->name == "Vocal") vocalTrack = e.id;
    REQUIRE(vocalTrack.has_value());
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 3}}) {
        INFO("anticipative " << options.anticipative);
        BenchProbe probe(10000);
        probe.recording = true;
        auto measuredOptions = options;
        measuredOptions.benchProbe = &probe;
        auto [pool, media, backend, engine] = ManualRig(
            measuredOptions, {.sampleRate = 48000, .blockSize = 256, .inputs = 2, .outputs = 4},
            rampInput(kCycles * 256));
        REQUIRE(engine.load(s));
        engine.play();
        runCycles(engine, backend, options, kCycles, 256);
        CHECK(engine.anticipationMisses() == 0);
        CHECK(engine.processErrors() == 0);
        CHECK(engine.transport().sample == kCycles * 256);
        // The live strip's meter reports the monitored input it has heard —
        // pushed by the callback in both modes.
        const auto bank = engine.meterBank();
        REQUIRE(bank != nullptr);
        const Engine::MeterClock clock = engine.meterClock();
        double vocal = 0.0;
        for (const MeterReading& r : bank->read(clock.epoch, clock.heardStream))
            if (r.track == *vocalTrack)
                vocal = std::max(
                    {vocal, static_cast<double>(r.peak[0]), static_cast<double>(r.peak[1])});
        CHECK(vocal > 0.05);
        engine.stop();
        CHECK(engine.lastStopOnAudioThread());
        if (options.anticipative) {
            CHECK(probe.aheadObservations > 0);
            CHECK(probe.aheadLowWater >= 0);
            CHECK_FALSE(probe.renderJob.samples().empty());
        }
        const auto& cap = backend.capture();
        double live = 0;
        double unused = 0;
        for (std::size_t i = 60000; i < 70000; ++i) {
            live = std::max(live, std::fabs(double(cap.channels[3][i])));
            unused = std::max(unused, std::fabs(double(cap.channels[1][i])));
        }
        CHECK(live > 0.05);  // the ramp, through the vocal chain
        CHECK(unused == 0.0);
        if (!options.anticipative) {
            reference = cap;
        } else {
            for (std::size_t c = 0; c < 4; ++c) CHECK(cap.channels[c] == reference.channels[c]);
        }
    }
}

TEST_CASE("anticipative monitoring: heard while stopped; arming mid-play hands the plugin over" *
          doctest::description("rt")) {
    auto [pool, media, backend, engine] = ManualRig(
        {.workers = 2}, {.sampleRate = 48000, .blockSize = 256, .inputs = 2}, rampInput(96000));
    REQUIRE(engine.load(withVocal(true)));
    REQUIRE(engine.awaitPlan());
    backend.run(20);  // stopped: the vocal is heard, nothing else plays
    const auto& cap = backend.capture();
    double stopped = 0;
    for (std::size_t i = 2560; i < 5120; ++i)
        stopped = std::max(stopped, std::fabs(double(cap.channels[0][i])));
    CHECK(stopped > 0.05);
    CHECK(engine.transport().sample == 0);
    // Play, then turn monitoring off and on again while playing: the gain
    // plugin moves between the callback and the renderer.
    engine.play();
    runAhead(engine, backend, 40, 256);
    for (bool monitored : {false, true, false, true}) {
        REQUIRE(engine.load(withVocal(monitored)));
        runAhead(engine, backend, 60, 256);
        engine.service();
    }
    CHECK(engine.processErrors() == 0);
    CHECK(engine.transport().sample == (40 + 4 * 60) * 256);
    engine.stop();
    CHECK(engine.lastStopOnAudioThread());
}

TEST_CASE("an instrument handed to the live region is reset once where the region starts afresh" *
          doctest::description("rt")) {
    // The renderer leaves it as it plays. A stop before the callback takes the plan makes the
    // region begin elsewhere: what the instrument holds is forgotten as the plan comes in, and it
    // has nothing more to forget as the region is placed.
    for (const bool stopped : {false, true}) {
        CAPTURE(stopped);
        const model::Session session = synthSession();
        auto [pool, media, backend, engine] =
            ManualRig({.workers = 0}, {.sampleRate = 48000, .blockSize = 256, .inputs = 2},
                      {.captureFrames = 96000});
        REQUIRE(engine.load(session));
        REQUIRE(engine.awaitPlan());
        engine.play();
        runAhead(engine, backend, 12, 256);
        const host::Instance* const synth = pool.find(session.fx.begin()->id);
        REQUIRE(synth);
        REQUIRE(engine.load(monitoring(session, model::Monitor::On)));
        REQUIRE(engine.awaitPlan());
        REQUIRE(EngineTestAccess::latestPlan(engine).hand.launches);
        const auto before = synth->resets();
        if (stopped) {
            engine.pause();
            REQUIRE(engine.awaitTransport());
            backend.run(1);
            CHECK(synth->resets() == before + 1);
        } else {
            runAhead(engine, backend, 60, 256);
            CHECK(synth->resets() == before);
        }
        CHECK(engine.processErrors() == 0);
        engine.stop();
    }
}

TEST_CASE("an effect moved to a monitored track as the song jumps brings nothing of before" *
          doctest::description("rt")) {
    // The renderer leaves it to the live region as it plays. Under a playrate the jump's own plan
    // comes instead of the one it was left for.
    model::EditTxn t(withVocal(true), 9);
    auto project = t.project();
    project.playrate = {1.25, false};
    t.setProject(project);
    model::FxInstance fx;
    fx.plugin.id = "com.suppleaudio.test.gain";
    const Id moved = t.create(fx);
    Id synth, vocal;
    for (const auto& e : t.preview().tracks) {
        if (e.value->name == "Synth") synth = e.id;
        if (e.value->name == "Vocal") vocal = e.id;
    }
    t.modify<model::Track>(synth, [&](auto& x) { x.chain.push_back(moved); });
    const model::Session before = t.commit().value();
    model::EditTxn u(before, 10);
    u.modify<model::Track>(synth, [&](auto& x) { x.chain.pop_back(); });
    u.modify<model::Track>(vocal, [&](auto& x) { x.chain.push_back(moved); });
    const model::Session after = u.commit().value();

    auto [pool, media, backend, engine] =
        ManualRig({.workers = 0}, {.sampleRate = 48000, .blockSize = 256, .inputs = 2},
                  {.captureFrames = 96000});
    REQUIRE(engine.load(before));
    REQUIRE(engine.awaitPlan());
    engine.play();
    runAhead(engine, backend, 40, 256);
    const host::Instance* const effect = pool.find(moved);
    REQUIRE(effect);
    const auto resets = effect->resets();
    REQUIRE(engine.load(after));
    // Until the renderer has come to the plan's place, which the callback has yet to hear.
    for (int k = 0; k < 400 && !engine.awaitPlan(0); ++k) runAhead(engine, backend, 1, 256);
    REQUIRE(engine.awaitPlan(0));
    REQUIRE(EngineTestAccess::latestPlan(engine).hand.launches);
    REQUIRE(effect->owner() == nullptr);
    CHECK(effect->resets() == resets);
    engine.seek(0.5);
    REQUIRE(engine.awaitTransport());
    runAhead(engine, backend, 4, 256);
    CHECK(effect->owner() != nullptr);
    CHECK(effect->resets() > resets);
    CHECK(engine.processErrors() == 0);
    engine.stop();
}

TEST_CASE("the step of an output that is taken away ends where the song is cut hard" *
          doctest::description("rt")) {
    // Of what the renderer offered with the plan, too, where the callback doesn't take that up.
    for (const bool splits : {false, true})
        for (const EngineOptions& options : kBothExecutors) {
            CAPTURE(splits);
            CAPTURE(options.anticipative);
            model::EditTxn t(withVocal(splits), 9);
            t.modify<model::Track>(kMaster, [](auto& m) { m.hwOutput = std::vector<int>{3, 4}; });
            auto [pool, media, backend, engine] =
                ManualRig(withoutDeviceFades(options),
                          {.sampleRate = 48000, .blockSize = 32, .inputs = 2, .outputs = 4},
                          {.captureFrames = 96000});
            REQUIRE(engine.load(withVocal(false)));
            REQUIRE(engine.awaitPlan());
            engine.play();
            // Into a note, also where the renderer is ahead.
            runCycles(engine, backend, options, options.anticipative ? 700 : 300, 32);
            REQUIRE(engine.load(t.commit().value()));
            REQUIRE(engine.awaitPlan());
            if (!options.anticipative) backend.run(1);
            const auto& plan = EngineTestAccess::latestPlan(engine);
            if (splits || !options.anticipative) REQUIRE(plan.outputSteps[0].running());
            engine.pause();
            REQUIRE(engine.awaitTransport());
            const auto from = std::size_t(backend.cycles() * 32);
            backend.run(20);
            const auto& heard = backend.capture().channels;
            for (std::size_t c = 0; c < 4; ++c) {
                CAPTURE(c);
                CHECK(std::all_of(heard[c].begin() + std::ptrdiff_t(from),
                                  heard[c].begin() + std::ptrdiff_t(from + 640),
                                  [](float x) { return x == 0.f; }));
            }
            engine.stop();
        }
}

TEST_CASE("monitored input fades where one of its outputs is taken away, also as the song jumps" *
          doctest::description("rt")) {
    // The callback writes the outputs before and after: the step is its own, whatever the renderer
    // offered with the plan. Input is still monitored there, so that the plan doesn't wait for the
    // jump's own fade.
    model::EditTxn t(withVocal(true), 9);
    Id vocal;
    for (const auto& e : t.preview().tracks)
        if (e.value->name == "Vocal") vocal = e.id;
    model::Track master;
    master.name = "Cue";
    master.type = model::StripType::Master;
    master.hwOutput = std::vector<int>{1, 2};
    const Id cue = t.create(master);
    auto project = t.project();
    project.masters.push_back(cue);
    t.setProject(project);
    model::Route send;
    send.from.track = vocal;
    send.to.track = cue;
    t.create(send);
    const model::Session before = t.commit().value();
    model::EditTxn u(before, 10);
    u.modify<model::Track>(cue, [](auto& m) { m.hwOutput = std::vector<int>{3, 4}; });
    const model::Session after = u.commit().value();
    for (const bool jumps : {false, true})
        for (const EngineOptions& options : kBothExecutors) {
            CAPTURE(jumps);
            CAPTURE(options.anticipative);
            auto [pool, media, backend, engine] = ManualRig(
                options, {.sampleRate = 48000, .blockSize = 64, .inputs = 2, .outputs = 4},
                constantInput(96000));
            REQUIRE(engine.load(before));
            REQUIRE(engine.awaitPlan());
            engine.seek(1.75);  // between notes: only the input is heard
            engine.play();
            runCycles(engine, backend, options, 40, 64);
            const auto& heard = backend.capture().channels;
            const auto from = std::size_t(backend.cycles() * 64);
            const float both = heard[0][from - 1];
            REQUIRE(heard[2][from - 1] == 0.f);
            REQUIRE(engine.load(after));
            REQUIRE(engine.awaitPlan());
            if (jumps) {
                if (options.anticipative)
                    REQUIRE(EngineTestAccess::latestPlan(engine).hand.launches);
                engine.seek(1.75);
                REQUIRE(engine.awaitTransport());
            }
            // Until what was rendered with the plan before is heard, and the fade's end.
            for (int k = 0; k < 300 && heard[2][std::size_t(backend.cycles() * 64) - 1] == 0; ++k)
                runCycles(engine, backend, options, 1, 64);
            runCycles(engine, backend, options, 4, 64);
            const auto end = std::size_t(backend.cycles() * 64);
            const float moved = heard[2][end - 1];
            REQUIRE(moved > 0.05f);
            CHECK(heard[0][end - 1] == doctest::Approx(both - moved));
            float step = 0;
            for (std::size_t i = from; i < end; ++i)
                step = std::max(step, std::fabs(heard[0][i] - heard[0][i - 1]));
            CHECK(step < moved * 0.05f);
            engine.stop();
        }
}

TEST_CASE("anticipative monitoring with a loop: identical to the in-callback reference" *
          doctest::description("rt")) {
    model::Session s = withVocal(true);
    model::EditTxn mode(s, 10);
    auto project = mode.project();
    project.setConsole9(true);
    project.seed = 5723;
    mode.setProject(project);
    s = mode.commit().value();
    constexpr std::int64_t kCycles = 400;  // 102400 frames: several passes of 0.5 .. 1.2 s
    audio::AudioData reference;
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 3}}) {
        INFO("anticipative " << options.anticipative);
        auto [pool, media, backend, engine] =
            ManualRig(options, {.sampleRate = 48000, .blockSize = 256, .inputs = 2},
                      rampInput(kCycles * 256));
        REQUIRE(engine.load(s));
        engine.setLoop(0.5, 1.2, true);
        engine.play();
        runCycles(engine, backend, options, kCycles, 256);
        CHECK(engine.anticipationMisses() == 0);
        CHECK(engine.processErrors() == 0);
        const std::int64_t played = kCycles * 256;
        CHECK(engine.transport().sample == 24000 + (played - 24000) % 33600);
        engine.stop();
        const auto& cap = backend.capture();
        if (!options.anticipative) {
            reference = cap;
        } else {
            CHECK(cap.channels[0] == reference.channels[0]);
            CHECK(cap.channels[1] == reference.channels[1]);
        }
    }
}

// --- MIDI input
// ------------------------------------------------------------------------

TEST_CASE("MIDI monitoring: a keyboard plays the instrument live, sample-accurately" *
          doctest::description("rt")) {
    // Note on at device frame 1000, off at 20000; a note on channel 2 and one
    // from the other port are filtered out by the route.
    const std::vector<std::array<int, 4>> events = {
        {1000, 0x90, 60, 100}, {5000, 0x91, 67, 100}, {20000, 0x80, 60, 0}, {25000, 0x90, 72, 100}};
    for (const bool playing : {false, true})
        for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
            INFO("playing " << playing << ", anticipative " << options.anticipative);
            auto pool = makePool();
            MediaCache media;
            auto opts = keyboard(events, 30720);
            opts.midi = [inner = opts.midi](std::vector<MidiInputEvent>& out, std::uint32_t n,
                                            std::int64_t frame) {
                inner(out, n, frame);
                for (auto& m : out)
                    if (m.bytes[1] == 72) m.port = 1;  // the note at 25000 comes from "Pads"
            };
            DummyBackend backend(opts);
            Engine engine(pool, media, options);
            REQUIRE(
                engine.start(backend, {.sampleRate = 48000, .blockSize = 256, .midiInputs = true})
                    .ok());
            REQUIRE(engine.load(keyboardSession()));
            REQUIRE(engine.awaitPlan());  // everything is live: nothing renders ahead
            if (playing) engine.play();
            if (playing) REQUIRE(engine.awaitTransport());
            backend.run(120);
            engine.stop();
            const auto& L = backend.capture().channels[0];
            auto peakIn = [&](std::size_t from, std::size_t to) {
                double m = 0;
                for (std::size_t i = from; i < to; ++i) m = std::max(m, std::fabs(double(L[i])));
                return m;
            };
            CHECK(peakIn(0, 1000) == 0.0);
            CHECK(peakIn(1000, 1010) > 0.0);  // starts at its frame
            CHECK(peakIn(2000, 19000) > 0.1);
            CHECK(peakIn(20000, 30720) == 0.0);  // off at 20000; channel 2 and "Pads" never sound
        }
}

TEST_CASE("MIDI monitoring preserves every event in a device block" * doctest::description("rt")) {
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        // Both messages fit in one block: losing the off leaves a stuck voice.
        auto [pool, media, backend, engine] =
            ManualRig(options, {.blockSize = 256, .midiInputs = true},
                      keyboard({{10, 0x90, 60, 100}, {100, 0x80, 60, 0}}, 512));
        REQUIRE(engine.load(keyboardSession()));
        REQUIRE(engine.awaitPlan());
        backend.run(2);
        engine.stop();
        const auto& signal = backend.capture().channels[0];
        CHECK(signal[50] != 0.0f);
        for (std::size_t i = 100; i < signal.size(); ++i) REQUIRE(signal[i] == 0.0f);
    }
}

TEST_CASE("live buffers cover a device block larger than the render block" *
          doctest::description("rt")) {
    auto [pool, media, backend, engine] = ManualRig(
        {.renderBlock = 64, .workers = 0}, {.blockSize = 256, .inputs = 2}, constantInput(512));
    REQUIRE(engine.load(monitoring(synthSession())));
    // Check before driving it: the unfixed plan would overrun its buffers.
    REQUIRE(EngineTestAccess::latestPlan(engine).block >= 256);
    REQUIRE(engine.awaitPlan());
    backend.run(2);
    engine.stop();
    CHECK(engine.processErrors() == 0);
    for (float sample : backend.capture().channels[0])
        CHECK(sample == doctest::Approx(0.5).epsilon(1e-5));
}

TEST_CASE("turning MIDI monitoring off while a key is held releases the note" *
          doctest::description("rt")) {
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        INFO("anticipative " << options.anticipative);
        auto [pool, media, backend, engine] =
            ManualRig(options, {.sampleRate = 48000, .blockSize = 256, .midiInputs = true},
                      keyboard({{500, 0x90, 60, 100}}, 40960));  // held, never released
        model::Session s = keyboardSession();
        REQUIRE(engine.load(s));
        REQUIRE(engine.awaitPlan());
        backend.run(40);  // 10240 frames: the note sounds
        model::EditTxn t(s, 2);
        for (const auto& e : s.tracks)
            if (e.id != kMaster)
                t.modify<model::Track>(
                    e.id, [](model::Track& x) { x.record.monitor = model::Monitor::Off; });
        REQUIRE(engine.load(t.commit().value()));
        REQUIRE(engine.awaitPlan());
        backend.run(120);
        engine.stop();
        const auto& L = backend.capture().channels[0];
        double before = 0, after = 0;
        for (std::size_t i = 2000; i < 10000; ++i)
            before = std::max(before, std::fabs(double(L[i])));
        for (std::size_t i = 30000; i < 40960; ++i)
            after = std::max(after, std::fabs(double(L[i])));
        CHECK(before > 0.1);
        CHECK(after == 0.0);
    }
}

TEST_CASE("a monitored MIDI route change releases held notes" * doctest::description("rt")) {
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}})
        for (int change = 0; change < 3; ++change) {
            INFO("anticipative " << options.anticipative << ", change " << change);
            auto [pool, media, backend, engine] =
                ManualRig(options, {.sampleRate = 48000, .blockSize = 256, .midiInputs = true},
                          keyboard({{500, 0x90, 60, 100}, {18000, 0x80, 60, 0}}, 30720));
            const model::Session s = keyboardSession();
            REQUIRE(engine.load(s));
            REQUIRE(engine.awaitPlan());
            backend.run(40);  // the key is down at the edit
            model::EditTxn t(s, 2);
            for (const auto& e : s.routes)
                if (e.value->from.midiDevice)
                    t.modify<model::Route>(e.id, [&](model::Route& route) {
                        if (change == 1) route.from.midiDevice = "pads";
                        if (change == 2) route.midi->fromChannel = 2;
                    });
            REQUIRE(engine.load(t.commit().value()));
            REQUIRE(engine.awaitPlan());
            backend.run(80);
            engine.stop();
            const auto& audio = backend.capture().channels[0];
            auto peak = [&](std::size_t from, std::size_t to) {
                double p = 0;
                for (std::size_t i = from; i < to; ++i)
                    p = std::max(p, std::fabs(double(audio[i])));
                return p;
            };
            CHECK(peak(2000, 10000) > 0.1);
            if (change == 0) CHECK(peak(12000, 17000) > 0.1);  // unchanged route carries
            CHECK(peak(21000, 30000) == 0.0);  // the old device's off is filtered after edits
        }
}

namespace {
// Who sounds the keys that keyboardSession's track hears: its own instrument, one that it sends to,
// at once or by way of another track, or one behind a rack's Notes module, which it sends to or
// which follows it.
enum class Heard { Itself, Sent, SentOn, SentToRack, InRack };

// `besides`: another keyboard plays that track too, so that it is live whatever becomes of its own.
model::Session keysHeard(Heard by, bool besides) {
    const model::Session s = keyboardSession();
    model::EditTxn t(s, 2);
    const Id keys = s.tracks.find(kMaster)->children.front();
    const auto track = [&](std::vector<Id> chain = {}) {
        model::Track tr;
        tr.parent = kMaster;
        tr.chain = std::move(chain);
        const Id id = t.create(tr);
        t.modify<model::Track>(kMaster, [&](model::Track& m) { m.children.push_back(id); });
        return id;
    };
    const auto send = [&](Id from, model::RouteEnd to) {
        model::Route r;
        r.from.track = from;
        r.to = to;
        r.midi = model::MidiRouting{};
        t.create(r);
    };
    if (besides) {
        const Id other = track();
        model::Route device;
        device.from.midiDevice = "pads";
        device.to.track = other;
        device.midi = model::MidiRouting{};
        const Id input = t.create(device);
        t.modify<model::Track>(other, [&](model::Track& x) {
            x.record.armed = true;
            x.record.monitor = model::Monitor::On;
            x.record.input = input;
        });
        send(other, {.track = keys});
    }
    if (by == Heard::Itself) return requireValue(t.commit());
    const auto chain = s.tracks.find(keys)->chain;
    t.modify<model::Track>(keys, [](model::Track& x) { x.chain.clear(); });
    if (by == Heard::Sent || by == Heard::SentOn) {
        const Id synth = track(chain);
        const Id last = by == Heard::Sent ? keys : track();
        if (last != keys) send(keys, {.track = last});
        send(last, {.track = synth});
        return requireValue(t.commit());
    }
    const Id racked = track();
    const Id rack = t.create(model::Rack{racked, ""});
    const auto module = [&](std::string_view type, std::optional<Id> fx = {}) {
        model::RackModule m;
        m.rack = rack;
        m.type = std::string(type);
        m.version = "1.0.0";
        m.fx = fx;
        if (type == model::kNotesModule && by == Heard::InRack) m.source = keys;
        return t.create(m);
    };
    const Id notes = module(model::kNotesModule);
    const Id voice = module(model::kPluginModule, chain.front());
    const Id out = module(model::kOutModule);
    for (const char* port : {"pitch", "gate", "velocity"})
        t.create(model::Cable{{notes, port}, {voice, port}, std::nullopt, ""});
    t.create(model::Cable{{voice, "out_l"}, {out, "l"}, std::nullopt, ""});
    model::Route input;
    input.from.module = out;
    input.to.track = racked;
    const Id in = t.create(input);
    t.modify<model::Track>(racked, [&](model::Track& x) { x.record.input = in; });
    if (by == Heard::SentToRack) send(keys, {.module = notes});
    return requireValue(t.commit());
}
}  // namespace

TEST_CASE("a held key ends wherever it sounds when its track hears another input or none" *
          doctest::description("rt")) {
    const auto route = [](auto change) {
        return [=](model::EditTxn& t, Id, Id input) { t.modify<model::Route>(input, change); };
    };
    const auto strip = [](auto change) {
        return [=](model::EditTxn& t, Id keys, Id) { t.modify<model::Track>(keys, change); };
    };
    const std::vector<std::pair<std::string, std::function<void(model::EditTxn&, Id, Id)>>>
        changes = {
            {"channel", route([](model::Route& r) { r.midi->fromChannel = 2; })},
            {"device", route([](model::Route& r) { r.from.midiDevice = "pads"; })},
            {"input", strip([](model::Track& x) { x.record.input.reset(); })},
            {"monitoring", strip([](model::Track& x) { x.record.monitor = model::Monitor::Off; })},
            {"arm", strip([](model::Track& x) { x.record.armed = false; })}};
    const auto ends = [&](const EngineOptions& options, Heard by, bool besides,
                          const auto& change) {
        auto [pool, media, backend, engine] =
            ManualRig(options, {.sampleRate = 48000, .blockSize = 256, .midiInputs = true},
                      keyboard({{500, 0x90, 60, 100}, {16000, 0x80, 60, 0}}, 20480));
        const model::Session s = keysHeard(by, besides);
        REQUIRE(engine.load(s));
        REQUIRE(engine.awaitPlan());
        backend.run(40);  // the key is down at the edit
        model::EditTxn t(s, 3);
        const Id keys = s.tracks.find(kMaster)->children.front();
        change(t, keys, *s.tracks.find(keys)->record.input);
        REQUIRE(engine.load(requireValue(t.commit())));
        REQUIRE(engine.awaitPlan());
        backend.run(40);
        engine.stop();
        const auto& audio = backend.capture().channels[0];
        CHECK(peakOf(audio, 5000, 10000) > 0.1);
        CHECK(peakOf(audio, 13000, 20480) < 1e-5);
    };
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}})
        for (const Heard by :
             {Heard::Itself, Heard::Sent, Heard::SentOn, Heard::SentToRack, Heard::InRack})
            for (const bool besides : {false, true})
                for (const auto& [name, change] : changes) {
                    INFO("anticipative " << options.anticipative << ", heard by " << int(by)
                                         << ", another player " << besides << ", " << name);
                    ends(options, by, besides, change);
                }
}

TEST_CASE("a pedal held on a device comes up wherever it is heard when its track is disarmed" *
          doctest::description("rt")) {
    // The key is let go of before that, and the pedal after it, when nobody hears it any more. A
    // Notes module holds its gates by the pedal. The instrument of the others sounds its
    // controllers.
    const auto comesUp = [](const EngineOptions& options, Heard by) {
        const bool racked = by == Heard::SentToRack || by == Heard::InRack;
        auto [pool, media, backend, engine] =
            ManualRig(options, {.sampleRate = 48000, .blockSize = 256, .midiInputs = true},
                      keyboard({{400, 0xb0, 64, 127},
                                {500, 0x90, 60, 100},
                                {3000, 0x80, 60, 0},
                                {16000, 0xb0, 64, 0}},
                               20480));
        const model::Session s = keysHeard(by, false);
        model::EditTxn held(s, 3), edit(s, 3);
        if (!racked)
            for (const auto& fx : s.fx)
                for (model::EditTxn* t : {&held, &edit})
                    t->modify<model::FxInstance>(fx.id, [](model::FxInstance& x) {
                        x.plugin.id = "com.suppleaudio.test.midi-state";
                    });
        edit.modify<model::Track>(s.tracks.find(kMaster)->children.front(),
                                  [](model::Track& x) { x.record.armed = false; });
        REQUIRE(engine.load(requireValue(held.commit())));
        REQUIRE(engine.awaitPlan());
        backend.run(40);
        REQUIRE(engine.load(requireValue(edit.commit())));
        REQUIRE(engine.awaitPlan());
        backend.run(40);
        engine.stop();
        const auto& audio = backend.capture().channels[racked ? 0 : 1];
        CHECK(peakOf(audio, 5000, 10000) > (racked ? 0.1 : 0));
        CHECK(peakOf(audio, 13000, 15800) < (racked ? 1e-5 : 1e-9));
    };
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}})
        for (const Heard by :
             {Heard::Itself, Heard::Sent, Heard::SentOn, Heard::SentToRack, Heard::InRack}) {
            INFO("anticipative " << options.anticipative << ", heard by " << int(by));
            comesUp(options, by);
        }
}

TEST_CASE("a held key ends wherever it sounds when the song starts under automatic monitoring" *
          doctest::description("rt")) {
    const auto starts = [](const EngineOptions& options, Heard by, bool switched) {
        auto [pool, media, backend, engine] =
            ManualRig(options, {.sampleRate = 48000, .blockSize = 256, .midiInputs = true},
                      keyboard({{500, 0x90, 60, 100}, {24000, 0x80, 60, 0}}, 30720));
        const model::Session s = keysHeard(by, false);
        model::EditTxn t(s, 3);
        t.modify<model::Track>(s.tracks.find(kMaster)->children.front(),
                               [](model::Track& x) { x.record.monitor = model::Monitor::Auto; });
        const model::Session automatic = requireValue(t.commit());
        REQUIRE(engine.load(switched ? s : automatic));
        REQUIRE(engine.awaitPlan());
        backend.run(20);
        // While nothing plays the device is heard as before.
        if (switched) REQUIRE(engine.load(automatic));
        REQUIRE(engine.awaitPlan());
        backend.run(40);
        engine.play();
        REQUIRE(engine.awaitTransport());
        backend.run(60);
        engine.stop();
        const auto& audio = backend.capture().channels[0];
        CHECK(peakOf(audio, 2000, 5000) > 0.1);
        CHECK(peakOf(audio, 8000, 15000) > 0.1);
        CHECK(peakOf(audio, 20000, 30720) < 1e-5);
    };
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}})
        for (const Heard by :
             {Heard::Itself, Heard::Sent, Heard::SentOn, Heard::SentToRack, Heard::InRack})
            for (const bool switched : {false, true}) {
                INFO("anticipative " << options.anticipative << ", heard by " << int(by)
                                     << ", switched to it while the key was down " << switched);
                starts(options, by, switched);
            }
}

TEST_CASE("a note sent to a track plays on where the loop wraps as the track's own input changes" *
          doctest::description("rt")) {
    // The keyboard plays a track without an instrument, which sends to "Keys". That one has an
    // input of its own, whose notes would end.
    const model::Session base = keyboardSession();
    model::EditTxn t(base, 2);
    model::Track player;
    player.name = "Player";
    player.parent = kMaster;
    const Id from = t.create(player);
    t.modify<model::Track>(kMaster, [&](model::Track& m) { m.children.push_back(from); });
    Id own;
    for (const auto& e : base.routes)
        if (e.value->from.midiDevice) own = e.id;
    model::Route in = *base.routes.find(own);
    const Id keys = in.to.track.value();
    in.to.track = from;
    const Id input = t.create(in);
    t.modify<model::Track>(from, [&](model::Track& x) {
        x.record.input = input;
        x.record.armed = true;
        x.record.monitor = model::Monitor::On;
    });
    model::Route send;
    send.from.track = from;
    send.to.track = keys;
    send.midi = model::MidiRouting{};
    t.create(send);
    t.modify<model::Route>(own, [](model::Route& r) { r.from.midiDevice = "pads"; });
    const model::Session s = requireValue(t.commit());
    model::EditTxn edit(s, 3);
    edit.modify<model::Route>(own, [](model::Route& r) { r.midi->fromChannel = 2; });
    const model::Session changed = requireValue(edit.commit());

    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}})
        // The loop ends with the 30th block, and the song's notes with the start of the next.
        for (const int blocks : {29, 30, 31}) {
            INFO("anticipative " << options.anticipative << ", edit after " << blocks);
            auto [pool, media, backend, engine] =
                ManualRig(options, {.sampleRate = 48000, .blockSize = 256, .midiInputs = true},
                          keyboard({{500, 0x90, 60, 100}}, 20480));
            REQUIRE(engine.load(s));
            engine.setLoop(0, 0.16, true);
            REQUIRE(engine.awaitPlan());
            engine.play();
            REQUIRE(engine.awaitTransport());
            backend.run(blocks);
            REQUIRE(engine.load(changed));
            REQUIRE(engine.awaitPlan());
            backend.run(80 - blocks);
            engine.stop();
            const auto& audio = backend.capture().channels[0];
            for (std::size_t block = 4; block < 80; ++block) {
                double peak = 0;
                for (std::size_t i = block * 256; i < (block + 1) * 256; ++i)
                    peak = std::max(peak, std::fabs(double(audio[i])));
                INFO("block " << block);
                CHECK(peak > 0.1);
            }
        }
}

TEST_CASE("monitoring off while playing: the track plays on live, with its instance" *
          doctest::description("rt")) {
    // A monitored instrument track (live) playing short notes every ~1025
    // frames; monitoring switches off mid-play. The renderer could take the
    // track only at its render horizon, before the callback lets go of the
    // instance: the track would pass through for the render-ahead time (~9600
    // silent frames), and a fresh instance instead lost the plugin's state and
    // editor. It stays live, on the same instance, until the transport stops.
    model::Session s = synthSession(0.0);
    {
        model::EditTxn t(s, 2);
        for (const auto& e : s.midi)
            t.modify<model::MidiSource>(e.id, [](model::MidiSource& m) {
                m.sequence.notes.clear();
                for (std::int64_t k = 0; k * 41 < 16 * 960; ++k)
                    m.sequence.notes.push_back({k * 41, 20, 0, 69, 100, 0});
                m.sequence.length = 16 * 960;
            });
        s = t.commit().value();
    }
    const model::Session monitored = monitoring(s, model::Monitor::On);
    auto [pool, media, backend, engine] =
        ManualRig({.workers = 0}, {.sampleRate = 48000, .blockSize = 256, .inputs = 2},
                  {.captureFrames = 96000});
    REQUIRE(engine.load(monitored));
    REQUIRE(engine.awaitPlan());
    engine.play();
    REQUIRE(engine.awaitTransport());
    backend.run(100);  // 25600 frames, all live (nothing renders ahead)
    const Id fx = s.fx.begin()->id;
    host::Instance* const instance = pool.find(fx);
    REQUIRE(instance);
    REQUIRE(engine.load(s));  // monitoring off: still live while playing
    REQUIRE(engine.awaitPlan());
    CHECK(EngineTestAccess::latestPlan(engine).heldLive);
    CHECK(pool.find(fx) == instance);
    backend.run(250);
    CHECK(engine.processErrors() == 0);
    CHECK(engine.transport().sample == 350 * 256);  // no replay from the epoch's start
    // Stopped, the track leaves the live region, still on the same instance.
    engine.pause();
    supple::test::waitFor(
        "a plan without the live track",
        [&] { return !EngineTestAccess::latestPlan(engine).heldLive; },
        [&] {
            backend.run(1);
            engine.service();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        });
    const detail::Plan& after = EngineTestAccess::latestPlan(engine);
    CHECK_FALSE(after.anyLive);
    CHECK(pool.find(fx) == instance);
    engine.stop();
    const auto& L = backend.capture().channels[0];
    std::size_t longest = 0, run = 0;
    for (std::size_t i = 20000; i < 88000; ++i) {
        run = std::fabs(double(L[i])) < 1e-4 ? run + 1 : 0;
        longest = std::max(longest, run);
    }
    CHECK(longest < 3000);  // the gaps between notes (~525) and one cut note, never ~9600
}

TEST_CASE("anticipative Auto monitoring keeps callback state off renderer nodes") {
    model::EditTxn t(model::Session::create(model::Project::linear()), 1);
    model::Track offline;
    offline.parent = kMaster;
    offline.record.monitor = model::Monitor::Auto;
    const Id a = t.create(offline);
    model::Track live;
    live.parent = kMaster;
    live.record.armed = true;
    live.record.monitor = model::Monitor::On;
    const Id b = t.create(live);
    model::Route input;
    input.from.hwChannels = std::vector<int>{1, 2};
    input.to.track = b;
    const Id route = t.create(input);
    t.modify<model::Track>(b, [&](auto& tr) { tr.record.input = route; });
    t.modify<model::Track>(kMaster, [&](auto& tr) { tr.children = {a, b}; });
    const auto session = requireValue(t.commit());
    auto [pool, media, backend, engine] =
        ManualRig({.renderBlock = 64, .renderAheadMs = 10, .workers = 0},
                  {.sampleRate = 48000, .blockSize = 64, .inputs = 2}, {.captureFrames = 4096});
    REQUIRE(engine.load(session));
    REQUIRE(engine.awaitPlan());
    engine.play();
    backend.run(20000);
    engine.stop();
    CHECK(engine.processErrors() == 0);
    for (const auto& channel : backend.capture().channels)
        CHECK(
            std::all_of(channel.begin(), channel.end(), [](float sample) { return sample == 0; }));
}

TEST_CASE("input FX process the armed input: monitored and recorded, aligned with the plain input" *
          doctest::description("rt")) {
    host::setBridgeExecutable(BRIDGE_PATH);
    // In process and bridged.
    for (const auto isolation :
         {model::Isolation::InProcess, model::Isolation::SharedBridge, model::Isolation::Dedicated})
        for (const EngineOptions& options : {patient(kInCallback), patient({})}) {
            INFO("anticipative " << options.anticipative << ", isolation "
                                 << static_cast<int>(isolation));
            // Two channels armed on the same inputs; the second has a -6 dB input
            // FX with 64 samples of latency, and is not monitored.
            model::Session base = monitoring(synthSession(0.0), model::Monitor::Off);
            model::EditTxn t(base, 3);
            Id plain;
            for (const auto& e : base.tracks)
                if (e.value->type == model::StripType::Channel) plain = e.id;
            model::Track second;
            second.name = "Processed";
            second.parent = kMaster;
            const Id processed = t.create(second);
            t.modify<model::Track>(kMaster,
                                   [&](model::Track& m) { m.children.push_back(processed); });
            model::FxInstance fx;
            fx.plugin.id = "com.suppleaudio.test.gain";
            fx.patch =
                json::parse(
                    R"({"schema": "supple.test-gain-patch/1.0", "params": {"gain": -6, "latency": "short"}})")
                    .value();
            fx.isolation = isolation;
            const Id f = t.create(fx);
            model::Route input;
            input.from.hwChannels = std::vector<int>{1, 2};
            input.to.track = processed;
            const Id route = t.create(input);
            t.modify<model::Track>(processed, [&](model::Track& x) {
                x.inputChain = {f};
                x.record.input = route;
                x.record.armed = true;
                x.record.monitor = model::Monitor::Off;
            });
            auto committed = requireValue(t.commit());
            const model::Session s = std::move(committed);

            auto [pool, media, backend, engine] =
                ManualRig(options, {.sampleRate = 48000, .blockSize = 256, .inputs = 2},
                          {.input = [](float* const* in, std::uint32_t channels, std::uint32_t n,
                                       std::int64_t frame) {
                              for (std::uint32_t c = 0; c < channels; ++c)
                                  for (std::uint32_t i = 0; i < n; ++i)
                                      in[c][i] = static_cast<float>((frame + i) % 1000) / 1000.0f *
                                                 (c ? -1.0f : 1.0f);
                          }});
            REQUIRE(engine.load(s));
            CHECK(engine.processErrors() == 0);
            const auto dir = std::filesystem::temp_directory_path() /
                             ("supple-inputfx-" + std::to_string(supple::test::processId()));
            std::filesystem::remove_all(dir);
            REQUIRE(engine
                        .startRecording({{plain, {0, 1}, dir / "plain.wav", {}},
                                         {processed, {0, 1}, dir / "processed.wav", {}}})
                        .ok());
            engine.play();
            runCycles(engine, backend, options, 100, 256);
            auto takes = engine.stopRecording();
            CHECK(engine.bridgeLateCycles() == 0);
            engine.stop();
            REQUIRE(takes);
            REQUIRE(takes->size() == 2);
            auto a =
                audio::readAudio((*takes)[0].track == plain ? (*takes)[0].file : (*takes)[1].file);
            auto b =
                audio::readAudio((*takes)[0].track == plain ? (*takes)[1].file : (*takes)[0].file);
            REQUIRE(a);
            REQUIRE(b);
            const double g = std::pow(10.0, -6.0 / 20.0);
            const std::size_t frames = 100 * 256 - 64;  // the processed file's last 64 are padding
            double worst = 0;
            for (std::size_t c = 0; c < 2; ++c)
                for (std::size_t i = 0; i < frames; ++i)
                    worst = std::max(worst, std::fabs(double(b->channels[c][i]) -
                                                      g * double(a->channels[c][i])));
            CHECK(worst < 1e-6);
            CHECK(engine.processErrors() == 0);
            std::filesystem::remove_all(dir);
        }
}

TEST_CASE("input FX: an input of four channels is recorded whole, and pins reach all of it" *
          doctest::description("rt")) {
    // Two tracks on the same four inputs, a ramp with each channel louder than the last; one of
    // them has input FX. Its file is compared with the other's, also when an edit replaces the
    // plan during the take.
    struct Case {
        const char* plugin;
        model::PinMap pins;
        std::array<double, 4> gain;  // what the effect makes of channel k's own sample
        int from = 0;                // the channels it plays on 1 and 2 come from here on
        std::optional<model::PinMap> beside = {};  // a second one in parallel, not late
    };
    const double g = std::pow(10.0, -6.0 / 20.0);
    constexpr const char* kGain = "com.suppleaudio.test.gain";
    const std::vector<Case> cases{
        {kGain, {}, {g, g, 1, 1}},  // what no pin reaches runs beside it, in time
        {kGain, {{3, 4}, {3, 4}, {}}, {1, 1, g, g}},
        {kGain, {{3, 4}, {1, 2}, {}}, {g, g, 1, 1}, 2},
        {kGain, {{3, 4}, {3, 4}, {}}, {g, g, g, g}, 2, model::PinMap{{3, 4}, {1, 2}, {}}},
    };
    for (const Case& x : cases)
        for (int run = 0; run < 4; ++run) {
            const EngineOptions options = run % 2 ? EngineOptions{} : kInCallback;
            const bool replaced = run >= 2;
            CAPTURE(x.pins.in.size());
            CAPTURE(x.from);
            CAPTURE(replaced);
            INFO("anticipative " << options.anticipative);
            const model::Session base = monitoring(synthSession(0.0), model::Monitor::Off);
            model::EditTxn t(base, 3);
            Id plain;
            for (const auto& e : base.tracks)
                if (e.value->type == model::StripType::Channel) plain = e.id;
            const Id processed = engine_fixture::addChannel(t, model::StripType::Channel);
            model::FxInstance fx = engine_fixture::fxOf(x.plugin);
            fx.patch = requireValue(json::parse(
                R"({"schema": "supple.test-gain-patch/1.0", "params": {"gain": -6, "latency": "short"}})"));
            fx.pins = x.pins;
            std::vector<Id> effects{t.create(fx)};
            if (x.beside) {
                (*fx.patch)["params"]["latency"] = "none";
                fx.pins = *x.beside;
                fx.parallel = true;
                effects.push_back(t.create(fx));
            }
            model::Route input;
            input.from.hwChannels = std::vector<int>{1, 2, 3, 4};
            input.to.track = processed;
            const Id route = t.create(input);
            t.modify<model::Track>(processed, [&](model::Track& track) {
                track.inputChain = effects;
                track.record.input = route;
                track.record.armed = true;
                track.record.monitor = model::Monitor::Off;
            });
            const model::Session s = requireValue(t.commit());
            auto [pool, media, backend, engine] =
                ManualRig(options, {.sampleRate = 48000, .blockSize = 256, .inputs = 4},
                          {.input = [](float* const* in, std::uint32_t channels, std::uint32_t n,
                                       std::int64_t frame) {
                              for (std::uint32_t c = 0; c < channels; ++c)
                                  for (std::uint32_t i = 0; i < n; ++i)
                                      in[c][i] = static_cast<float>((frame + i) % 1000) / 4000.0f *
                                                 static_cast<float>(c + 1);
                          }});
            REQUIRE(engine.load(s));
            const engine_fixture::ProcessTempDir dir("supple-wide-input-");
            REQUIRE(engine
                        .startRecording({{plain, {0, 1, 2, 3}, dir.path / "plain.wav", {}},
                                         {processed, {0, 1, 2, 3}, dir.path / "processed.wav", {}}})
                        .ok());
            engine.play();
            runCycles(engine, backend, options, 50, 256);
            if (replaced) {
                model::EditTxn edit(s, 4);
                engine_fixture::addChannel(edit, model::StripType::Channel);
                REQUIRE(engine.load(requireValue(edit.commit())));
                if (options.anticipative) REQUIRE(engine.awaitPlan());
            }
            runCycles(engine, backend, options, 50, 256);
            auto takes = engine.stopRecording();
            engine.stop();
            REQUIRE(takes);
            REQUIRE(takes->size() == 2);
            const bool first = (*takes)[0].track == plain;
            const auto raw = requireValue(audio::readAudio((*takes)[first ? 0 : 1].file));
            const auto played = requireValue(audio::readAudio((*takes)[first ? 1 : 0].file));
            REQUIRE(played.channels.size() == 4);
            for (std::size_t c = 0; c < 4; ++c) {
                CAPTURE(c);
                const auto& source = raw.channels[c < 2 ? c + static_cast<std::size_t>(x.from) : c];
                double worst = 0, loudest = 0;
                // The processed file's last 64 frames are padding.
                for (std::size_t i = 0; i < 100 * 256 - 64; ++i) {
                    worst = std::max(worst, std::fabs(double(played.channels[c][i]) -
                                                      x.gain[c] * double(source[i])));
                    loudest = std::max(loudest, std::fabs(double(played.channels[c][i])));
                }
                CHECK(worst < 1e-6);
                CHECK(loudest > 0.1);
            }
            CHECK(engine.processErrors() == 0);
        }
}

TEST_CASE("a monitored input is heard through its input FX" * doctest::description("rt")) {
    host::setBridgeExecutable(BRIDGE_PATH);
    for (const auto isolation : {model::Isolation::InProcess, model::Isolation::SharedBridge,
                                 model::Isolation::Dedicated}) {
        INFO("isolation " << static_cast<int>(isolation));
        model::Session base = monitoring(synthSession(-6.0206));
        model::EditTxn t(base, 3);
        Id track;
        for (const auto& e : base.tracks)
            if (e.value->type == model::StripType::Channel) track = e.id;
        model::FxInstance fx;
        fx.plugin.id = "com.suppleaudio.test.gain";
        fx.patch =
            json::parse(R"({"schema": "supple.test-gain-patch/1.0", "params": {"gain": -6}})")
                .value();
        fx.isolation = isolation;
        const Id f = t.create(fx);
        t.modify<model::Track>(track, [&](model::Track& x) { x.inputChain = {f}; });
        const model::Session s = t.commit().value();
        for (const EngineOptions& options : {patient(kInCallback), patient({})}) {
            INFO("anticipative " << options.anticipative);
            auto [pool, media, backend, engine] =
                ManualRig(options, {.sampleRate = 48000, .blockSize = 256, .inputs = 2},
                          constantInput(48000));
            REQUIRE(engine.load(s));
            REQUIRE(engine.awaitPlan());
            backend.run(20);  // stopped: the input, the input FX, the fader and centre pan
            const auto& cap = backend.capture();
            const double g = 0.5 * std::pow(10.0, -6.0 / 20.0);
            CHECK(double(cap.channels[0][4000]) == doctest::Approx(0.5 * g).epsilon(1e-4));
            CHECK(double(cap.channels[1][4000]) == doctest::Approx(-0.25 * g).epsilon(1e-4));
            CHECK(engine.processErrors() == 0);
            CHECK(engine.bridgeLateCycles() == 0);
        }
    }
}

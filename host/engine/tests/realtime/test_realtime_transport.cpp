// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Play, pause, seek, loop and count-in, and what each resets.
#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <supple/audio/audio_file.h>
#include <supple/engine/realtime.h>
#include <supple/host/bridge.h>
#include <supple/host/instance.h>
#include <supple/test/result.h>
#include <supple/test/wait.h>

#include "../../../../tests/file_platform.h"
#include "devices/stalled_backend.h"
#include "engine_test_access.h"
#include "plugins/bridge_patience.h"
#include "realtime/realtime_support.h"

using namespace supple;
using namespace supple::engine;

using model::Id;
using model::kMaster;

namespace {

using supple::engine::test::patient;

// Sixteen strips of a sine and a gain, the first ten monitored (their 20
// instances the live region's) and every other gain in a shared bridge.
model::Session manyResetsSession() {
    const model::Session base = synthSession(-18.0, "com.suppleaudio.test.gain", 16);
    model::EditTxn edit(base, 2);
    unsigned count = 0;
    for (const auto& track : base.tracks) {
        if (track.id == kMaster || count++ >= 10) continue;
        model::Route route;
        route.from.hwChannels = std::vector<int>{1, 2};
        route.to.track = track.id;
        const Id input = edit.create(route);
        edit.modify<model::Track>(track.id, [&](model::Track& tr) {
            tr.record.input = input;
            tr.record.armed = true;
            tr.record.monitor = model::Monitor::On;
        });
    }
    unsigned gains = 0;
    for (const auto& fx : base.fx)
        if (fx.value->plugin.id == "com.suppleaudio.test.gain" && gains++ % 2 == 0)
            edit.modify<model::FxInstance>(
                fx.id, [](model::FxInstance& f) { f.isolation = model::Isolation::SharedBridge; });
    return edit.commit().value();
}

// A device whose callback runs once more while it stops, after the engine
// has asked to shut down: a real device's thread racing Engine::stop.
class CycleInStop : public DummyBackend {
  public:
    explicit CycleInStop(Options options) : DummyBackend(std::move(options)) {}
    void stop() override {
        run(1);
        DummyBackend::stop();
    }
};

}  // namespace

TEST_CASE("in the callback: transport requests between callbacks are never dropped") {
    auto [pool, media, backend, engine] =
        ManualRig(kInCallback, {.sampleRate = 48000, .blockSize = 256}, {.captureFrames = 4800});
    REQUIRE(engine.load(synthSession(0.0)));
    for (int i = 0; i < 40; ++i) {  // 120 requests, more than any queue held
        engine.play();
        engine.seek(0.5);
        engine.pause();
    }
    engine.seek(1.0);
    engine.play();
    backend.run(1);
    CHECK(engine.transport().playing);
    CHECK(engine.transport().sample == 48000 + 256);
    for (int i = 0; i < 70; ++i) engine.play();
    engine.pause();
    backend.run(1);
    CHECK_FALSE(engine.transport().playing);
    CHECK(engine.transport().sample == 48000 + 256);
}

TEST_CASE("a seek off the block grid never grows event storage on the audio thread" *
          doctest::description("rt")) {
    for (const EngineOptions& options : {kInCallback, EngineOptions{.renderBlock = 100}}) {
        auto pool = makePool();
        MediaCache media;
        DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = 4800});
        Engine engine(pool, media, options);
        // Two notes at sample 75, two at 100: aligned 100-frame blocks hold two
        // each, but the block [1, 101) after a one-sample seek holds all four.
        REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 100}));
        REQUIRE(engine.load(clusterSession({3, 3, 4, 4})));
        engine.seek(1.0 / 48000.0);
        engine.play();
        if (options.anticipative) REQUIRE(engine.awaitRendered(400));
        backend.run(4);  // under rtsan an allocation here aborts
        CHECK(engine.processErrors() == 0);
        double energy = 0;
        for (std::size_t i = 100; i < 400; ++i)
            energy +=
                double(backend.capture().channels[0][i]) * double(backend.capture().channels[0][i]);
        CHECK(energy > 1.0);  // all four notes sound
        engine.stop();
    }
}

TEST_CASE("in-callback, a pause resets each plug-in once" * doctest::description("rt")) {
    // A pause is a new epoch, which starts the plug-ins afresh; the stop it
    // also is reset them again in the same cycle, a second round trip to a
    // bridged plug-in. Also a seek and a pause in one cycle. (Every pause is
    // a new epoch now: only a count-in started while playing stops without
    // one, and that stop resets on its own.)
    for (const bool seekToo : {false, true}) {
        INFO("a seek in the same cycle " << seekToo);
        auto [pool, media, backend, engine] = ManualRig(
            kInCallback, {.sampleRate = 48000, .blockSize = 256}, {.captureFrames = 48000});
        const model::Session s = synthSession(0.0, "com.suppleaudio.test.gain");
        Id gain;
        for (const auto& e : s.fx)
            if (e.value->plugin.id == "com.suppleaudio.test.gain") gain = e.id;
        REQUIRE(engine.load(s));
        engine.play();
        backend.run(10);
        REQUIRE(pool.find(gain));
        const std::uint32_t before = pool.find(gain)->resets();
        if (seekToo) engine.seek(0.5);
        engine.pause();
        backend.run(1);
        CHECK(pool.find(gain)->resets() - before == 1);
        backend.run(2);
        CHECK(pool.find(gain)->resets() - before == 1);
    }
}

// Engine::Impl::resetMarked on the device callback: past a few instances the
// in-process resets are a job on the live pool, over the graph the
// executor's blocks run on (the in-callback executor's whole plan, the live
// region's), and bridged ones follow on the callback. With helpers or
// without, each plug-in is reset once at each transport change: a play
// start only those off the live region, a seek and a pause every one, but for
// the strips that ring on through it; and the in-callback executor plays the
// same with helpers as without.
TEST_CASE("many plug-ins reset once per transport change, with live helpers or without" *
          doctest::description("rt")) {
    constexpr std::uint32_t kBlock = 128;
    host::setBridgeExecutable(BRIDGE_PATH);
    const model::Session s = manyResetsSession();
    std::vector<Id> fx, liveFx;
    for (const auto& e : s.fx) fx.push_back(e.id);
    for (const auto& t : s.tracks)
        if (t.value->record.monitor == model::Monitor::On && t.value->record.input)
            liveFx.insert(liveFx.end(), t.value->chain.begin(), t.value->chain.end());
    REQUIRE(fx.size() == 32);
    REQUIRE(liveFx.size() == 20);
    std::vector<std::uint32_t> startExpected;  // off the live region: 1
    for (const Id& id : fx)
        startExpected.push_back(std::count(liveFx.begin(), liveFx.end(), id) == 0 ? 1u : 0u);
    const std::vector<std::uint32_t> once(fx.size(), 1);
    std::vector<float> reference[2][2];  // the in-callback executor's, without helpers
    for (EngineOptions options :
         {patient(kInCallback), patient({.anticipative = false, .workers = 3}),
          patient({.workers = 0}), patient({.workers = 3})})
        for (const bool ringsOn : {false, true}) {
            INFO("anticipative " << options.anticipative << ", workers " << options.workers
                                 << ", rings on " << ringsOn);
            options.smoothTransport = ringsOn;
            // The strips someone is heard on play through a cut (Node::ringsOn).
            const auto& atCut = ringsOn ? startExpected : once;
            auto [pool, media, backend, engine] =
                ManualRig(options, {.sampleRate = 48000, .blockSize = kBlock, .inputs = 2},
                          {.captureFrames = 48000});
            REQUIRE(engine.load(s));
            INFO("live helpers " << engine.liveHelpers());
            if (options.anticipative) REQUIRE(engine.awaitPlan());
            std::int64_t cycles = 0;
            const auto advance = [&](std::int64_t n) {
                if (options.anticipative) {
                    backend.run(1);  // into a new epoch, as awaitRendered expects
                    runAhead(engine, backend, n, kBlock);
                } else {
                    backend.run(n + 1);
                }
                cycles += n + 1;
            };
            const auto processing = [&] {
                for (const Id& id : fx)
                    if (!pool.find(id) || !pool.find(id)->processing()) return false;
                return true;
            };
            for (int k = 0; k < 100 && !processing(); ++k) advance(1);
            REQUIRE(processing());
            const auto resets = [&] {
                std::vector<std::uint32_t> out;
                for (const Id& id : fx) out.push_back(pool.find(id)->resets());
                return out;
            };
            const auto since = [&](const std::vector<std::uint32_t>& then) {
                std::vector<std::uint32_t> out = resets();
                for (std::size_t i = 0; i < out.size(); ++i) out[i] -= then[i];
                return out;
            };
            const std::int64_t played = cycles * kBlock;
            // Mid-note at each change: note 0 at the start, note 3 at 1.6 s.
            auto before = resets();
            engine.play();
            advance(40);
            REQUIRE(engine.transport().playing);
            CHECK(since(before) == startExpected);
            before = resets();
            engine.seek(1.6);
            advance(40);
            CHECK(since(before) == atCut);
            before = resets();
            engine.pause();
            advance(8);
            REQUIRE_FALSE(engine.transport().playing);
            CHECK(since(before) == atCut);
            CHECK(engine.processErrors() == 0);
            CHECK(engine.bridgeLateCycles() == 0);
            engine.stop();
            if (options.anticipative) continue;
            const auto& cap = backend.capture();
            for (std::size_t c = 0; c < 2; ++c) {
                const std::vector<float> heard(cap.channels[c].begin() + played,
                                               cap.channels[c].begin() + cycles * kBlock);
                if (options.workers == 0)
                    reference[ringsOn][c] = heard;
                else
                    CHECK(heard == reference[ringsOn][c]);
            }
        }
}

TEST_CASE("stop() stops plugins on the audio thread even with second-long gaps between callbacks" *
          doctest::description("rt")) {
    auto pool = makePool();
    MediaCache media;
    // 8192 frames at 8 kHz: a callback about once a second, paced like a device.
    DummyBackend backend({.mode = DummyBackend::Mode::Thread, .paced = true});
    Engine engine(pool, media);
    model::Session s = synthSession(0.0);
    model::Project project = *s.project;
    project.sampleRate = 8000;
    s.project = std::make_shared<const model::Project>(project);
    REQUIRE(engine.start(backend, {.sampleRate = 8000, .blockSize = 8192}));
    REQUIRE(engine.load(s));
    engine.play();
    while (backend.cycles() < 1) std::this_thread::yield();
    engine.stop();  // lands mid-gap: no timeout, no stop from this thread
    CHECK(engine.lastStopOnAudioThread());
    CHECK(engine.processErrors() == 0);
}

TEST_CASE("a manual backend's stop is the audio thread's stop") {
    auto [pool, media, backend, engine] = ManualRig({}, {.sampleRate = 48000, .blockSize = 256});
    REQUIRE(engine.load(synthSession(0.0)));
    engine.play();
    backend.run(2);
    engine.stop();
    CHECK(engine.lastStopOnAudioThread());
}

TEST_CASE(
    "anticipative: pause drops queued audio at once, seek plays no stale audio, the position is "
    "the "
    "listener's" *
    doctest::description("rt")) {
    auto [pool, media, backend, engine] =
        ManualRig({}, {.sampleRate = 48000, .blockSize = 256}, {.captureFrames = 48000});
    REQUIRE(engine.load(synthSession(0.0)));
    engine.play();
    REQUIRE(engine.awaitTransport());
    CHECK(engine.transport().playing);
    CHECK(engine.transport().sample == 0);
    runAhead(engine, backend, 10, 256);
    CHECK(engine.transport().sample == 2560);
    const auto& cap = backend.capture();
    auto peakOf = [&](std::size_t from, std::size_t to) {
        double m = 0;
        for (std::size_t i = from; i < to; ++i)
            m = std::max(m, std::fabs(double(cap.channels[0][i])));
        return m;
    };
    CHECK(peakOf(2304, 2560) > 0.1);  // the first note sounds
    engine.pause();
    backend.run(1);  // Only the last sample decays. No queued audio plays.
    const auto& out = cap.channels[0];
    for (int i = 2560; i < 2560 + 144; ++i) {
        CHECK(std::abs(out[i]) <= std::abs(out[i - 1]));
        CHECK(out[i] * out[2559] >= 0);
    }
    CHECK(peakOf(2560 + 144, 2816) == 0.0);
    REQUIRE(engine.awaitTransport());
    CHECK_FALSE(engine.transport().playing);
    CHECK(engine.transport().sample == 2560);  // the listener's position, not the renderer's
    engine.play();                             // resumes there
    REQUIRE(engine.awaitTransport());
    runAhead(engine, backend, 4, 256);
    CHECK(engine.transport().sample == 2560 + 1024);
    engine.seek(1.0);  // while playing
    REQUIRE(engine.awaitTransport());
    CHECK(engine.transport().sample == 48000);
    runAhead(engine, backend, 1, 256);
    CHECK(engine.transport().sample == 48000 + 256);
    CHECK(engine.anticipationMisses() == 0);
    engine.stop();
    CHECK(engine.lastStopOnAudioThread());  // the renderer stopped the plugins
}

TEST_CASE("anticipative: a start plays its first cycle whole or not at all" *
          doctest::description("rt")) {
    // A 512-frame device cycle against 256-frame render blocks. With only the
    // first block rendered, the cycle is pre-roll (silent, time holding
    // still, no miss), not 256 frames and a gap no counter shows. Then the
    // output is the offline render from its first frame.
    const model::Session s = synthSession(0.0);
    auto [pool, media, backend, engine] =
        ManualRig({.renderBlock = 256, .workers = 0}, {.sampleRate = 48000, .blockSize = 512},
                  {.captureFrames = 48000});
    REQUIRE(engine.load(s));
    engine.holdRendererFrom(256);
    engine.play();
    REQUIRE(engine.awaitRendered(256));
    backend.run(2);
    CHECK(engine.anticipationMisses() == 0);
    CHECK(engine.transport().sample == 0);
    engine.holdRendererFrom(INT64_MAX);
    runAhead(engine, backend, 80, 512);
    CHECK(engine.anticipationMisses() == 0);
    engine.stop();
    auto offline = renderOffline(s, pool, {.startSeconds = 0, .endSeconds = 1.0}).value();
    CHECK(maxDiff(backend.capture().channels[0], 2 * 512, offline.audio.channels[0], 40000) == 0.0);
}

TEST_CASE("anticipative: a start's first cycle plays on past a loop wrap" *
          doctest::description("rt")) {
    // A 200-frame loop makes 200-frame chunks. With 1200 frames rendered the
    // pre-roll passes, the cycle plays 200 frames to the wrap, and the rest
    // of it is played by a second pull. That pull asked the pre-roll again
    // (1000 frames ahead now, under the block) and left 56 frames silent,
    // time held and no miss counted. The held run must play as one whose
    // renderer is well ahead.
    const model::Session s = synthSession(0.0);
    const auto play = [&](bool hold, DummyBackend& backend) {
        auto pool = makePool();
        MediaCache media;
        Engine engine(pool, media, EngineOptions{.workers = 0});
        REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 256}));
        REQUIRE(engine.load(s));
        engine.setLoop(0.0, 200.0 / 48000.0, true);
        if (hold) engine.holdRendererFrom(1200);
        engine.play();
        REQUIRE(engine.awaitRendered(hold ? 1200 : 4096));
        backend.run(1);
        const auto sample = engine.transport().sample;
        CHECK(engine.anticipationMisses() == 0);
        engine.holdRendererFrom(INT64_MAX);
        engine.stop();
        return sample;
    };
    DummyBackend ahead({.mode = DummyBackend::Mode::Manual, .captureFrames = 256});
    const auto reference = play(false, ahead);
    DummyBackend held({.mode = DummyBackend::Mode::Manual, .captureFrames = 256});
    CHECK(play(true, held) == reference);
    const auto& out = held.capture().channels[0];
    REQUIRE(out.size() >= 256);
    CHECK(std::any_of(out.begin() + 200, out.begin() + 256, [](float v) { return v != 0; }));
    for (std::size_t c = 0; c < 2; ++c)
        CHECK((held.capture().channels[c] == ahead.capture().channels[c]));
}

TEST_CASE("anticipative: a start and a locate are heard as soon as their first render block is" *
          doctest::description("rt")) {
    // Pre-roll waits for a whole render block, which a plain start or a
    // locate renders first: the cycle after it plays, as it always did.
    const model::Session s = synthSession(0.0);
    auto [pool, media, backend, engine] = ManualRig(
        {.workers = 0}, {.sampleRate = 48000, .blockSize = 256}, {.captureFrames = 48000});
    REQUIRE(engine.load(s));
    engine.holdRendererFrom(1024);
    engine.play();
    REQUIRE(engine.awaitRendered(1024));
    backend.run(1);
    CHECK(engine.transport().sample == 256);
    engine.holdRendererFrom(INT64_MAX);
    runAhead(engine, backend, 10, 256);
    engine.holdRendererFrom(1024);  // each epoch's stream: the locate's first block
    engine.seek(1.0);
    REQUIRE(engine.awaitTransport());
    REQUIRE(engine.awaitRendered(1024));
    backend.run(1);
    CHECK(engine.transport().sample == 48000 + 256);
    CHECK(engine.anticipationMisses() == 0);
    engine.holdRendererFrom(INT64_MAX);
}

TEST_CASE("anticipative: a cycle that plays audio and then runs short counts a miss" *
          doctest::description("rt")) {
    // A 10 ms request is shorter than one 1024-frame period. Starting
    // half a period short must hold the clock. The same shortage once
    // playing delivers the available prefix and counts exactly one miss.
    const model::Session s = synthSession(0.0);
    auto [pool, media, backend, engine] =
        ManualRig({.renderBlock = 64, .renderAheadMs = 10.0, .workers = 0},
                  {.sampleRate = 48000, .blockSize = 1024}, {.captureFrames = 4096});
    REQUIRE(engine.load(s));
    engine.holdRendererFrom(512);
    engine.play();
    REQUIRE(engine.awaitRendered(512));
    backend.run(1);
    CHECK(engine.anticipationMisses() == 0);
    CHECK(engine.transport().sample == 0);
    engine.holdRendererFrom(1536);
    REQUIRE(engine.awaitRendered(1024));
    backend.run(1);
    CHECK(engine.transport().sample == 1024);
    CHECK(engine.anticipationMisses() == 0);
    REQUIRE(engine.awaitRendered(512));
    backend.run(1);
    CHECK(engine.anticipationMisses() == 1);
    CHECK(engine.transport().sample == 1536);
    const auto& out = backend.capture().channels[0];
    const auto heard = [&](int first, int last) {
        return std::any_of(out.begin() + first, out.begin() + last, [](float x) { return x != 0; });
    };
    CHECK_FALSE(heard(0, 1024));
    CHECK(heard(1024, 2048));
    CHECK(heard(2048, 2560));
    CHECK(heard(2560, 2560 + 144));  // a 3 ms decay into the hole
    CHECK_FALSE(heard(2560 + 144, 3072));
}

TEST_CASE("anticipative: a renderer that falls behind counts misses and plays silence") {
    auto [pool, media, backend, engine] =
        ManualRig({}, {.sampleRate = 48000, .blockSize = 256}, {.captureFrames = 96000});
    REQUIRE(engine.load(synthSession(0.0)));
    engine.play();
    runAhead(engine, backend, 4, 256);
    engine.holdRenderer(true);
    REQUIRE(engine.awaitRendererHeld());
    backend.run(100);  // 25600 frames: more than was rendered ahead
    CHECK(engine.anticipationMisses() > 0);
    double tail = 0;
    for (std::size_t i = 25000; i < 26624; ++i)
        tail = std::max(tail, std::fabs(double(backend.capture().channels[0][i])));
    CHECK(tail == 0.0);
    engine.holdRenderer(false);
    runAhead(engine, backend, 10, 256);  // and it catches up
}

TEST_CASE("anticipative on a paced device: edits and transport from the main thread race-free" *
          doctest::description("rt")) {
    auto pool = makePool();
    MediaCache media;
    DummyBackend backend({.mode = DummyBackend::Mode::Thread, .paced = true});
    Engine engine(pool, media, {.renderBlock = 512, .renderAheadMs = 50, .workers = 3});
    REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 128}));
    REQUIRE(engine.load(synthSession(0.0, "com.suppleaudio.test.gain")));
    engine.play();
    for (int i = 0; i < 40; ++i) {
        const auto until = backend.cycles() + 4;
        while (backend.cycles() < until) std::this_thread::yield();
        switch (i % 5) {
            case 0:
                REQUIRE(engine.load(synthSession(-0.5 * i, "com.suppleaudio.test.gain")));
                break;
            case 1:
                engine.seek(0.1 * i);
                break;
            case 2:
                engine.pause();
                break;
            case 3:
                engine.play();
                break;
            default:
                engine.service();
        }
    }
    engine.stop();
    CHECK(engine.processErrors() == 0);
    CHECK(engine.lastStopOnAudioThread());
}

TEST_CASE("a cycle that runs while the engine stops starts no plug-in again; a restart plays them" *
          doctest::description("rt")) {
    // Both executors, with a monitored track: the in-callback executor holds
    // every plug-in; the anticipative one shares them with the renderer (the
    // synth) and the callback's live region (the vocal's gain).
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        CAPTURE(options.anticipative);
        auto pool = makePool();
        MediaCache media;
        const model::Session s = withVocal(true);
        const BackendConfig config{.sampleRate = 48000, .blockSize = 256, .inputs = 2};
        {
            CycleInStop backend(rampInput(4096));
            Engine engine(pool, media, options);
            REQUIRE(engine.start(backend, config));
            REQUIRE(engine.load(s));
            engine.play();
            runAheadOnState(engine, backend, 8, 256);
            engine.stop();  // its last cycle sees the request, then the final callback
            CHECK(engine.processErrors() == 0);
        }
        // Nothing is left processing without an owner, which a new engine
        // on this pool could never claim (its stage would pass through).
        for (const auto& e : s.fx) {
            const host::Instance* in = pool.find(e.id);
            REQUIRE(in);
            CAPTURE(e.value->plugin.id);
            CHECK_FALSE(in->processing());
            CHECK(in->owner() == nullptr);
        }
        // An engine restarted on the same pool (a device restart) runs them all.
        DummyBackend backend(rampInput(4096));
        Engine engine(pool, media, options);
        REQUIRE(engine.start(backend, config));
        REQUIRE(engine.load(s));
        engine.play();
        runAheadOnState(engine, backend, 8, 256);
        for (const auto& e : s.fx) {
            const host::Instance* in = pool.find(e.id);
            CAPTURE(e.value->plugin.id);
            CHECK(in->processing());
            CHECK(in->owner() != nullptr);
        }
        CHECK(engine.processErrors() == 0);
        engine.stop();
    }
}

// The pool keeps the plug-ins, and with them what they hold: the end of a delay, a note.
TEST_CASE("an engine started again on the same plug-ins begins in silence" *
          doctest::description("rt")) {
    host::setBridgeExecutable(BRIDGE_PATH);
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}})
        for (const auto isolation : {model::Isolation::InProcess, model::Isolation::SharedBridge}) {
            CAPTURE(options.anticipative);
            CAPTURE(isolation);
            // The vocal's gain delays what is sung by 64 frames; the synth holds a note.
            const model::Session vocal = withVocal(true);
            model::EditTxn t(vocal, vocal.version + 1);
            for (const auto& e : vocal.fx)
                if (e.value->plugin.id == "com.suppleaudio.test.gain")
                    t.modify<model::FxInstance>(e.id, [&](model::FxInstance& f) {
                        f.isolation = isolation;
                        f.patch = json::parse(R"({"schema":"supple.test-gain-patch/1.0",
                                                  "params":{"latency":"short"}})")
                                      .value();
                    });
            const model::Session s = t.commit().value();
            auto pool = makePool();
            MediaCache media;
            const BackendConfig config{.sampleRate = 48000, .blockSize = 256, .inputs = 2};
            const auto sound = [&](DummyBackend::Options device, bool play) {
                DummyBackend backend(std::move(device));
                Engine engine(pool, media, patient(options));
                REQUIRE(engine.start(backend, config));
                REQUIRE(engine.load(s));
                if (play) engine.play();
                runAheadOnState(engine, backend, 16, 256);
                engine.stop();
                CHECK(engine.processErrors() == 0);
                return std::max(peakOf(backend.capture().channels[0], 0, 4096),
                                peakOf(backend.capture().channels[1], 0, 4096));
            };
            CHECK(sound(constantInput(4096), true) > 0.1);
            CHECK(sound({.mode = DummyBackend::Mode::Manual, .captureFrames = 4096}, false) == 0);
        }
}

// A plug-in's latency mode (Ferric's and Plateau's "Low Latency"): changing
// it while the engine runs makes the plug-in request a restart, which waits
// for processing to stop. The engine takes it off its executors, restarts the
// same instance and compensates its new latency.
TEST_CASE("a plug-in that asks to restart while processing gets restarted with its new latency" *
          doctest::description("rt")) {
    for (const bool anticipative : {false, true}) {
        INFO("anticipative " << anticipative);
        auto [pool, media, backend, engine] =
            ManualRig(anticipative ? EngineOptions{.workers = 2} : kInCallback,
                      {.sampleRate = 48000, .blockSize = 256, .inputs = 2}, rampInput(96000));
        auto withLatency = [](const char* choice) {
            auto s = synthSession(0, "com.suppleaudio.test.gain");
            model::EditTxn t(s, 5);
            for (const auto& e : s.fx)
                if (e.value->plugin.id == "com.suppleaudio.test.gain")
                    t.modify<model::FxInstance>(e.id, [&](model::FxInstance& fx) {
                        fx.patch =
                            json::parse(
                                std::string(
                                    R"({"schema": "supple.test-gain-patch/1.0", "params": {"latency": ")") +
                                choice + R"("}})")
                                .value();
                    });
            return t.commit().value();
        };
        const auto none = withLatency("none");
        Id gain;
        for (const auto& e : none.fx)
            if (e.value->plugin.id == "com.suppleaudio.test.gain") gain = e.id;
        REQUIRE(engine.load(none));
        REQUIRE(engine.awaitPlan());
        engine.play();
        auto run = [&](int cycles) {
            if (anticipative)
                runAhead(engine, backend, cycles, 256);
            else
                backend.run(cycles);
            engine.service();
        };
        run(20);
        host::Instance* instance = pool.find(gain);
        REQUIRE(instance);
        CHECK(instance->latency() == 0);
        CHECK(instance->processing());
        // The mode changes while playing: the plug-in asks for a restart.
        REQUIRE(engine.load(withLatency("short")));
        for (int i = 0; i < 40 && instance->latency() != 64; ++i) run(4);
        CHECK(pool.find(gain) == instance);  // restarted, not recreated
        CHECK(instance->latency() == 64);
        CHECK(pool.rememberedLatency(gain) == 64);
        CHECK_FALSE(pool.restarting(gain));
        // Back on its executor, processing, with the new compensation.
        for (int i = 0; i < 20 && !instance->processing(); ++i) run(4);
        CHECK(instance->processing());
        CHECK(engine.processErrors() == 0);
    }
}

TEST_CASE("a transport write in progress never stalls the audio callback" *
          doctest::description("rt")) {
    // The main thread preempted inside a seek/loop write: the callback must
    // not wait for it (it keeps its epoch and loop for another cycle), and
    // both executors then take the new epoch with its own loop.
    for (const bool anticipative : {true, false}) {
        CAPTURE(anticipative);
        auto [pool, media, backend, engine] = ManualRig(
            {.anticipative = anticipative, .workers = 0}, {.sampleRate = 48000, .blockSize = 256});
        REQUIRE(engine.load(synthSession(0.0)));
        if (anticipative) REQUIRE(engine.awaitPlan());
        engine.setLoop(0.0, 1.0, true);
        engine.play();
        REQUIRE(engine.awaitTransport());
        backend.run(8);
        const std::uint64_t before = EngineTestAccess::epoch(engine);
        const LoopRange old = EngineTestAccess::rtLoop(engine);
        CHECK(old.end == 48000);

        const std::uint64_t seq = EngineTestAccess::beginWrite(engine);
        EngineTestAccess::loopAndEpoch(engine, 4800, 24000);  // not published yet
        auto cycles = std::async(std::launch::async, [&] { backend.run(16); });
        const bool returned = cycles.wait_for(supple::test::kPatience) == std::future_status::ready;
        if (!returned) EngineTestAccess::endWrite(engine, seq);  // let it finish, then fail
        cycles.wait();
        REQUIRE(returned);
        if (anticipative) CHECK(EngineTestAccess::rtEpoch(engine) == before);
        CHECK(EngineTestAccess::rtLoop(engine).end == old.end);

        EngineTestAccess::endWrite(engine, seq);
        backend.run(1);
        const LoopRange now = EngineTestAccess::rtLoop(engine);
        CHECK(now.start == 4800);
        CHECK(now.end == 24000);
        if (anticipative) {
            CHECK(EngineTestAccess::rtEpoch(engine) == before + 1);
            supple::test::waitFor(
                "the renderer to take the seek",
                [&] { return EngineTestAccess::rendererEpoch(engine) == before + 1; },
                supple::test::Nap{});
            CHECK(EngineTestAccess::rendererLoop(engine).start == 4800);
            CHECK(EngineTestAccess::rendererLoop(engine).end == 24000);
        }
    }
}

TEST_CASE("a pause preempted halfway through its write resets each plug-in once, when published" *
          doctest::description("rt")) {
    // A stale play flag once reset the renderer for the stop and again
    // for the epoch. Hold the write across four complete callbacks.
    for (bool rate : {false, true})
        for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
            INFO("anticipative " << options.anticipative);
            auto [pool, media, backend, engine] =
                ManualRig(options, {.sampleRate = 48000, .blockSize = 256});
            INFO("rate plan " << rate);
            auto s = synthSession(0.0, "com.suppleaudio.test.gain");
            if (rate) {
                model::EditTxn edit(s, 3);
                auto project = edit.project();
                project.playrate = {1.25, false};
                edit.setProject(project);
                s = edit.commit().value();
            }
            Id gain;
            for (const auto& e : s.fx)
                if (e.value->plugin.id == "com.suppleaudio.test.gain") gain = e.id;
            REQUIRE(engine.load(s));
            if (options.anticipative) REQUIRE(engine.awaitPlan());
            engine.play();
            REQUIRE(engine.awaitTransport());
            runCycles(engine, backend, options, 10, 256);
            REQUIRE(pool.find(gain));
            const std::uint32_t before = pool.find(gain)->resets();
            const std::uint64_t epoch = EngineTestAccess::rtEpoch(engine);
            const std::uint64_t seq = EngineTestAccess::beginWrite(engine);
            EngineTestAccess::stopAndEpoch(engine);  // pause()'s, not published yet
            backend.run(4);
            CHECK(pool.find(gain)->resets() == before);
            CHECK(EngineTestAccess::rtEpoch(engine) == epoch);
            if (!options.anticipative) CHECK(EngineTestAccess::callbackPlaying(engine));
            EngineTestAccess::endWrite(engine, seq);
            EngineTestAccess::wakeRenderer(engine);  // as pause() does once published
            backend.run(1);
            REQUIRE(engine.awaitTransport());
            backend.run(2);
            CHECK(pool.find(gain)->resets() - before == 1);
            CHECK_FALSE(engine.transport().playing);
            CHECK(engine.processErrors() == 0);
        }
}

TEST_CASE("a count-in preempted halfway through its write is taken whole, and a pause ends it" *
          doctest::description("rt")) {
    // A new count read alongside a stale stop: it must not cancel the count
    // and start playback at once.
    constexpr std::uint32_t kBlock = 256;
    constexpr std::int64_t kBar = 96000;
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        INFO("anticipative " << options.anticipative);
        auto [pool, media, backend, engine] =
            ManualRig(options, {.sampleRate = 48000, .blockSize = kBlock});
        REQUIRE(engine.load(synthSession(0.0)));
        if (options.anticipative) REQUIRE(engine.awaitPlan());
        backend.run(2);
        const std::uint64_t seq = EngineTestAccess::beginWrite(engine);
        EngineTestAccess::countAndPlay(engine, kBar, kBar / 4, 4);  // not published yet
        backend.run(4);
        CHECK_FALSE(EngineTestAccess::counting(engine));
        if (!options.anticipative) CHECK_FALSE(EngineTestAccess::callbackPlaying(engine));
        EngineTestAccess::endWrite(engine, seq);
        EngineTestAccess::wakeRenderer(engine);  // as playCountIn() does once published
        backend.run(4);
        CHECK(engine.transport().countingIn);
        CHECK(engine.transport().sample == 0);
        engine.pause();
        backend.run(1);
        CHECK_FALSE(engine.transport().countingIn);
        REQUIRE(engine.awaitTransport());
        CHECK_FALSE(engine.transport().playing);
        engine.play();
        if (options.anticipative) {
            REQUIRE(engine.awaitTransport());
            runAhead(engine, backend, 8, kBlock);
        } else {
            backend.run(8);
        }
        CHECK_FALSE(engine.transport().countingIn);
        CHECK(engine.transport().playing);
        CHECK(engine.transport().sample > 0);
        // The device can miss the pause entirely. A count it had already
        // started, or one queued and cancelled between cycles, ends either way.
        for (bool started : {false, true}) {
            engine.playCountIn(kBar, kBar / 4, 4);
            if (started) {
                backend.run(1);
                CHECK(engine.transport().countingIn);
            }
            engine.pause();
            engine.play();
            backend.run(1);
            CHECK_FALSE(engine.transport().countingIn);
        }
    }
}

TEST_CASE("a count-in clicks a bar while the position holds, then plays and records on time" *
          doctest::description("rt")) {
    // 120 BPM 4/4 at 48 kHz: a beat is 24000 frames, the bar 96000. Block 333
    // splits a cycle where the count ends.
    constexpr std::uint32_t kBlock = 333;
    constexpr std::int64_t kBar = 96000, kTotal = 130000, kCycles = kTotal / kBlock + 1;
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        INFO("anticipative " << options.anticipative);
        auto runOnce = [&](bool countIn, std::vector<float>& out, RecordedTake* recorded) {
            auto [pool, media, backend, engine] =
                ManualRig(options, {.sampleRate = 48000, .blockSize = kBlock, .inputs = 2},
                          {.captureFrames = kCycles * kBlock,
                           .input = [](float* const* in, std::uint32_t channels, std::uint32_t n,
                                       std::int64_t frame) {
                               for (std::uint32_t c = 0; c < channels; ++c)
                                   for (std::uint32_t i = 0; i < n; ++i)
                                       in[c][i] = static_cast<float>(frame + i);
                           }});
            const model::Session s = synthSession(0.0);
            REQUIRE(engine.load(s));
            engine.setMetronome(false, 0.0);  // the count clicks regardless
            const auto dir = std::filesystem::temp_directory_path() /
                             ("supple-count-" + std::to_string(supple::test::processId()));
            std::filesystem::remove_all(dir);
            if (recorded) {
                Id track;
                for (const auto& e : s.tracks)
                    if (e.value->type == model::StripType::Channel) track = e.id;
                REQUIRE(engine.startRecording({{track, {0, 1}, dir / "take.wav", {}}}));
            }
            if (countIn)
                engine.playCountIn(kBar, kBar / 4, 4);
            else
                engine.play();
            const std::int64_t half = kBar / 2 / kBlock;  // mid-count
            runCycles(engine, backend, options, half, kBlock);
            if (countIn) {
                const TransportState mid = engine.transport();
                CHECK(mid.countingIn);
                CHECK(mid.sample == 0);
            }
            runCycles(engine, backend, options, kCycles - half, kBlock);
            CHECK_FALSE(engine.transport().countingIn);
            if (recorded) {
                auto takes = requireValue(engine.stopRecording());
                REQUIRE(takes.size() == 1);
                *recorded = takes[0];
                auto audio = requireValue(audio::readAudio(recorded->file));
                REQUIRE(audio.frames() > 0);
                // The take's first frame is the input heard when the count ended.
                CHECK(audio.channels[0][0] == static_cast<float>(kBar));
            }
            engine.stop();
            out = backend.capture().channels[0];
            std::filesystem::remove_all(dir);
        };
        std::vector<float> reference, counted;
        runOnce(false, reference, nullptr);
        RecordedTake take;
        runOnce(true, counted, &take);
        REQUIRE(counted.size() >= static_cast<std::size_t>(kTotal));
        // Four clicks, the first accented, then silence to the end of the bar.
        std::vector<std::size_t> onsets;
        for (std::size_t i = 0; i < static_cast<std::size_t>(kBar); ++i)
            if (std::fabs(counted[i]) > 0.05f && (onsets.empty() || i > onsets.back() + 4000))
                onsets.push_back(i);
        REQUIRE(onsets.size() == 4);
        for (std::size_t b = 0; b < 4; ++b)  // (a click starts at phase 0: its second sample)
            CHECK(onsets[b] - b * 24000 <= 2);
        float accent = 0, other = 0;
        for (std::size_t i = 0; i < 1920; ++i) {
            accent = std::max(accent, std::fabs(counted[i]));
            other = std::max(other, std::fabs(counted[24000 + i]));
        }
        CHECK(accent > other);
        for (std::size_t i = 74000; i < static_cast<std::size_t>(kBar); ++i)
            REQUIRE(counted[i] == 0.0f);
        // Then the session plays exactly as it does without a count, from frame 0.
        CHECK(maxDiff(counted, kBar, reference, kTotal - kBar) == 0.0);
        CHECK(take.startSample == 0);
        CHECK(take.frames == kCycles * kBlock - kBar);
    }
}

TEST_CASE("the metronome clicks every beat in the live output, accented on the bar" *
          doctest::description("rt")) {
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        INFO("anticipative " << options.anticipative);
        const model::Session s = model::Session::create(model::Project::linear());  // 120 BPM, 4/4
        auto [rtPool, media, backend, engine] = ManualRig(
            options, {.sampleRate = 48000, .blockSize = 128}, {.captureFrames = 48000 * 2});
        REQUIRE(engine.load(s));
        engine.setMetronome(true, 0.0);
        engine.play();
        runCycles(engine, backend, options, 48000 * 2 / 128, 128);
        engine.stop();
        const auto& l = backend.capture().channels[0];
        const auto& r = backend.capture().channels[1];
        REQUIRE(l.size() >= 96000);
        // Find the clicks: the first sample louder than 0.05 after silence.
        std::vector<std::size_t> onsets;
        for (std::size_t i = 0; i < 96000; ++i)
            if (std::fabs(l[i]) > 0.05f && (onsets.empty() || i > onsets.back() + 4000))
                onsets.push_back(i);
        REQUIRE(onsets.size() == 4);  // beats 1-4 of bar 1 in two seconds
        for (std::size_t b = 1; b < onsets.size(); ++b)
            CHECK(static_cast<double>(onsets[b] - onsets[b - 1]) ==
                  doctest::Approx(24000).epsilon(0.002));
        auto peak = [&](std::size_t from) {
            float p = 0;
            for (std::size_t i = from; i < from + 1920 && i < l.size(); ++i)
                p = std::max(p, std::fabs(l[i]));
            return p;
        };
        CHECK(peak(onsets[0]) > 0.9f);  // the bar's first beat
        CHECK(peak(onsets[1]) < 0.7f);  // the others, softer
        CHECK(peak(onsets[1]) > 0.4f);
        CHECK(std::fabs(l[onsets[1] + 6000]) == 0.0f);    // silence between clicks
        CHECK(l[onsets[2] + 100] == r[onsets[2] + 100]);  // centred
    }
    // A two-beat loop, at unity and under a master playrate: every pass
    // clicks both beats, the bar's first, at the loop start, after each wrap too.
    for (const double rate : {1.0, 1.25})
        for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
            INFO("loop, rate " << rate << ", anticipative " << options.anticipative);
            model::EditTxn t(model::Session::create(model::Project::linear()), 1);
            auto project = t.project();
            project.playrate = {rate, false};
            t.setProject(project);
            const model::Session s = t.commit().value();
            auto [rtPool, media, backend, engine] = ManualRig(
                options, {.sampleRate = 48000, .blockSize = 128}, {.captureFrames = 48000 * 2});
            REQUIRE(engine.load(s));
            REQUIRE(engine.awaitPlan());
            engine.setMetronome(true, 0.0);
            engine.setLoop(0.0, 1.0, true);  // beats 1 and 2 of bar 1
            engine.play();
            runCycles(engine, backend, options, 48000 * 2 / 128, 128);
            engine.stop();
            const auto& l = backend.capture().channels[0];
            REQUIRE(l.size() >= 96000);
            std::vector<std::size_t> onsets;
            for (std::size_t i = 0; i < 96000; ++i)
                if (std::fabs(l[i]) > 0.05f && (onsets.empty() || i > onsets.back() + 4000))
                    onsets.push_back(i);
            const double beat = 24000.0 / rate;  // device frames
            // Two seconds: 4 beats at unity, 5 at 1.25 (0, 19200, ... 76800).
            REQUIRE(onsets.size() ==
                    static_cast<std::size_t>(std::floor(96000.0 / beat - 1e-9)) + 1);
            for (std::size_t b = 0; b < onsets.size(); ++b) {
                INFO("beat " << b);
                CHECK(std::fabs(double(onsets[b]) - double(b) * beat) <= 2.0);
                float p = 0;
                for (std::size_t i = onsets[b]; i < onsets[b] + 1920; ++i)
                    p = std::max(p, std::fabs(l[i]));
                if (b % 2 == 0)
                    CHECK(p > 0.9f);  // the loop start: the bar's first beat
                else
                    CHECK(p < 0.7f);
            }
        }
}

TEST_CASE("the clicks and an audition go where the main master plays" *
          doctest::description("rt")) {
    constexpr std::int64_t kCycles = 40, kBlock = 128;  // a click at 0, the first beat
    // The device has four outputs.
    struct Case {
        const char* name;
        std::optional<std::vector<int>> master;
        std::vector<int> heard;  // 0-based
    };
    const std::vector<int> none;
    const Case cases[] = {{"its default", std::nullopt, {0, 1}},
                          {"3 and 4", {{3, 4}}, {2, 3}},
                          {"4 and 1", {{4, 1}}, {3, 0}},
                          {"one alone", {{3}}, {2}},
                          {"none", none, {0, 1}},
                          {"some the device lacks", {{7, 8}}, {0, 1}},
                          {"one the device lacks", {{4, 5}}, {3}}};
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}})
        for (const Case& c : cases)
            for (const bool counting : {false, true}) {
                CAPTURE(options.anticipative);
                CAPTURE(c.name);
                CAPTURE(counting);
                model::EditTxn t(model::Session::create(model::Project::linear()), 1);
                t.modify<model::Track>(kMaster, [&](model::Track& m) { m.hwOutput = c.master; });
                const model::Session session = t.commit().value();
                const auto play = [&](bool click, bool audition) {
                    auto [pool, media, backend, engine] =
                        ManualRig(options, {.sampleRate = 48000, .blockSize = kBlock, .outputs = 4},
                                  {.captureFrames = kCycles * kBlock});
                    REQUIRE(engine.load(session));
                    engine.setMetronome(click && !counting, 0.0);
                    if (audition) {
                        auto voice = std::make_shared<AuditionVoice>();
                        voice->left.assign(1000, 0.5f);
                        voice->right.assign(1000, 0.25f);
                        CHECK(engine.audition(voice) != 0);
                    }
                    if (click && counting)
                        engine.playCountIn(96000, 24000, 4);
                    else if (click)
                        engine.play();
                    if (click)
                        runCycles(engine, backend, options, kCycles, kBlock);
                    else
                        backend.run(kCycles);
                    engine.stop();
                    return backend.capture().channels;
                };
                const auto clicks = play(true, false), sound = play(false, true);
                REQUIRE(clicks.size() == 4);
                for (int out = 0; out < 4; ++out) {
                    CAPTURE(out);
                    const auto at = static_cast<std::size_t>(out);
                    const auto side = std::ranges::find(c.heard, out) - c.heard.begin();
                    const bool hears = side < std::ssize(c.heard);
                    const double peak = peakOf(clicks[at], 0, clicks[at].size());
                    CHECK((peak > 0.9) == hears);
                    CHECK((peak == 0) == !hears);
                    const bool alone = c.master && c.master->size() == 1;  // both sides, halved
                    const float level = alone ? 0.375f : side == 0 ? 0.5f : 0.25f;
                    CHECK(sound[at][500] == (hears ? level : 0.0f));
                }
            }
}

TEST_CASE("the metronome and the count-in click with the song where it waits for a late effect" *
          doctest::description("rt")) {
    constexpr std::int64_t kFrames = 48000 * 7 / 2;
    // From between two beats into a loop of two, which ends in a click's sound, also where another
    // loop takes over just as it goes back; or a count and beat 1, also where the count's last
    // click is heard only after the song has begun to play. The last loop is shorter than the wait.
    enum class Way { Loop, LoopChanged, Count, LongWait, ShortLoop };
    for (const Way way : {Way::Loop, Way::LoopChanged, Way::Count, Way::LongWait, Way::ShortLoop})
        for (const double rate : {1.0, 1.25})
            for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
                if (way == Way::LoopChanged && rate != 1) continue;  // it relocates
                CAPTURE(int(way));
                CAPTURE(rate);
                CAPTURE(options.anticipative);
                const int effects = way == Way::LongWait || way == Way::ShortLoop ? 20 : 1;
                const int wait = 64 * effects;
                const auto clicks = [&](bool late) {
                    model::EditTxn t(model::Session::create(model::Project::linear()), 1);
                    auto project = t.project();
                    project.playrate = {rate, false};
                    t.setProject(project);
                    const Id track = engine_fixture::addChannel(t);
                    for (int i = 0; i < effects; ++i)
                        engine_fixture::addFx(
                            t, track, engine_fixture::fxOf("com.suppleaudio.test.gain", late));
                    const model::Session s = t.commit().value();
                    auto [rtPool, media, backend, engine] =
                        ManualRig(options, {.sampleRate = 48000, .blockSize = 128},
                                  {.captureFrames = kFrames + 128});
                    REQUIRE(engine.load(s));
                    REQUIRE(engine.awaitPlan());
                    CHECK(engine.outputLatency() == (late ? wait : 0));
                    engine.setMetronome(true, 0.0);
                    std::int64_t cycles = kFrames / 128 + 1;
                    if (way == Way::Count) {
                        engine.playCountIn(48000, 24000, 4);
                    } else if (way == Way::LongWait) {  // longer than a beat
                        engine.playCountIn(4000, 1000, 4);
                    } else if (way == Way::ShortLoop) {  // around beat 1
                        engine.setLoop(23900.0 / 48000, 24500.0 / 48000, true);
                        engine.seek(0.3);
                        engine.play();
                    } else {
                        const bool changes = way == Way::LoopChanged;
                        engine.setLoop(0.0, changes ? 48064.0 / 48000 : 1.01, true);
                        engine.seek(0.3);
                        engine.play();
                        if (changes) {  // the click of beat 3 waits by 64 frames, too
                            constexpr std::int64_t kWrap = (48064 - 14400) / 128;
                            runCycles(engine, backend, options, kWrap, 128);
                            engine.setLoop(0.25, 1.5, true);
                            cycles -= kWrap;
                        }
                    }
                    runCycles(engine, backend, options, cycles, 128);
                    engine.stop();
                    return backend.capture().channels[0];
                };
                const auto plain = clicks(false), waiting = clicks(true);
                CHECK(std::ranges::count_if(plain, [](float x) { return std::fabs(x) > .5f; }) > 9);
                CHECK(maxDiff(waiting, wait, plain, kFrames - wait) == 0.0);
            }
}

TEST_CASE("a pause just as a loop goes round resumes at the loop's start" *
          doctest::description("rt")) {
    for (const bool monitored : {false, true}) {
        for (const EngineOptions& options : kBothExecutors) {
            CAPTURE(monitored);
            CAPTURE(options.anticipative);
            CAPTURE(options.workers);
            auto [pool, media, backend, engine] =
                ManualRig(options, {.sampleRate = 48000, .blockSize = 256, .inputs = 2});
            REQUIRE(engine.load(monitored ? frontierSession() : synthSession()));
            constexpr std::int64_t kEnd = 32 * 256;
            engine.setLoop(0.0, double(kEnd) / 48000, true);
            engine.play();
            runFrames(engine, backend, options, kEnd, 256);
            CHECK(engine.transport().sample == 0);
            engine.pause();
            backend.run(2);
            engine.play();
            runFrames(engine, backend, options, 3 * 256, 256);
            CHECK(engine.transport().sample == 3 * 256);
        }
    }
}

TEST_CASE("a loop shorter than a render block still lets the renderer get its lead" *
          doctest::description("rt")) {
    // No chunk crosses a loop wrap, so with a 300-frame loop every chunk
    // holds at most 300 frames: rings counted in whole render blocks fill
    // before the renderer is its render-ahead time ahead. The renderer stops
    // by itself either way; the check is why it stopped.
    auto [pool, media, backend, engine] =
        ManualRig({.workers = 1}, {.sampleRate = 48000, .blockSize = 256, .inputs = 2});
    std::vector<const detail::ChunkRing*> rings;
    SUBCASE("frontier rings, into the live master") {
        REQUIRE(engine.load(frontierSession()));
        const auto& plan = EngineTestAccess::latestPlan(engine);
        REQUIRE(plan.frontierRings.size() == 2);
        for (const auto& ring : plan.frontierRings) rings.push_back(ring.get());
    }
    SUBCASE("the record ring of a recorded master the renderer runs") {
        model::EditTxn t(synthSession(-12.0, nullptr, 2), 2);
        t.modify<model::Track>(kMaster, [](auto& m) { m.record.armed = true; });
        REQUIRE(engine.load(t.commit().value()));
        const auto& plan = EngineTestAccess::latestPlan(engine);
        REQUIRE_FALSE(plan.split);
        REQUIRE(plan.recordRings.size() == 1);
        rings.push_back(plan.recordRings[0].get());
    }
    engine.setLoop(0.0, 300.0 / 48000.0, true);
    engine.play();
    runAhead(engine, backend, 64, 256);
    const auto full = [&] {
        for (const auto* ring : rings)
            if (ring->write.load() - ring->read.load() == ring->chunks.size()) return true;
        return false;
    };
    const auto ahead = [&] {
        return EngineTestAccess::lead(engine) >= EngineTestAccess::aheadFrames(engine);
    };
    // Nothing consumes from here on: the lead only grows, a full ring stays
    // full, and the renderer runs until one of the two. The wait is on that
    // state; its deadline only reports a hang and never decides the checks.
    const auto hang = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (!ahead() && !full()) {
        REQUIRE_MESSAGE(std::chrono::steady_clock::now() < hang,
                        "hung: in 60 s the renderer neither got its lead nor filled a ring");
        std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
    CHECK(ahead());
    CHECK_FALSE(full());
    CHECK(engine.anticipationMisses() == 0);
}

TEST_CASE("a loop too short for a render block in the rings still starts, as with room to spare" *
          doctest::description("rt")) {
    // With a 10 ms render-ahead time the rings hold 16 chunks. A 50-frame
    // loop fills them at 800 frames, short of the 1024-frame render block
    // a start's pre-roll waits for. The renderer then waits for room, and
    // the start must not wait for it.
    for (bool split : {false, true}) {
        CAPTURE(split);
        const auto session = split ? frontierSession() : synthSession(-12.0, nullptr, 2);
        const auto play = [&](double aheadMs, DummyBackend& backend) {
            auto pool = makePool();
            MediaCache media;
            Engine engine(pool, media, {.renderAheadMs = aheadMs, .workers = 1});
            REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 64, .inputs = 2}));
            REQUIRE(engine.load(session));
            REQUIRE(EngineTestAccess::latestPlan(engine).split == split);
            engine.setLoop(0.0, 50.0 / 48000.0, true);
            engine.play();
            // Each cycle waits on the renderer's state: its whole lead, or no
            // room left. The deadline only reports a hang.
            const auto hang = std::chrono::steady_clock::now() + std::chrono::seconds(60);
            for (int cycle = 0; cycle < 64; ++cycle) {
                while (EngineTestAccess::lead(engine) < EngineTestAccess::aheadFrames(engine) &&
                       !EngineTestAccess::rendererWaitsForRoom(engine)) {
                    REQUIRE_MESSAGE(std::chrono::steady_clock::now() < hang, "renderer hung");
                    std::this_thread::sleep_for(std::chrono::microseconds(100));
                }
                backend.run(1);
            }
            CHECK(engine.anticipationMisses() == 0);
            engine.stop();
        };
        DummyBackend roomy({.mode = DummyBackend::Mode::Manual, .captureFrames = 4096});
        play(200.0, roomy);
        DummyBackend tight({.mode = DummyBackend::Mode::Manual, .captureFrames = 4096});
        play(10.0, tight);
        const auto& reference = roomy.capture().channels[0];
        REQUIRE(std::any_of(reference.begin(), reference.end(), [](float v) { return v != 0; }));
        for (std::size_t c = 0; c < 2; ++c)
            CHECK((tight.capture().channels[c] == roomy.capture().channels[c]));
    }
}

TEST_CASE("a start with the renderer's rings full plays while the renderer looks again" *
          doctest::description("rt")) {
    // The pre-roll's way out with full rings read the renderer's wake flag,
    // which each renderer pass clears before it looks at the rings again:
    // a cycle then took one more pre-roll cycle (the test above, 17 of 40
    // runs). A held renderer clears it the same way and stays there. The
    // rings stay full, so the start plays.
    for (bool split : {false, true}) {
        CAPTURE(split);
        const auto session = split ? frontierSession() : synthSession(-12.0, nullptr, 2);
        auto [pool, media, backend, engine] =
            ManualRig({.renderAheadMs = 10.0, .workers = 1},
                      {.sampleRate = 48000, .blockSize = 32, .inputs = 2}, {.captureFrames = 32});
        REQUIRE(engine.load(session));
        REQUIRE(EngineTestAccess::latestPlan(engine).split == split);
        engine.setLoop(0.0, 50.0 / 48000.0, true);
        engine.play();
        // The deadline only reports a hang.
        const auto hang = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        while (!EngineTestAccess::rendererWaitsForRoom(engine)) {
            REQUIRE_MESSAGE(std::chrono::steady_clock::now() < hang, "renderer hung");
            std::this_thread::sleep_for(std::chrono::microseconds(100));
        }
        engine.holdRenderer(true);
        REQUIRE(engine.awaitRendererHeld());
        CHECK_FALSE(EngineTestAccess::rendererWaitsForRoom(engine));
        backend.run(1);
        CHECK(engine.transport().sample == 32);
        const auto& out = backend.capture().channels[0];
        CHECK(std::any_of(out.begin(), out.end(), [](float v) { return v != 0; }));
        CHECK(engine.anticipationMisses() == 0);
        engine.holdRenderer(false);
    }
}

TEST_CASE("a transport request a stalled device never acts on is reported, not taken as done") {
    // awaitTransport waits, bounded, for the renderer to act on the request;
    // a device that stopped calling back never lets it, so the wait ends at
    // its bound and says so (engine.transport, with a hint), and the callers
    // refuse with it (transport.*, recording from stop under a playrate)
    // rather than report a state the engine has not taken. The outcome does
    // not depend on how long the wait took: no callback ever comes.
    supple::engine::test::StalledBackend backend;
    auto pool = makePool();
    MediaCache media;
    Engine engine(pool, media, kInCallback);
    REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 128}));
    engine.play();
    const auto waited = engine.awaitTransport(0.05);
    REQUIRE_FALSE(waited);
    CHECK(waited.error().code == "engine.transport");
    CHECK(waited.error().hint.find("engine.status") != std::string::npos);
    // The request is still queued: the error says so, and the hint says not
    // to repeat it.
    CHECK(waited.error().message.find("stays queued") != std::string::npos);
    CHECK(waited.error().hint.find("still queued") != std::string::npos);
    engine.stop();
}

TEST_CASE("what the callback has played is read of one moment, also as an epoch begins") {
    // By turns epochs that have played far and ones that have just begun, whose song is
    // `epoch` seconds ahead of what they have played.
    constexpr std::int64_t kFar = std::int64_t{1} << 40, kChunk = 64;
    constexpr std::uint64_t kEpochs = 200000;
    auto pool = makePool();
    MediaCache media;
    Engine engine(pool, media, kInCallback);
    const auto ahead = [](std::uint64_t epoch) { return std::int64_t(epoch) * 48000; };
    std::atomic<std::uint64_t> latest{0};
    std::atomic<bool> done{false};
    std::thread callback([&] {
        for (std::uint64_t epoch = 1; epoch <= kEpochs; ++epoch) {
            for (std::int64_t k = 0; k < 4; ++k) {
                const std::int64_t stream = (epoch % 2 ? 0 : kFar) + k * kChunk;
                EngineTestAccess::publishPosition(engine, epoch, stream + ahead(epoch), stream);
            }
            latest.store(epoch);
        }
        done.store(true);
    });
    std::int64_t farthest = 0;
    int torn = 0;
    while (!done.load()) {
        // The next that has only begun, or this one.
        const std::uint64_t epoch = (latest.load() + 1) | 1;
        farthest = std::max(farthest, engine.playedStream(epoch));
        for (const std::uint64_t e : {epoch - 1, epoch})
            if (const auto heard = EngineTestAccess::heard(engine, e))
                torn += heard->second - heard->first != ahead(e);
    }
    callback.join();
    CHECK(torn == 0);
    CHECK(farthest < kFar);
}

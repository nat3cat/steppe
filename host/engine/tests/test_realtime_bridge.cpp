// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Bridged plug-ins in the engine.
#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <supple/base/main_thread_wake.h>
#include <supple/engine/realtime.h>
#include <supple/host/bridge.h>
#include <supple/host/bridge_live.h>
#include <supple/host/instance.h>
#include <supple/test/result.h>

#include "../../clap-host/tests/lifecycle_gate.h"
#include "bridge_patience.h"
#include "realtime_support.h"

using namespace supple;
using namespace supple::engine;

using model::Id;
using model::kMaster;

namespace {

using supple::engine::test::patient;

// N tracks, each a shared-bridge Test Gain; `edited`'s gain is -6, others 0.
model::Session sharedGains(int n, int edited) {
    model::EditTxn t(model::Session::create(model::Project::linear()), 1);
    for (int i = 0; i < n; ++i) {
        model::Track tr;
        tr.parent = kMaster;
        const Id track = t.create(tr);
        t.modify<model::Track>(kMaster, [&](model::Track& m) { m.children.push_back(track); });
        model::FxInstance gain;
        gain.plugin.id = "com.suppleaudio.test.gain";
        gain.isolation = model::Isolation::SharedBridge;
        gain.patch =
            json::parse(
                std::string(R"({"schema": "supple.test-gain-patch/1.0", "params": {"gain": )") +
                (i == edited ? "-6" : "0") + "}}")
                .value();
        const Id fx = t.create(gain);
        t.modify<model::Track>(track, [&](model::Track& x) { x.chain.push_back(fx); });
    }
    return t.commit().value();
}

}  // namespace

// Phase 4 acceptance (engine.md): a crashing plugin in dedicated isolation
// does not take down the engine; only its node goes silent.
TEST_CASE("isolation: the dry signal and its sibling survive a bridge crash" *
          doctest::description("rt")) {
    host::setBridgeExecutable(BRIDGE_PATH);
    model::EditTxn t(model::Session::create(model::Project::linear()), 1);
    Id crashFx;
    for (int k = 0; k < 2; ++k) {
        model::Track tr;
        tr.name = k ? "Isolated" : "Steady";
        tr.parent = kMaster;
        tr.pan = k ? 100.0 : -100.0;  // steady left, isolated right
        const Id track = t.create(tr);
        t.modify<model::Track>(kMaster, [&](model::Track& m) { m.children.push_back(track); });
        std::vector<const char*> chain = {"com.suppleaudio.test.sine"};
        if (k) chain.push_back("com.suppleaudio.test.crash");
        for (const char* plugin : chain) {
            model::FxInstance fx;
            fx.plugin.id = plugin;
            if (k) fx.isolation = model::Isolation::Dedicated;
            const Id f = t.create(fx);
            if (k) crashFx = f;  // last on the isolated track
            t.modify<model::Track>(track, [&](model::Track& x) { x.chain.push_back(f); });
        }
        model::MidiSource src;
        src.sequence.ppq = 960;
        src.sequence.length = 8 * 960;
        src.sequence.notes.push_back(
            {0, 8 * 960, 0, static_cast<std::uint8_t>(60 + 7 * k), 100, 0});
        const Id mi = t.create(src);
        model::Take take;
        take.source = mi;
        const Id tk = t.create(take);
        model::Item item;
        item.track = track;
        item.length = 8.0;
        item.takes = {tk};
        item.activeTake = tk;
        t.create(item);
    }
    const model::Session s = t.commit().value();

    auto [pool, media, backend, engine] =
        ManualRig({}, {.sampleRate = 48000, .blockSize = 256}, {.captureFrames = 96000});
    REQUIRE(engine.load(s));
    host::Instance* crash = pool.find(crashFx);
    REQUIRE(crash);
    CHECK(crash->isolated());
    engine.play();
    // Waits on state only: the renderer meets the crashed bridge's calls,
    // slow under a sanitizer on a loaded machine.
    runAheadOnState(engine, backend, 40, 256);  // 10240 frames: both tracks sound
    const auto& cap = backend.capture();
    auto peak = [&](int ch, std::size_t from, std::size_t to) {
        double m = 0;
        for (std::size_t i = from; i < to; ++i)
            m = std::max(m, std::fabs(double(cap.channels[static_cast<std::size_t>(ch)][i])));
        return m;
    };
    CHECK(peak(0, 5000, 10240) > 0.1);
    CHECK(peak(1, 5000, 10240) > 0.1);
    REQUIRE(crash->setParam(1, 1.0));            // crash in its next process()
    runAheadOnState(engine, backend, 200, 256);  // 51200 more frames
    CHECK(crash->failed());
    CHECK(pool.failed().size() == 1);
    // The crashed effect leaves its upstream sine audible, with the
    // same samples on both channels as an explicit bypass.
    model::EditTxn bypass(s, 2);
    for (const auto& fx : s.fx)
        bypass.modify<model::FxInstance>(fx.id, [&](auto& f) {
            f.isolation = model::Isolation::InProcess;
            f.bypass = fx.id == crashFx;
        });
    auto referencePool = makePool();
    const auto ref =
        requireValue(renderOffline(bypass.commit().value(), referencePool, {.endSeconds = 1.3}));
    REQUIRE(ref.audio.frames() >= 61440);
    for (int ch : {0, 1}) {
        CAPTURE(ch);
        CHECK(peak(ch, 50000, 61440) > 0.1);
        const auto c = static_cast<std::size_t>(ch);
        CHECK(std::equal(ref.audio.channels[c].begin() + 50000,
                         ref.audio.channels[c].begin() + 61440,
                         cap.channels[c].begin() + 50000 + engine.outputLatency()));
    }
    CHECK(engine.processErrors() == 0);
    engine.stop();
    CHECK(engine.lastStopOnAudioThread());
}

TEST_CASE("live bridged effects play in the callback as in-process ones do") {
    // ADR-0081: a bridged effect on a monitored track is processed by the
    // callback (or its live helpers) under the cycle's bridge deadline, with
    // the in-process output; it used to pass through with a warning.
    host::setBridgeExecutable(BRIDGE_PATH);
    auto monitored = [](model::Isolation isolation, Id& fxId) {
        auto base = monitoring(synthSession(0, "com.suppleaudio.test.gain"));
        model::EditTxn t(base, 2);
        for (const auto& fx : base.fx)
            if (fx.value->plugin.id == "com.suppleaudio.test.gain") {
                fxId = fx.id;
                t.modify<model::FxInstance>(fx.id, [&](auto& f) {
                    f.isolation = isolation;
                    f.patch = json::parse(R"({"schema":"supple.test-gain-patch/1.0",
                        "params":{"gain":-12,"latency":"short"}})")
                                  .value();
                });
            }
        return t.commit().value();
    };
    for (const EngineOptions& options :
         {patient(kInCallback), patient({.anticipative = false, .workers = 2}),
          patient({.workers = 0}), patient({.workers = 2})}) {
        auto run = [&](model::Isolation isolation, Id& fxId, InstancePool& pool,
                       std::uint64_t& late) {
            MediaCache media;
            DummyBackend backend(constantInput(1024));
            Engine engine(pool, media, options);
            REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 128, .inputs = 2}));
            // The live class's period is the device's, not the render block's:
            // 128 frames at 48 kHz, as a duration.
            CHECK(host::liveBridgePeriodNs() == 2666667);
            REQUIRE(engine.load(monitored(isolation, fxId)));
            if (options.anticipative) REQUIRE(engine.awaitPlan());
            backend.run(4);
            REQUIRE(pool.find(fxId));
            CHECK(pool.find(fxId)->processing());
            const auto warnings = engine.warnings();
            CHECK(std::none_of(warnings.begin(), warnings.end(), [&](const auto& w) {
                return w.find(fxId.str()) != std::string::npos;
            }));
            late = engine.bridgeLateCycles();
            engine.stop();
            return backend.capture();
        };
        Id localFx;
        auto localPool = makePool();
        std::uint64_t late = 0;
        const auto local = run(model::Isolation::InProcess, localFx, localPool, late);
        // -12 dB on the 0.5 / -0.25 input.
        CHECK(double(local.channels[0][300]) == doctest::Approx(.5 * 0.2511886).epsilon(1e-4));
        for (auto isolation : {model::Isolation::SharedBridge, model::Isolation::Dedicated}) {
            INFO("anticipative " << options.anticipative << ", workers " << options.workers
                                 << ", isolation " << static_cast<int>(isolation));
            Id fxId;
            auto pool = makePool();
            const auto bridged = run(isolation, fxId, pool, late);
            REQUIRE(pool.find(fxId)->isolated());
            CHECK(late == 0);
            CHECK(maxDiff(bridged.channels[0], 0, local.channels[0], 512) == 0);
            CHECK(maxDiff(bridged.channels[1], 0, local.channels[1], 512) == 0);
        }
    }
}

TEST_CASE("a bridged start answered after its live deadline is not taken for a refusal") {
    // A healthy bridge whose start missed the first cycle's deadline was
    // marked refused, so its stage passed audio through, unprocessed and
    // unreported, until another plan came. The gain's start waits on a gate
    // in shared memory that the test opens once that cycle is over.
    host::setBridgeExecutable(BRIDGE_PATH);
    std::optional<supple::test::LifecycleGate> gate(std::in_place,
                                                    supple::test::GatedCall::StartProcessing);
    REQUIRE(gate->mapped());
    auto base = monitoring(synthSession(0, "com.suppleaudio.test.gain"));
    model::EditTxn t(base, 2);
    Id fxId;
    for (const auto& fx : base.fx)
        if (fx.value->plugin.id == "com.suppleaudio.test.gain") {
            fxId = fx.id;
            t.modify<model::FxInstance>(fx.id, [&](auto& f) {
                f.isolation = model::Isolation::Dedicated;
                f.patch = json::parse(R"({"schema":"supple.test-gain-patch/1.0",
                    "params":{"gain":-12,"latency":"none"}})")
                              .value();
            });
        }
    const auto session = t.commit().value();
    // The product's live deadline, not patient(): the first cycle must pass
    // its deadline with the start unanswered. So any later cycle may be late
    // too on a loaded machine. A late block plays the stage's compensated dry
    // (here the input: no latency) and is counted in bridgeLateCycles(),
    // which bounds them here (CI 44147509934: the third cycle was late).
    // Until the bridge's answer to the start is seen, the stage passes audio
    // through and those cycles are not late (ADR-0101): on a slow runner the
    // answer came three cycles after the release (CI 45267253541), which
    // this case once counted as late.
    // A guard against a bridge that never answers: after the release, a
    // cycle still awaiting the start's answer sleeps 10 ms, so half of these
    // outlast the 7 s lifecycle deadline at which the engine fails it as hung
    // (ADR-0101); how fast cycles spin decides nothing.
    constexpr int kCycles = 2048;
    auto [pool, media, backend, engine] =
        ManualRig(kInCallback, {.sampleRate = 48000, .blockSize = 128, .inputs = 2},
                  constantInput(kCycles * 128));
    REQUIRE(engine.load(session));
    gate->hide();              // the bridge has it; nothing else made later
    backend.run(1);            // the start is held past this cycle's deadline
    REQUIRE(gate->entered());  // the bridge is in the plug-in's start
    const auto& out = backend.capture().channels[0];
    CHECK(double(out[0]) == 0.5);  // not started yet: passed through, as a refused one is
    const auto lateBefore = engine.bridgeLateCycles();
    const double processed = .5 * 0.2511886;  // -12 dB on the 0.5 input
    const auto at = [&](int cycle) {
        return double(out[static_cast<std::size_t>(cycle) * 128 + 64]);
    };
    // The 10 ms ramp back to the wet level after a late block's dry.
    const auto ramping = [&](int cycle) { return at(cycle) > processed && at(cycle) < 0.5; };
    host::Instance* instance = pool.find(fxId);
    REQUIRE(instance);
    // The start held over three more cycles, as a slow runner's answer came
    // (CI 45267253541): each passes audio through and only looks for the
    // answer, so none is late (ADR-0101).
    constexpr int kHeld = 3;
    int cycle = 1, unprocessed = 0, starting = 0, ramped = 0;
    for (; cycle <= kHeld; ++cycle) {
        backend.run(1);  // on this thread: the instance is read after it
        CHECK(at(cycle) == 0.5);
        CHECK(instance->startUnanswered());
        ++starting;
    }
    CHECK(engine.bridgeLateCycles() == lateBefore);
    gate->release();
    REQUIRE(gate->wentOn());
    // Each cycle after those until one is processed: passed through while
    // the bridge's answer is still unseen (not late; the bridge is given
    // time), or its compensated dry, the input, otherwise (a late cycle), or
    // ramping back from that, never anything else.
    for (; cycle < kCycles / 2 && !instance->failed(); ++cycle) {
        backend.run(1);  // on this thread: the instance is read after it
        if (at(cycle) == doctest::Approx(processed).epsilon(1e-4)) break;
        CHECK((at(cycle) == 0.5 || ramping(cycle)));
        if (ramping(cycle)) {
            ++ramped;
        } else if (instance->startUnanswered()) {
            ++starting;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        } else {
            ++unprocessed;
        }
    }
    MESSAGE(starting << " cycles passed through awaiting the start's answer");
    REQUIRE_FALSE(instance->failed());
    REQUIRE_MESSAGE(cycle < kCycles / 2, "the started bridge never processed a block");
    // Once started, a cycle is processed or, late, its compensated dry (or
    // the ramp back from it): never silent.
    for (int more = 0; more < 16; ++more) {
        backend.run(1);
        ++cycle;
        if (at(cycle) == doctest::Approx(processed).epsilon(1e-4)) continue;
        CHECK((at(cycle) == 0.5 || ramping(cycle)));
        ++(ramping(cycle) ? ramped : unprocessed);
    }
    // Every other cycle that was not processed was a late one, or one of the
    // (at most four 128-frame) blocks of the 10 ms ramp after one.
    const auto late = static_cast<int>(engine.bridgeLateCycles() - lateBefore);
    CHECK(unprocessed <= late);
    CHECK(ramped <= 4 * late);
    CHECK_FALSE(instance->failed());
    CHECK(instance->processing());
    CHECK(engine.processErrors() == 0);
    engine.stop();
    gate.reset();
}

TEST_CASE("a bridged start held over many cycles is not failed, and they are not late") {
    // ADR-0101: the gain's start waits at a gate the test holds over 200
    // cycles (each at least its period under the old rule, so more than its
    // 50 ms of late calls). Only the first cycle, which posted the start,
    // waited; the others looked for the answer, so they were not late, and
    // the instance was not failed. Released, it starts and processes.
    host::setBridgeExecutable(BRIDGE_PATH);
    std::optional<supple::test::LifecycleGate> gate(std::in_place,
                                                    supple::test::GatedCall::StartProcessing);
    REQUIRE(gate->mapped());
    auto base = monitoring(synthSession(0, "com.suppleaudio.test.gain"));
    model::EditTxn t(base, 2);
    Id fxId;
    for (const auto& fx : base.fx)
        if (fx.value->plugin.id == "com.suppleaudio.test.gain") {
            fxId = fx.id;
            t.modify<model::FxInstance>(fx.id, [&](auto& f) {
                f.isolation = model::Isolation::Dedicated;
                f.patch = json::parse(R"({"schema":"supple.test-gain-patch/1.0",
                    "params":{"gain":-12,"latency":"none"}})")
                              .value();
            });
        }
    const auto session = t.commit().value();
    constexpr int kHeld = 200;
    auto [pool, media, backend, engine] =
        ManualRig(kInCallback, {.sampleRate = 48000, .blockSize = 128, .inputs = 2},
                  constantInput((kHeld + 4096) * 128));
    REQUIRE(engine.load(session));
    gate->hide();
    backend.run(1);  // posts the start, held past this cycle's deadline
    REQUIRE(gate->entered());
    const auto lateFirst = engine.bridgeLateCycles();
    CHECK(lateFirst <= 1);
    host::Instance* instance = pool.find(fxId);
    REQUIRE(instance);
    backend.run(kHeld);
    CHECK(engine.bridgeLateCycles() == lateFirst);  // looked at, never waited for
    CHECK_FALSE(instance->failed());
    CHECK_FALSE(instance->processing());
    const auto& out = backend.capture().channels[0];
    for (int cycle = 1; cycle <= kHeld; ++cycle)  // passed through meanwhile
        CHECK(double(out[static_cast<std::size_t>(cycle) * 128 + 64]) == 0.5);
    gate->release();
    REQUIRE(gate->wentOn());
    // Its answer follows the plug-in's start: the engine's outcome, started
    // or failed, ends the wait (the room only guards a bridge that died).
    int more = 0;
    while (!instance->processing() && !instance->failed()) {
        REQUIRE(more < 4000);
        backend.run(1);
        ++more;
        if (!instance->processing()) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK_FALSE(instance->failed());
    REQUIRE(instance->processing());
    backend.run(4);
    const double processed = .5 * 0.2511886;  // -12 dB on the 0.5 input
    const auto last = static_cast<std::size_t>(kHeld + 1 + more + 3) * 128 + 64;
    // Or a late block's compensated dry (the input), or the ramp back from it.
    CHECK((double(out[last]) == doctest::Approx(processed).epsilon(1e-4) ||
           (double(out[last]) > processed && double(out[last]) <= 0.5)));
    CHECK(engine.processErrors() == 0);
    engine.stop();
    gate.reset();
}

TEST_CASE("a bridged start never answered fails as hung at the lifecycle deadline") {
    // ADR-0101: with a 1 ms bridge deadline the lifecycle deadline is 2002 ms.
    // The gain's start is held at the gate until then: the instance fails as
    // hung, its stage having passed audio through, and none of the cycles
    // after the first was late.
    host::setBridgeExecutable(BRIDGE_PATH);
    const supple::engine::test::BridgeDeadline deadline(1);
    std::optional<supple::test::LifecycleGate> gate(std::in_place,
                                                    supple::test::GatedCall::StartProcessing);
    REQUIRE(gate->mapped());
    auto base = monitoring(synthSession(0, "com.suppleaudio.test.gain"));
    model::EditTxn t(base, 2);
    Id fxId;
    for (const auto& fx : base.fx)
        if (fx.value->plugin.id == "com.suppleaudio.test.gain") {
            fxId = fx.id;
            t.modify<model::FxInstance>(
                fx.id, [&](auto& f) { f.isolation = model::Isolation::Dedicated; });
        }
    const auto session = t.commit().value();
    auto [pool, media, backend, engine] =
        ManualRig(kInCallback, {.sampleRate = 48000, .blockSize = 128, .inputs = 2},
                  constantInput(128 * 1024));
    REQUIRE(engine.load(session));
    gate->hide();
    backend.run(1);
    REQUIRE(gate->entered());
    const auto lateFirst = engine.bridgeLateCycles();
    host::Instance* instance = pool.find(fxId);
    REQUIRE(instance);
    // Cycles 10 ms apart until it fails: about 200 (the room guards a hang).
    int cycles = 0;
    while (!instance->failed()) {
        REQUIRE(cycles < 6000);
        backend.run(1);
        ++cycles;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(instance->failure().find("stopped responding") != std::string::npos);
    CHECK(engine.bridgeLateCycles() == lateFirst);
    engine.service();
    const auto failed = pool.failedErrors();
    CHECK(
        std::any_of(failed.begin(), failed.end(), [&](const auto& f) { return f.first == fxId; }));
    engine.stop();
    gate.reset();
}

TEST_CASE("a cycle late before its bridged call is not blamed on the bridge") {
    // ADR-0081 diagnostics: an in-process stage spends 20 ms, so the bridged
    // gain after it is posted past the cycle's deadline. The overrun is the
    // in-process stage's, not the bridge's wait.
    host::setBridgeExecutable(BRIDGE_PATH);
    auto base = monitoring(synthSession(0, "com.suppleaudio.test.crash"));
    model::EditTxn t(base, 2);
    Id live, crash;
    for (const auto& e : base.tracks)
        if (e.value->type == model::StripType::Channel) live = e.id;
    crash = base.tracks.find(live)->chain.back();
    model::FxInstance gain;
    gain.plugin.id = "com.suppleaudio.test.gain";
    gain.isolation = model::Isolation::Dedicated;
    gain.patch =
        json::parse(R"({"schema": "supple.test-gain-patch/1.0", "params": {"latency": "short"}})")
            .value();
    const Id gainId = t.create(gain);
    t.modify<model::Track>(live, [&](auto& tr) { tr.chain.push_back(gainId); });
    const auto session = t.commit().value();
    constexpr std::uint32_t kBlock = 128;
    // Cycles of room for the gain's start, 10 ms apart (as the hung case).
    constexpr int kStartRoom = 16'000;
    auto [pool, media, backend, engine] =
        ManualRig(kInCallback, {.sampleRate = 48000, .blockSize = kBlock, .inputs = 2},
                  constantInput((kStartRoom + 16) * kBlock));
    REQUIRE(engine.load(session));
    engine.play();
    backend.run(2);
    REQUIRE(pool.find(gainId));
    REQUIRE(pool.find(gainId)->isolated());
    REQUIRE(pool.find(crash));
    REQUIRE_FALSE(pool.find(crash)->isolated());
    // Until the gain has started: a start the live deadline passed is
    // answered on a later cycle, and until then no process call is posted,
    // so nothing could be blamed (ADR-0101; Windows CI 45186989443 measured
    // the two cycles below before it had started).
    for (int cycles = 0; !pool.find(gainId)->processing(); ++cycles) {
        REQUIRE_MESSAGE(cycles < kStartRoom, "the gain's start was never answered");
        REQUIRE_FALSE(pool.find(gainId)->failed());
        backend.run(1);
        if (!pool.find(gainId)->processing())
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    const auto before = engine.bridgeOverruns();
    const auto lateBefore = engine.bridgeLateCycles();
    REQUIRE(pool.find(crash)->setParam(1, 3));  // 20 ms in every block from now
    backend.run(2);
    const auto after = engine.bridgeOverruns();
    // Whether the gain's answer is also late is the runner's timing: posted
    // past the deadline, a fast bridge can still answer before the cycle
    // looks (native CI saw 0 late). The blame below holds either way.
    (void)lateBefore;
    CHECK(after.notWaiting - before.notWaiting >= 1);
    CHECK(after.lateWait == before.lateWait);
    CHECK(after.slowBridge == before.slowBridge);
}

TEST_CASE("a hung bridged plug-in on a live track fails within the bound; the rest plays") {
    // ADR-0081: each callback waits for it only until the cycle's bridge
    // deadline, its stage playing its compensated dry; after 50 ms of late
    // cycles it fails (the failed node of ADR-0013) and the session plays on,
    // unchanged. The hung track is hard left, the other hard right, so each
    // can be checked against an explicit bypass.
    host::setBridgeExecutable(BRIDGE_PATH);
    auto build = [](bool hung) {
        auto base = monitoring(synthSession(0, "com.suppleaudio.test.crash", 2));
        model::EditTxn t(base, 2);
        Id live;  // the monitored track: the last channel
        for (const auto& e : base.tracks)
            if (e.value->type == model::StripType::Channel) live = e.id;
        for (const Id track : base.tracks.find(kMaster)->children)
            t.modify<model::Track>(
                track, [&](model::Track& x) { x.pan = track == live ? -100.0 : 100.0; });
        const Id crash = base.tracks.find(live)->chain.back();
        if (hung)
            t.modify<model::FxInstance>(
                crash, [&](auto& f) { f.isolation = model::Isolation::Dedicated; });
        else
            t.modify<model::FxInstance>(crash, [](auto& f) { f.bypass = true; });
        return std::pair(t.commit().value(), crash);
    };
    constexpr std::uint32_t kBlock = 128;
    constexpr int kCycles = 200;  // 533 ms, from its start
    // Cycles of room before it starts, 10 ms apart: more than the lifecycle
    // deadline (152 s with the tests' bridge deadline), so the engine's
    // outcome, started or failed, ends the wait, not the room.
    constexpr int kStartRoom = 16'000;
    Engine::BridgeOverruns overruns;
    host::BridgeTiming::Calls liveCalls;
    // The cycles until the hung plug-in had started, and the late cycles by
    // then. Its start is asked in the callback with the live deadline; a
    // loaded machine can answer it cycles later, and until then each cycle
    // looks for the answer without waiting, so only the first is late
    // (ADR-0101; CI 44201655657 and the Windows runs on 4809de6c). The cycle
    // that finds the answer also asks its first process() with the live
    // deadline (startFree runs before the plan), which a loaded machine can
    // answer late too (ADR-0081; CI 45330926905): one more late cycle.
    int started = 0;
    std::uint64_t lateWhileStarting = 0, lateBeforeHang = 0;
    auto run = [&](bool hung, InstancePool& pool, Engine*& out, std::uint64_t& late) {
        host::resetBridgeTiming();
        MediaCache media;
        DummyBackend backend(constantInput((kStartRoom + kCycles) * kBlock + 1024));
        Engine engine(pool, media, kInCallback);
        REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = kBlock, .inputs = 2}));
        const auto [session, crash] = build(hung);
        REQUIRE(engine.load(session));
        engine.play();
        if (hung) {
            // It plays once started; from the next block it hangs in process().
            REQUIRE(pool.find(crash));
            while (!pool.find(crash)->processing() && !pool.find(crash)->failed()) {
                REQUIRE(started < kStartRoom);
                backend.run(1);
                ++started;
                if (!pool.find(crash)->processing()) {
                    lateWhileStarting = engine.bridgeLateCycles();
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
            }
            // The longest live wait, against the deadline (the larger of the
            // period, 2.67 ms, and 2 ms): a wait past it says the platform's
            // timed wait overshoots (Windows' millisecond timer).
            REQUIRE_MESSAGE(pool.find(crash)->processing(),
                            "its start was never answered: "
                                << started << " cycles, " << engine.bridgeLateCycles()
                                << " late, longest live wait "
                                << host::bridgeTiming().live.waitMaxNs << " ns, failed: "
                                << (pool.find(crash)->failed() ? pool.find(crash)->failure()
                                                               : std::string("no")));
            lateBeforeHang = engine.bridgeLateCycles();
            CHECK(lateWhileStarting <= 1);  // its start's first ask's cycle at most
            CHECK(lateBeforeHang - lateWhileStarting <= 1);  // and its first process()
            REQUIRE(pool.find(crash)->setParam(1, 2));
            backend.run(kCycles);
        } else {
            backend.run(started + kCycles);
        }
        engine.service();
        CHECK(engine.processErrors() == 0);
        late = engine.bridgeLateCycles();
        overruns = engine.bridgeOverruns();
        liveCalls = host::bridgeTiming().live;
        out = nullptr;
        engine.stop();
        return backend.capture();
    };
    Engine* none = nullptr;
    std::uint64_t late = 0, referenceLate = 0;
    auto pool = makePool();
    const auto played = run(true, pool, none, late);
    // ADR-0081 diagnostics: each late cycle waited to its deadline (at least
    // its period), so it ran over for that reason, and the calls say so.
    CHECK(overruns.lateWait >= 1);
    CHECK(overruns.lateWait <= late);
    CHECK(liveCalls.late + liveCalls.lateSettles >= late);
    CHECK(liveCalls.waitMaxNs >= 2'000'000);  // the deadline: at least 2 ms
    MESSAGE("longest live wait " << liveCalls.waitMaxNs << " ns over " << late
                                 << " late cycles (deadline 2.67 ms)");
    const Id crash = build(true).second;
    REQUIRE(pool.find(crash));
    CHECK(pool.find(crash)->failed());
    CHECK(pool.find(crash)->failure().find("stopped responding") != std::string::npos);
    const auto failed = pool.failedErrors();
    CHECK(
        std::any_of(failed.begin(), failed.end(), [&](const auto& f) { return f.first == crash; }));
    // Late until it failed, 50 ms after its first late cycle by the clock. How
    // many cycles that is depends on the machine (a slow one runs fewer, each
    // longer than its period), so only what the deadline guarantees is
    // checked: each late cycle waited at least its period, so no more than
    // 50 ms of periods, and the two cycles at its ends, were late.
    CHECK(late - lateBeforeHang >= 1);
    CHECK(late - lateBeforeHang <= 50 * 48000 / 1000 / kBlock + 2);
    CHECK(late < static_cast<std::uint64_t>(kCycles));
    // From the first hung block through failure, the effect plays dry
    // and the sibling continues untouched.
    auto referencePool = makePool();
    const auto reference = run(false, referencePool, none, referenceLate);
    CHECK(referenceLate == 0);
    const auto from = static_cast<std::ptrdiff_t>(started) * kBlock;
    const auto end = from + kCycles * kBlock;
    REQUIRE(played.frames() >= end);
    REQUIRE(reference.frames() >= end);
    for (std::size_t ch = 0; ch < 2; ++ch) {
        CAPTURE(ch);
        const auto first = reference.channels[ch].begin();
        CHECK(std::any_of(first + from, first + end, [](float x) { return std::fabs(x) > 0.01f; }));
        CHECK(std::equal(first + from, first + end, played.channels[ch].begin() + from));
    }
}

TEST_CASE("one bridged FX's patch edit costs bridge requests independent of its bridge's size") {
    // Item D: an FX patch edit's reload cost grew about quadratically with
    // the instances sharing a bridge. Counted, not timed.
    host::setBridgeExecutable(BRIDGE_PATH);
    auto requestsFor = [](int n) {
        auto pool = makePool();
        MainThreadWake wake;  // as the app has: service() then polls nothing
        pool.setMainThreadWake(wake);
        MediaCache media;
        DummyBackend backend({.mode = DummyBackend::Mode::Manual});
        Engine engine(pool, media, {.anticipative = false, .workers = 0});
        REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 64}));
        REQUIRE(engine.load(sharedGains(n, -1)));
        backend.run(2);
        for (int i = 0; i < 3; ++i) engine.service();
        const auto before = host::bridgeRequests();
        REQUIRE(engine.load(sharedGains(n, 0)));
        backend.run(2);
        for (int i = 0; i < 3; ++i) engine.service();
        const auto used = host::bridgeRequests() - before;
        engine.stop();
        return used;
    };
    const auto small = requestsFor(4);
    const auto large = requestsFor(16);
    CAPTURE(small);
    CAPTURE(large);
    CHECK(large <= small + 4);  // not 4x as many instances, 4x (or 16x) the requests
}

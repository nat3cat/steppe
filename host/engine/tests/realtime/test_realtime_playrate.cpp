// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Real time equals offline when arming under a master playrate.
#include <doctest/doctest.h>

#include <atomic>

#include "engine_test_access.h"
#include "realtime/realtime_support.h"

// With another track already armed the live region exists, so a strip armed
// mid-note joins it (the live region's continuing adoption, adopt()). It continues exactly,
// at unity (also with a loop wrap between the edit and the handoff) and
// under a master playrate (also looping), with a handoff inside an
// odd-sized callback too: the same engine never armed plays the same, and
// nothing hangs.
TEST_CASE("arming beside an armed track mid-note: exact at unity and under a playrate" *
          doctest::description("rt")) {
    constexpr std::int64_t kEdit = 12800, kFrames = 96000;
    auto pool = makePool();
    const auto offline =
        renderOffline(twoKeysSession(false), pool, {.startSeconds = 0, .endSeconds = 2.5}).value();
    REQUIRE(offline.audio.channels[0].size() >= static_cast<std::size_t>(kFrames));
    struct Rate {
        double rate;
        bool preserve;
        bool envelope = false;  // a playrate envelope, 1 to 1.5
    };
    for (const Rate r :
         {Rate{1.0, false}, Rate{1.25, false}, Rate{1.25, true}, Rate{1.0, false, true}})
        for (const bool loop : {false, true})
            for (const std::uint32_t block : {256u, 37u})
                for (const EngineOptions& options : kBothExecutors) {
                    if (r.envelope && loop) continue;
                    const double rate = r.envelope ? 0.0 : r.rate;  // 0: the envelope
                    INFO("rate " << rate << ", preserve " << r.preserve << ", loop " << loop
                                 << ", block " << block << ", anticipative " << options.anticipative
                                 << ", workers " << options.workers);
                    // `arm`: arm Keys at kEdit; else the reference, never armed.
                    // `resets`: how often the Keys instrument was reset from the
                    // edit to the end.
                    std::uint32_t resets = 0;
                    auto run = [&](bool arm) {
                        auto rtPool = makePool();
                        MediaCache media;
                        DummyBackend backend(keyboard({}, kFrames + 4096));
                        Engine engine(rtPool, media, options);
                        REQUIRE(engine
                                    .start(backend, {.sampleRate = 48000,
                                                     .blockSize = block,
                                                     .midiInputs = true})
                                    .ok());
                        REQUIRE(engine.load(twoKeysSession(false, r.rate, r.preserve, r.envelope)));
                        REQUIRE(engine.awaitPlan());
                        // The loop wraps 2000 frames after the edit, before its handoff.
                        if (loop) engine.setLoop(0.0, double(kEdit + 2000) / 48000.0, true);
                        engine.play();
                        runFrames(engine, backend, options, kEdit, block);
                        if (loop && rate == 1.0 && options.anticipative) {
                            // A unity handoff is where the renderer is when it adopts
                            // the plan: rendered at least 4096 frames ahead of the
                            // playhead (under kEdit + block) at the edit, so past the
                            // wrap at kEdit + 2000, which the playhead has not reached.
                            REQUIRE(options.renderAheadMs * 48.0 >= 4096.0);
                            REQUIRE(engine.awaitRendered(4096));
                            REQUIRE((kEdit + block - 1) / block * block < kEdit + 2000);
                        }
                        host::Instance* const keys =
                            rtPool.find(keysInstrument(twoKeysSession(false)));
                        REQUIRE(keys);
                        const std::uint32_t resetsBefore = keys->resets();
                        if (arm)
                            REQUIRE(
                                engine.load(twoKeysSession(true, r.rate, r.preserve, r.envelope)));
                        runFrames(engine, backend, options, kFrames - kEdit, block);
                        engine.service();
                        resets = keys->resets() - resetsBefore;
                        CHECK(engine.processErrors() == 0);
                        engine.stop();
                        REQUIRE(engine.outputLatency() == 0);
                        return backend.capture().channels[0];
                    };
                    const auto reference = run(false);
                    const auto armed = run(true);
                    // An exact handoff continues the instrument: never reset.
                    CHECK(resets == 0);
                    // Arming changes nothing: the never-armed run of this engine.
                    CHECK(maxDiff(armed, 0, reference, static_cast<std::size_t>(kFrames)) == 0.0);
                    if (rate == 1.0) {
                        if (!loop)
                            CHECK(maxDiff(armed, 0, offline.audio.channels[0],
                                          static_cast<std::size_t>(kFrames)) == 0.0);
                    } else if (!loop && !r.envelope) {
                        // The note ends at 1 s of timeline, 38400 device frames
                        // at 1.25: silence after it.
                        double after = 0;
                        for (std::size_t i = 40000; i < static_cast<std::size_t>(kFrames); ++i)
                            after = std::max(after, std::fabs(double(armed[i])));
                        CHECK(after == 0.0);
                        double during = 0;
                        for (std::size_t i = 1000; i < 12000; ++i)
                            during = std::max(during, std::fabs(double(armed[i])));
                        CHECK(during > 0.05);
                    }
                }
}

// One change that both turns a playrate on (unity to 1.25) and arms a strip
// mid-note: the first rate plan counts its device frames on from the song
// position it takes over at, so the strip goes on in it, its instrument not
// reset. Nothing sounds after the note's end, also after a loop wrap.
TEST_CASE("turning a playrate on and arming in one change: the strip goes on, no note hangs" *
          doctest::description("rt")) {
    for (const bool loop : {false, true})
        for (const std::uint32_t block : {256u, 37u})
            for (const EngineOptions& options : kBothExecutors) {
                INFO("loop " << loop << ", block " << block << ", anticipative "
                             << options.anticipative << ", workers " << options.workers);
                // Looping: [0, 1.5 s) wraps at 72000 before the edit at 80000
                // (timeline 8000, mid-note); the note ends at timeline 48000,
                // under 1.25 by device 116000, and the next wrap comes after
                // 132000, when the note starts again.
                const std::int64_t edit = loop ? 80000 : 12800, frames = loop ? 150000 : 96000;
                auto pool = makePool();
                MediaCache media;
                DummyBackend backend(keyboard({}, frames + 4096));
                Engine engine(pool, media, options);
                REQUIRE(engine
                            .start(backend,
                                   {.sampleRate = 48000, .blockSize = block, .midiInputs = true})
                            .ok());
                REQUIRE(engine.load(twoKeysSession(false)));
                REQUIRE(engine.awaitPlan());
                if (loop) engine.setLoop(0.0, 1.5, true);
                engine.play();
                runFrames(engine, backend, options, edit, block);
                host::Instance* const keys = pool.find(keysInstrument(twoKeysSession(false)));
                REQUIRE(keys);
                const std::uint32_t resetsBefore = keys->resets();
                REQUIRE(engine.load(twoKeysSession(true, 1.25)));
                runFrames(engine, backend, options, frames - edit, block);
                engine.service();
                CHECK(keys->resets() == resetsBefore);
                CHECK(engine.effectivePlayrate() == doctest::Approx(1.25).epsilon(1e-3));
                CHECK(engine.processErrors() == 0);
                engine.stop();
                const auto& L = backend.capture().channels[0];
                REQUIRE(L.size() >= static_cast<std::size_t>(frames));
                const auto peak = [&](std::size_t from, std::size_t to) {
                    double x = 0;
                    for (std::size_t i = from; i < to; ++i)
                        x = std::max(x, std::fabs(double(L[i])));
                    return x;
                };
                CHECK(peak(1000, 12000) > 0.05);
                if (loop) {
                    CHECK(peak(118000, 132000) == 0.0);
                    CHECK(peak(136000, 146000) > 0.05);  // the next pass, the strip now live
                } else {
                    CHECK(peak(46000, 96000) == 0.0);
                }
            }
}

// Arming at the boundary where the playrate also changes (1 or 1.25 to 1.5):
// the strip continues from the renderer's old timeline into the new plan's,
// whose history up to the handoff is the old one's, and plays exactly as the
// never-armed run of the same engine. Both wait, before the edit, until the
// renderer is full, so the prepared boundary is the same in both runs.
TEST_CASE("arming while the playrate changes: exact" * doctest::description("rt")) {
    constexpr std::int64_t kEdit = 12800, kFrames = 96000;
    for (const double from : {1.0, 1.25})
        for (const bool preserve : {false, true})
            for (const std::uint32_t block : {256u, 37u})
                for (const EngineOptions& options : kBothExecutors) {
                    INFO("from " << from << ", preserve " << preserve << ", block " << block
                                 << ", anticipative " << options.anticipative << ", workers "
                                 << options.workers);
                    std::uint32_t resets = 0;
                    auto run = [&](bool arm) {
                        auto pool = makePool();
                        MediaCache media;
                        DummyBackend backend(keyboard({}, kFrames + 4096));
                        Engine engine(pool, media, options);
                        REQUIRE(engine
                                    .start(backend, {.sampleRate = 48000,
                                                     .blockSize = block,
                                                     .midiInputs = true})
                                    .ok());
                        REQUIRE(engine.load(twoKeysSession(false, from, preserve)));
                        REQUIRE(engine.awaitPlan());
                        engine.play();
                        runFrames(engine, backend, options, kEdit, block);
                        if (options.anticipative)
                            REQUIRE(engine.awaitRendered(std::numeric_limits<std::int64_t>::max()));
                        host::Instance* const keys =
                            pool.find(keysInstrument(twoKeysSession(false)));
                        REQUIRE(keys);
                        const std::uint32_t before = keys->resets();
                        REQUIRE(engine.load(twoKeysSession(arm, 1.5, preserve)));
                        runFrames(engine, backend, options, kFrames - kEdit, block);
                        engine.service();
                        resets = keys->resets() - before;
                        CHECK(engine.effectivePlayrate() == doctest::Approx(1.5).epsilon(1e-3));
                        CHECK(engine.processErrors() == 0);
                        engine.stop();
                        return backend.capture().channels[0];
                    };
                    const auto reference = run(false);
                    const auto armed = run(true);
                    CHECK(resets == 0);
                    CHECK(maxDiff(armed, 0, reference, static_cast<std::size_t>(kFrames)) == 0.0);
                    double during = 0;
                    for (std::size_t i = 1000; i < 12000; ++i)
                        during = std::max(during, std::fabs(double(armed[i])));
                    CHECK(during > 0.05);
                }
}

TEST_CASE("a playrate plan the engine refuses leaves what it says of the playing plan" *
          doctest::description("rt")) {
    auto [pool, media, backend, engine] =
        ManualRig(kInCallback, {.sampleRate = 48000, .blockSize = 256});
    const auto session =
        heldNoteSession(false, model::Monitor::Off, "com.suppleaudio.test.sine", 1.25);
    REQUIRE(engine.load(session));
    backend.run(4);
    EngineTestAccess::planQueueFull(engine, true);

    // The refused edit adds a latent plug-in and an output the device lacks.
    model::EditTxn t(session, session.version + 1);
    model::FxInstance delay;
    delay.plugin.id = "com.suppleaudio.test.gain";
    delay.patch = json::parse(R"({"schema":"supple.test-gain-patch/1.0",
                                  "params":{"latency":"short"}})")
                      .value();
    const Id fx = t.create(delay);
    for (const auto& e : session.tracks)
        if (e.value->name == "Keys")
            t.modify<model::Track>(e.id, [&](model::Track& x) { x.chain.push_back(fx); });
    t.modify<model::Track>(kMaster, [&](model::Track& m) { m.hwOutput = std::vector{8}; });
    const auto generation = engine.planGeneration();
    const auto latency = engine.outputLatency();
    const auto warnings = engine.warnings();
    const auto refused = engine.load(t.commit().value());
    REQUIRE_FALSE(refused);
    CHECK(refused.error().code == "playrate.busy");
    CHECK(engine.planGeneration() == generation);
    CHECK(engine.outputLatency() == latency);
    CHECK(engine.warnings() == warnings);

    // The engine names the plan that plays, so what only older plans used can go.
    CHECK(EngineTestAccess::exec(engine, Executor::Callback).plan_->generation ==
          engine.planGeneration());
    EngineTestAccess::planQueueFull(engine, false);
}

TEST_CASE("a seek under a playrate: the live tracks wait for the plan of their seek" *
          doctest::description("rt")) {
    // The device's cycles between the renderer getting there and the plan it hands over: the one
    // they have reads the song from the seek before.
    const model::Session base =
        heldNoteSession(true, model::Monitor::On, "com.suppleaudio.test.sine");
    model::EditTxn t(base, base.version + 1);
    auto project = t.project();
    project.playrate = {1.25, false};
    t.setProject(project);
    const model::Session session = t.commit().value();
    constexpr std::uint32_t kBlock = 64;
    // The renderer asks it until the engine is gone.
    struct Between {
        engine_fixture::ManualRig* rig = nullptr;
        std::int64_t played = -1;
        std::atomic<bool> armed{false};
        std::atomic<bool> done{false};
    } between;
    using PassStep = EngineTestAccess::PassStep;
    const auto listen = [&between](Engine& engine) {
        EngineTestAccess::whileItMoves(
            engine,
            [](void* context, PassStep at) {
                auto& b = *static_cast<Between*>(context);
                if (at != PassStep::Placing || !b.armed.load() || b.done.load()) return;
                b.rig->backend.run(3);
                b.played = EngineTestAccess::playedStream(b.rig->engine);
                b.done.store(true);
                b.done.notify_one();
            },
            nullptr, &between);
    };
    engine_fixture::ManualRig rig{EngineOptions{.workers = 0},
                                  {.sampleRate = 48000, .blockSize = kBlock, .midiInputs = true},
                                  keyboard({}, 48000),
                                  listen};
    between.rig = &rig;
    REQUIRE(rig.engine.load(session));
    REQUIRE(rig.engine.awaitPlan());
    rig.engine.seek(1.0);
    rig.engine.play();
    rig.backend.run(1);
    runFrames(rig.engine, rig.backend, EngineOptions{.workers = 0}, 6400, kBlock);
    between.armed.store(true);
    rig.engine.seek(0.25);
    between.done.wait(false);
    CHECK(between.played == 0);
    // It is played from there then.
    runFrames(rig.engine, rig.backend, EngineOptions{.workers = 0}, 6400, kBlock);
    const auto at = rig.engine.transport().seconds;
    CHECK(at > 0.25);
    CHECK(at < 0.5);
    CHECK(rig.engine.processErrors() == 0);
    rig.engine.stop();
}

TEST_CASE("a playrate that comes right after a seek plays from there" *
          doctest::description("rt")) {
    // A seek made while no plan has a playrate has no plan of its own. A renderer that sees it only
    // once the first plan with one is there must not wait for it.
    const model::Session session =
        heldNoteSession(true, model::Monitor::On, "com.suppleaudio.test.sine", 1.25);
    struct Held {
        std::atomic<bool> arrived{false}, goes{false};
        void release() {
            goes.store(true);
            goes.notify_all();
        }
    } held;
    using PassStep = EngineTestAccess::PassStep;
    const EngineOptions options{.workers = 0};
    engine_fixture::ManualRig rig{options,
                                  {.sampleRate = 48000, .blockSize = 64, .midiInputs = true},
                                  keyboard({}, 48000),
                                  [&held](Engine& engine) {
                                      EngineTestAccess::whileItMoves(
                                          engine,
                                          [](void* context, PassStep at) {
                                              auto& h = *static_cast<Held*>(context);
                                              if (at != PassStep::Begins || h.goes.load()) return;
                                              h.arrived.store(true);
                                              h.arrived.notify_all();
                                              h.goes.wait(false);
                                          },
                                          nullptr, &held);
                                  }};
    held.arrived.wait(false);
    rig.engine.seek(1.0);
    const auto loaded = rig.engine.load(session);
    held.release();
    REQUIRE(loaded);
    REQUIRE(rig.engine.awaitPlan(10));
    rig.engine.play();
    rig.backend.run(1);
    runFrames(rig.engine, rig.backend, options, 6400, 64);
    const auto at = rig.engine.transport().seconds;
    CHECK(at > 1.0);
    CHECK(at < 1.5);
    CHECK(rig.engine.processErrors() == 0);
    rig.engine.stop();
}

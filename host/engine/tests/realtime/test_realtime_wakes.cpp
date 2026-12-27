// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Who wakes whom: the renderer, the main thread and sleeping plug-ins.
#include <doctest/doctest.h>

#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <memory>
#include <semaphore>
#include <span>
#include <thread>

#include <supple/base/main_thread_wake.h>
#include <supple/base/waitable.h>
#include <supple/engine/realtime.h>
#include <supple/host/instance.h>

#include "../../../clap-host/tests/lifecycle_gate.h"
#include "engine_test_access.h"
#include "playback/plan.h"
#include "realtime/realtime_support.h"

using namespace supple;
using namespace supple::engine;

using model::Id;
using model::kMaster;

TEST_CASE("renderer waits for stopped block deadlines with bounded safety waits") {
    using Access = EngineTestAccess;
    using namespace std::chrono;
    const steady_clock::time_point now{};
    // 1024 frames / 48 kHz: the actual stopped processing deadline, not 1 ms.
    const auto next = now + duration_cast<steady_clock::duration>(duration<double>(1024.0 / 48000));
    CHECK(Access::deadline(now, next, true) == next);
    CHECK(Access::deadline(now, now - milliseconds(5), true) == now - milliseconds(5));
    CHECK(Access::deadline(now, now + seconds(5), true) == now + seconds(1));
    CHECK(Access::deadline(now, next, false) == now + seconds(1));
}

TEST_CASE("stopped processing requests wait for minimum spacing without a poll") {
    using Access = EngineTestAccess;
    using namespace std::chrono;
    const steady_clock::time_point completed{};
    const auto next = completed + milliseconds(21);
    CHECK(Access::stoppedDeadline(next, completed, true) == completed + milliseconds(1));
    CHECK(Access::stoppedDeadline(next, completed, false) == next);
    // A sequence notification without a pending audio request changes no due date.
    CHECK(Access::deadline(completed + microseconds(500),
                           Access::stoppedDeadline(next, completed, false), true) == next);
    // A plug-in requests again from each process(): each completion defers
    // the next requested block by 1 ms, rather than triggering immediate work.
    auto finished = completed;
    for (int block = 0; block < 8; ++block) {
        const auto due = Access::stoppedDeadline(finished + milliseconds(21), finished, true);
        CHECK(due == finished + milliseconds(1));
        CHECK(Access::deadline(finished, due, true) == due);
        finished = due + microseconds(20);
    }
    // Normal blocks may have a shorter period than the early-request spacing.
    CHECK(Access::stoppedDeadline(completed + microseconds(333), completed, true) ==
          completed + microseconds(333));
}

TEST_CASE("playback safety wait is half the effective render-ahead span") {
    auto pool = makePool();
    MediaCache media;
    Engine engine(pool, media, {.workers = 0});
    detail::Plan plan;
    using Access = EngineTestAccess;
    using namespace std::chrono;
    const steady_clock::time_point now{};
    Access::rendererState(engine, plan, 9600, 9600);  // 200 ms at 48 kHz
    REQUIRE(Access::safety(engine) == milliseconds(100));
    CHECK(Access::deadline(now, now, false, Access::safety(engine)) == now + milliseconds(100));
    Access::rendererState(engine, plan, 480, 480);  // 10 ms at 48 kHz
    CHECK(Access::safety(engine) == milliseconds(5));
    Access::playing(engine, false);
    CHECK(Access::safety(engine) == seconds(1));
    Access::playing(engine, true);
    engine.holdRenderer(true);
    CHECK(Access::safety(engine) == seconds(1));
    engine.holdRenderer(false);
    plan.split = true;  // all live: no playback buffer to replenish
    CHECK(Access::safety(engine) == seconds(1));
    Engine planless(pool, media, {.workers = 0});
    Access::playing(planless, true);
    CHECK(Access::safety(planless) == seconds(1));
}

TEST_CASE("callback wakes renderer once at the consumption threshold") {
    auto pool = makePool();
    MediaCache media;
    Engine engine(pool, media, {.workers = 0});
    detail::Plan plan;
    using Access = EngineTestAccess;
    Access::rendererState(engine, plan, 320, 256);
    REQUIRE(Access::target(engine) == 65);
    CHECK_FALSE(Access::room(engine));
    Access::arm(engine, Access::target(engine));
    const auto before = Access::event(engine);
    Access::consume(engine, 64);
    CHECK(Access::event(engine) == before);
    CHECK_FALSE(Access::room(engine));
    Access::consume(engine, 65);
    CHECK(Access::event(engine) == before + 1);
    CHECK(Access::room(engine));
    Access::consume(engine, 128);
    CHECK(Access::event(engine) == before + 1);
    // Consumption preceding the arm is found by the renderer's second check.
    Access::arm(engine, 65);
    CHECK(Access::room(engine));
    // All-live graphs and held renderers have no consumption deadline.
    plan.split = true;
    CHECK(Access::target(engine) == INT64_MAX);
    CHECK_FALSE(Access::room(engine));
}

TEST_CASE("renderer waits for full master and frontier rings to release a chunk") {
    auto pool = makePool();
    MediaCache media;
    Engine engine(pool, media, {.workers = 0});
    detail::Plan plan;
    using Access = EngineTestAccess;
    Access::rendererState(engine, plan, 256, 512);
    const auto fill = [](detail::ChunkRing& ring, std::uint32_t frames) {
        for (int i = 0; i < 4; ++i) {
            auto* chunk = ring.slot();
            REQUIRE(chunk);
            chunk->epoch = 0;
            chunk->stream = i * frames;
            chunk->frames = frames;
            ring.publish();
        }
    };
    fill(Access::ring(engine), 64);
    REQUIRE(Access::target(engine) == 64);
    CHECK_FALSE(Access::room(engine));
    Access::arm(engine, Access::target(engine));
    const auto before = Access::event(engine);
    Access::consume(engine, 32);
    CHECK(Access::event(engine) == before);
    Access::ring(engine).pop();
    Access::consume(engine, 64);
    CHECK(Access::event(engine) == before + 1);
    CHECK(Access::room(engine));

    plan.split = true;
    plan.frontier = {0, 1};
    for (std::uint32_t frames : {64u, 128u}) {
        plan.frontierRings.push_back(std::make_unique<detail::ChunkRing>(4, frames));
        fill(*plan.frontierRings.back(), frames);
    }
    REQUIRE(Access::target(engine) == 128);
    Access::arm(engine, Access::target(engine));
    plan.frontierRings[0]->pop();
    Access::consume(engine, 64);
    CHECK(Access::event(engine) == before + 1);
    CHECK_FALSE(Access::room(engine));
    plan.frontierRings[1]->pop();
    Access::consume(engine, 128);
    CHECK(Access::event(engine) == before + 2);
    CHECK(Access::room(engine));
    // A seek may flush old chunks without consuming any new-epoch frames.
    plan.split = false;
    Access::rendererState(engine, plan, 0, 512);
    fill(Access::ring(engine), 64);  // epoch 0, while the renderer is now in 1
    REQUIRE(Access::target(engine, 1) == 0);
    Access::arm(engine, Access::target(engine, 1));
    const auto flushed = Access::event(engine);
    Access::ring(engine).pop();
    Access::consume(engine, 0);
    CHECK(Access::event(engine) == flushed + 1);
    CHECK(Access::room(engine, 1));
    // Flushing before the arm is found by the room recheck as well.
    Access::arm(engine, 0);
    CHECK(Access::room(engine, 1));
}

TEST_CASE("renderer notifications publish transport holds and plug-in requests") {
    auto [pool, media, backend, engine] =
        ManualRig({.anticipative = false, .workers = 0}, {.blockSize = 64});
    const auto session = edgeSession(0);
    REQUIRE(engine.load(session));
    backend.run(1);
    auto* instance = pool.find(session.fx.begin()->id);
    REQUIRE(instance);
    std::atomic<std::uint32_t> event{0};
    instance->setAudioWake(&event);
    const auto& control = engineEdgeControl(*instance);
    control.requestProcess(instance->raw());
    CHECK(event.load() == 1);
    CHECK(instance->processRequested());
    REQUIRE(instance->setParam(7, 5));
    CHECK(event.load() == 2);
    // Loading fixture state calls host.params.request_flush.
    const std::array<std::uint8_t, 4> state{};
    REQUIRE(instance->loadState(state));
    CHECK(instance->needsAudioFlush());
    CHECK(event.load() == 3);
    instance->setOwner(nullptr);
    CHECK(event.load() == 4);
    instance->setAudioWake(nullptr);
    control.requestProcess(instance->raw());
    CHECK(event.load() == 4);
    engine.stop();

    Engine ahead(pool, media, {.workers = 0});  // no thread needed to inspect publication
    using Access = EngineTestAccess;
    const auto before = Access::event(ahead);
    ahead.play();
    CHECK(Access::event(ahead) == before + 1);
    ahead.pause();
    CHECK(Access::event(ahead) == before + 2);
    ahead.seek(1);
    CHECK(Access::event(ahead) == before + 3);
    ahead.setLoop(0, 1, true);
    CHECK(Access::event(ahead) == before + 4);
    ahead.holdRenderer(true);
    ahead.holdRenderer(false);
    CHECK(Access::event(ahead) == before + 6);
    CHECK(rt::waitUntil(event, 3, std::chrono::steady_clock::time_point{}));
}

TEST_CASE("plug-in wake detachment permits word destruction during concurrent requests") {
    auto [pool, media, backend, engine] =
        ManualRig({.anticipative = false, .workers = 0}, {.blockSize = 64});
    const auto session = edgeSession(0);
    REQUIRE(engine.load(session));
    auto* instance = pool.find(session.fx.begin()->id);
    REQUIRE(instance);
    const auto& control = engineEdgeControl(*instance);
    std::binary_semaphore start{0}, finished{0};
    std::thread producer([&] {
        for (int round = 0; round < 128; ++round) {
            start.acquire();
            for (int request = 0; request < 64; ++request) control.requestProcess(instance->raw());
            finished.release();
        }
    });
    for (int round = 0; round < 128; ++round) {
        auto word = std::make_unique<std::atomic<std::uint32_t>>(0);
        instance->setAudioWake(word.get());
        start.release();
        instance->setAudioWake(nullptr);
        word.reset();  // ASan/TSan can observe any notifier outliving detach.
        finished.acquire();
    }
    producer.join();
    CHECK(instance->processRequested());
}

TEST_CASE("request_process wakes a silent sleeping FX at the next block") {
    auto [pool, media, backend, engine] =
        ManualRig({.anticipative = false}, {.sampleRate = 48000, .blockSize = 64});
    const auto session = edgeSession(11, true);
    REQUIRE(engine.load(session));
    // It puts out one event in each call.
    const auto calls = [&](int blocks) {
        backend.run(blocks);
        return engine.takePluginOutputs().events.size();
    };
    // Awake it goes on to the next multiple of 1,024 frames before which it was idle for as many.
    constexpr int kUntilAsleep = 2 * 1024 / 64;
    engine.play();
    const auto first = calls(kUntilAsleep);
    CHECK(first >= kUntilAsleep / 2);
    CHECK(calls(3) == 0);
    auto* instance = pool.find(session.fx.begin()->id);
    REQUIRE(instance);
    engineEdgeControl(*instance).requestProcess(instance->raw());
    backend.run(1);
    auto woke = engine.takePluginOutputs();
    REQUIRE_FALSE(woke.events.empty());
    CHECK(woke.events[0].event.value == double(first + 1));
    CHECK_FALSE(instance->processRequested());
    CHECK(calls(kUntilAsleep) > 0);
    CHECK(calls(3) == 0);
    REQUIRE(instance->setParam(7, 5));
    CHECK(calls(1) > 0);
    CHECK(calls(kUntilAsleep) > 0);
    CHECK(calls(3) == 0);
    engine.pause();
    CHECK(calls(1 + kUntilAsleep) > 0);
    CHECK(calls(3) == 0);
    engineEdgeControl(*instance).requestProcess(instance->raw());
    CHECK(calls(1) > 0);
    engine.stop();
    instance->deactivate();
    CHECK_FALSE(instance->active());
    engineEdgeControl(*instance).requestProcess(instance->raw());
    engine.service();
    CHECK(instance->active());  // lifecycle stays on main
}

TEST_CASE("output consumption targets are one-shot and tagged with the playback epoch") {
    InstancePool pool([](const model::PluginRef&) -> Result<host::PluginInfo> {
        return Error("test.unused", "unused resolver");
    });
    MediaCache media;
    MainThreadWake wake;
    Engine engine(pool, media);
    engine.setMainThreadWake(wake);
    engine.armOutputWake(3, 128);
    const auto serial = EngineTestAccess::outputSerial(engine);
    EngineTestAccess::outputConsume(engine, 2, 1000);  // wrong epoch cannot satisfy the target
    CHECK(EngineTestAccess::outputSeen(engine) != serial);
    EngineTestAccess::outputConsume(engine, 3, 127);
    CHECK(EngineTestAccess::outputSeen(engine) != serial);
    EngineTestAccess::outputConsume(engine, 3, 128);
    CHECK(EngineTestAccess::outputSeen(engine) == serial);
    EngineTestAccess::outputConsume(engine, 3, 256);
    CHECK(EngineTestAccess::outputSeen(engine) == serial);
    engine.armOutputWake(3, 512);
    CHECK(EngineTestAccess::outputSerial(engine) != serial);
    EngineTestAccess::outputConsume(engine, 3, 511);
    CHECK(EngineTestAccess::outputSeen(engine) == serial);
    EngineTestAccess::outputConsume(engine, 3, 512);
    CHECK(EngineTestAccess::outputSeen(engine) == EngineTestAccess::outputSerial(engine));
    engine.armOutputWake(3, INT64_MAX);
    EngineTestAccess::outputConsume(engine, 3, 1024);
    CHECK(EngineTestAccess::outputSeen(engine) == EngineTestAccess::outputSerial(engine));
    auto drain = [&] {
        WaitItem item{wake.waitable()};
        int ready;
        do {
            ready = waitFor(std::span(&item, 1), -1);
        } while (ready < 0 && errno == EINTR);
        REQUIRE(ready == 1);
        REQUIRE(wake.drain());
    };
    drain();                       // earlier callback notifications coalesced
    engine.armOutputWake(3, 128);  // consumption crossed before the arm
    drain();                       // main's arm/recheck signals without another callback
    engine.armOutputWake(3, INT64_MAX);
    EngineTestAccess::outputConsume(engine, 3, 2048);
    WaitItem item{wake.waitable()};
    CHECK(waitFor(std::span(&item, 1), 0) == 0);  // disarmed/unchanged work does not notify
}

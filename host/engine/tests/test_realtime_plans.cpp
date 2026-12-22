// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Swapping plans while playing: what is reused, carried and freed.
#include <doctest/doctest.h>

#include <clap/plugin.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <supple/audio/audio_file.h>
#include <supple/engine/realtime.h>
#include <supple/host/clap_host.h>
#include <supple/test/result.h>

#include "../../../tests/file_platform.h"
#include "engine_fixture.h"
#include "engine_test_access.h"
#include "plan.h"
#include "plan_compile.h"
#include "plan_process.h"
#include "realtime_support.h"

using namespace supple;
using namespace supple::engine;

using model::Id;
using model::kMaster;

namespace {

// The callback's plan is still held, no plan an executor may still use
// gave up a ring, and the newest plan's are none the callback plays:
// checked after each edit, so a plan freed or a ring reused too early fails
// here rather than as a crash in the cycles that follow.
void requirePlansKept(const Engine& engine) {
    REQUIRE(EngineTestAccess::livePlanKept(engine));
    REQUIRE(EngineTestAccess::ringsInUseKept(engine));
    const auto live = EngineTestAccess::liveRings(engine);  // none before a cycle
    for (const auto& ring : EngineTestAccess::latestPlan(engine).frontierRings)
        REQUIRE(std::find(live.begin(), live.end(), ring.get()) == live.end());
}

}  // namespace

TEST_CASE("a stage that leaves processing mid-ramp does not replay the ramp" *
          doctest::description("rt")) {
    // Review-14 A4. While a stage is not processed (it belongs to the other
    // executor) its applied wet level is dropped; the ramp in flight must be
    // dropped with it, or the block where it comes back applies the old ramp's
    // start (a step up to nearly full wet).
    model::Session s = synthSession(0.0, "com.suppleaudio.test.gain");
    auto pool = makePool();
    auto compiled = requireValue(detail::compile(s, pool, 0.0, 256, 48000));
    detail::Plan p = std::move(compiled);
    REQUIRE(detail::prepare(p, s));
    REQUIRE(p.nodes.size() >= 2);
    detail::Stage* stage = nullptr;
    for (detail::Stage& st : p.nodes[0].chain)
        if (st.instance && st.instance->info().id == "com.suppleaudio.test.gain") stage = &st;
    REQUIRE(stage != nullptr);
    REQUIRE(stage->instance->startProcessing());
    host::Transport transport;
    const void* other = &transport;  // an executor that does not own the instance
    stage->instance->setOwner(&p.nodes[0]);
    // A bypass ramp in flight: from 1.0 (wet) toward 0.0, 480 frames long.
    stage->wet = 0.0;
    stage->appliedWet = 1.0f;
    stage->rampFromWet = 1.0f;
    stage->rampToWet = 0.0f;
    stage->wetRampLeft = 480;
    REQUIRE(detail::processNode(p, 0, 0, 256, transport, other));  // not ours: pass through
    CHECK(static_cast<double>(stage->appliedWet) < 0.0);
    CHECK(stage->wetRampLeft == 0);  // the ramp went with the applied value
    stage->instance->setOwner(nullptr);
    REQUIRE(detail::processNode(p, 0, 0, 256, transport, nullptr));         // ours again
    CHECK(static_cast<double>(stage->appliedWet) == doctest::Approx(0.0));  // the new target
    stage->instance->stopProcessing();
}

TEST_CASE(
    "an instance outlives every kept plan that names it, even when the executor adopts "
    "a newer plan during service()" *
    doctest::description("rt")) {
    // service() kept the old plans an executor might still use, then pruned
    // the pool with a second, newer reading of the executors' generation. An
    // adoption in between freed an instance that a kept plan still named;
    // the next service() called it (a gcc-preset assertion in the plan soak).
    for (bool anticipative : {false, true}) {
        CAPTURE(anticipative);
        auto pool = makePool();
        MediaCache media;
        DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = 48000});
        Engine engine(
            pool, media,
            anticipative ? EngineOptions{.anticipative = true, .workers = 0} : kInCallback);
        REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 256}));
        // Every executor adopts the newest plan: the renderer by itself, the
        // callback at its next cycle.
        const auto adopt = [&] {
            REQUIRE(engine.awaitPlan());
            backend.run(1);
        };
        REQUIRE(engine.load(synthSession(0.0, "com.suppleaudio.test.gain")));
        adopt();
        engine.service();
        const auto withGain = pool.instances();
        const auto found = std::find_if(withGain.begin(), withGain.end(), [](host::Instance* in) {
            return in->info().id == "com.suppleaudio.test.gain";
        });
        REQUIRE(found != withGain.end());
        host::Instance* gain = *found;
        REQUIRE(engine.load(synthSession(0.0)));  // the gain leaves; the callback has not adopted
        struct Hook {
            decltype(adopt)& step;
            int runs = 0;
        } hook{adopt};
        EngineTestAccess::afterCollect(
            engine,
            [](void* context) {
                auto* h = static_cast<Hook*>(context);
                ++h->runs;
                h->step();  // every executor adopts the newest plan here
            },
            &hook);
        engine.service();
        EngineTestAccess::afterCollect(engine, nullptr, nullptr);
        REQUIRE(hook.runs == 1);
        // A kept plan naming a destroyed instance ends the test here, before
        // the next service() would call it.
        const auto alive = pool.instances();
        for (host::Instance* named : EngineTestAccess::planInstances(engine)) {
            CAPTURE(named == gain);
            REQUIRE(std::find(alive.begin(), alive.end(), named) != alive.end());
        }
        // The next service() retires the old plan, then the gain.
        engine.service();
        CHECK(EngineTestAccess::plans(engine) == 1);
        const auto after = pool.instances();
        CHECK(after.size() == withGain.size() - 1);
        CHECK(std::find(after.begin(), after.end(), gain) == after.end());
        engine.stop();
    }
}

TEST_CASE(
    "in the callback: plan swaps while playing, seek, pause; retired plans and instances are "
    "freed") {
    auto [pool, media, backend, engine] =
        ManualRig(kInCallback, {.sampleRate = 48000, .blockSize = 256}, {.captureFrames = 48000});
    REQUIRE(engine.load(synthSession(0.0)));
    engine.play();
    backend.run(10);
    CHECK(engine.transport().playing);
    CHECK(engine.transport().sample == 2560);
    // A new version (-6 dB) replaces the plan at the next cycle; the instance is kept.
    REQUIRE(engine.load(synthSession(-6.0206)));
    CHECK(pool.size() == 1);  // same fx id and plugin: the instance (and its state) is kept
    backend.run(10);
    engine.service();
    const auto& cap = backend.capture();
    auto peakOf = [&](std::size_t from, std::size_t to) {
        double m = 0;
        for (std::size_t i = from; i < to; ++i)
            m = std::max(m, std::fabs(double(cap.channels[0][i])));
        return m;
    };
    // The change ramps over 10 ms (480 samples) instead of stepping: over the
    // first period after the swap (184 samples at 261 Hz) the gain is still
    // above 0.8; after the ramp it is half.
    const double before = peakOf(0, 2560), after = peakOf(2560 + 480, 5120);
    CHECK(after / before == doctest::Approx(0.5).epsilon(0.01));
    CHECK(peakOf(2560, 2560 + 184) / before > 0.8);
    // Seek to beat 2 (1.0 s): the output there matches an offline render at that point.
    engine.seek(1.0);
    backend.run(1);
    CHECK(engine.transport().sample == 48000 + 256);
    engine.pause();
    backend.run(2);
    CHECK_FALSE(engine.transport().playing);
    CHECK(engine.transport().sample == 48000 + 256);  // paused: the position holds
}

TEST_CASE("threaded backend: plan swaps from the main thread race-free" *
          doctest::description("rt")) {
    auto pool = makePool();
    MediaCache media;
    DummyBackend backend({.mode = DummyBackend::Mode::Thread});
    Engine engine(pool, media);
    REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 64}));
    REQUIRE(engine.load(synthSession(0.0)));
    engine.play();
    for (int i = 0; i < 20; ++i) {
        REQUIRE(engine.load(synthSession(-0.5 * i)));
        while (backend.cycles() < 20 * (i + 1)) std::this_thread::yield();
        engine.service();
        if (i % 7 == 3) engine.seek(0.25 * i);
    }
    engine.stop();
    CHECK(engine.processErrors() == 0);
    CHECK(backend.cycles() >= 400);
}

TEST_CASE("a plugin that refuses to start is passed through, not processed") {
    for (const EngineOptions& options : {kInCallback, EngineOptions{}}) {
        auto [pool, media, backend, engine] =
            ManualRig(options, {.sampleRate = 48000, .blockSize = 256}, {.captureFrames = 4800});
        model::Session s = synthSession(0.0, "com.suppleaudio.test.edge");
        model::EditTxn t(s, 2);
        for (const auto& e : s.fx)
            if (e.value->plugin.id == "com.suppleaudio.test.edge")
                t.modify<model::FxInstance>(
                    e.id, [](model::FxInstance& f) { f.state = "sha256:edge-refuses-start"; });
        t.putBlob("sha256:edge-refuses-start",
                  std::make_shared<const model::Blob>(model::Blob{{1, 0, 0, 0}}));
        Id edge;
        for (const auto& e : s.fx)
            if (e.value->plugin.id == "com.suppleaudio.test.edge") edge = e.id;
        REQUIRE(engine.load(t.commit().value()));
        engine.play();
        if (options.anticipative) REQUIRE(engine.awaitRendered(2560));
        backend.run(10);
        CHECK(engine.processErrors() >= 1);
        // Reset as it refused: a retry that succeeds later starts it clean,
        // with nothing left over (a note handed over unreset) that no
        // note-off would end.
        REQUIRE(pool.find(edge));
        CHECK(pool.find(edge)->resets() >= 1);
        CHECK(engine.transport().sample == 2560);
        double peak = 0;
        for (std::size_t i = 0; i < 2560; ++i)
            peak = std::max(peak, std::fabs(double(backend.capture().channels[0][i])));
        CHECK(peak > 0.1);  // the sine passes through the stage that did not start
    }
}

TEST_CASE("anticipative: an edit takes effect after the audio already rendered, without a gap" *
          doctest::description("rt")) {
    auto [pool, media, backend, engine] =
        ManualRig({}, {.sampleRate = 48000, .blockSize = 256}, {.captureFrames = 48000});
    REQUIRE(engine.load(synthSession(0.0)));
    engine.play();
    runAhead(engine, backend, 10, 256);
    REQUIRE(engine.awaitRendered(1 << 20));  // 200 ms (9600 frames) ahead of 2560
    REQUIRE(engine.load(synthSession(-6.0206)));
    runAhead(engine, backend, 150, 256);
    engine.service();
    const auto& cap = backend.capture();
    auto peakOf = [&](std::size_t from, std::size_t to) {
        double m = 0;
        for (std::size_t i = from; i < to; ++i)
            m = std::max(m, std::fabs(double(cap.channels[0][i])));
        return m;
    };
    // Note 1 (0 .. 12000) was rendered before the edit; note 2 (24000 ..) after.
    CHECK(peakOf(24000, 36000) / peakOf(2560, 12000) == doctest::Approx(0.5).epsilon(0.01));
    CHECK(engine.anticipationMisses() == 0);
    CHECK(pool.size() == 1);  // the instance was kept
}

TEST_CASE("plan swaps reuse retired plans' frontier rings: none is allocated per edit" *
          doctest::description("rt")) {
    // Route E stage 1: every compile allocated and zeroed a ring per
    // frontier edge (512 KB each), and freed the retired plan's. The
    // callback adopts a plan where the renderer handed it over, a render-ahead
    // time (200 ms, 38 cycles) after it was published. Edits further apart
    // than that retire each plan before the next. Faster ones keep several
    // plans in use, as many as scheduling leaves in flight, so they may need
    // new rings; once the edits pause for a render-ahead time, the next
    // takes recycled ones. Cycle counts decide, not timing.
    auto [pool, media, backend, engine] =
        ManualRig({.workers = 1}, {.sampleRate = 48000, .blockSize = 256, .inputs = 2});
    auto session = frontierSession();
    REQUIRE(engine.load(session));
    REQUIRE(EngineTestAccess::latestPlan(engine).frontierRings.size() == 2);
    engine.play();
    std::uint64_t version = 10;
    const auto edit = [&](int cycles) {
        REQUIRE(engine.load(engine_fixture::recompiled(session, version++)));
        requirePlansKept(engine);
        runAhead(engine, backend, cycles, 256);
    };
    edit(64);
    auto before = detail::chunkRingAllocations();
    for (int more = 0; more < 16; ++more) edit(64);
    CHECK(detail::chunkRingAllocations() == before);
    for (int burst = 0; burst < 16; ++burst) edit(4);  // may allocate
    runAhead(engine, backend, 64, 256);
    before = detail::chunkRingAllocations();
    edit(64);
    CHECK(detail::chunkRingAllocations() == before);
    CHECK(engine.anticipationMisses() == 0);
}

TEST_CASE("a frontier ring is reused only once both executors have left its plan" *
          doctest::description("rt")) {
    auto [pool, media, backend, engine] =
        ManualRig({.workers = 1}, {.sampleRate = 48000, .blockSize = 256, .inputs = 2});
    auto session = frontierSession();
    REQUIRE(engine.load(session));
    engine.play();
    runAhead(engine, backend, 16, 256);
    std::uint64_t version = 10;
    // The callback holds on to the plan it plays: no cycle runs, so every
    // plan published meanwhile may still be adopted, and none is retired.
    // Each gets rings of its own.
    for (int edit = 0; edit < 4; ++edit) {
        const auto before = detail::chunkRingAllocations();
        REQUIRE(engine.load(engine_fixture::recompiled(session, version++)));
        requirePlansKept(engine);
        CHECK(detail::chunkRingAllocations() == before + 2);
        auto rings = EngineTestAccess::planRings(engine);
        std::sort(rings.begin(), rings.end());
        CHECK(std::adjacent_find(rings.begin(), rings.end()) == rings.end());
    }
    // Once the callback has moved on to the newest plan (past the render-ahead
    // time), the next one takes the rings of the plans before it, never the
    // newest's.
    runAhead(engine, backend, 64, 256);
    const auto older = EngineTestAccess::planRings(engine);
    std::vector<const detail::ChunkRing*> current;
    for (const auto& ring : EngineTestAccess::latestPlan(engine).frontierRings)
        current.push_back(ring.get());
    const auto before = detail::chunkRingAllocations();
    REQUIRE(engine.load(engine_fixture::recompiled(session, version++)));
    requirePlansKept(engine);
    CHECK(detail::chunkRingAllocations() == before);
    for (const auto& ring : EngineTestAccess::latestPlan(engine).frontierRings) {
        CHECK(std::find(current.begin(), current.end(), ring.get()) == current.end());
        CHECK(std::find(older.begin(), older.end(), ring.get()) != older.end());
    }
    runAhead(engine, backend, 64, 256);
    engine.service();  // collects the plans before the newest: their rings wait
    // A stopped engine holds no plan, nor rings pooled for one.
    REQUIRE(EngineTestAccess::pooledRings(engine) > 0);
    engine.stop();
    CHECK(EngineTestAccess::pooledRings(engine) == 0);
}

TEST_CASE("plans retired while newer ones are in flight leave the pool what those hold" *
          doctest::description("rt")) {
    // The pool keeps as many rings as the plans still in use hold, not only
    // the newest plan's count. Those differ only when several plans retire in
    // one collection while more than the newest are still in flight: here the
    // callback plays the first of three, and the renderer has handed the last
    // two over farther on.
    auto [pool, media, backend, engine] =
        ManualRig({.workers = 1}, {.sampleRate = 48000, .blockSize = 256, .inputs = 2});
    const auto session = frontierSession();
    REQUIRE(engine.load(session));
    engine.play();
    runAhead(engine, backend, 64, 256);
    std::uint64_t version = 10;
    const auto publish = [&] {
        REQUIRE(engine.load(engine_fixture::recompiled(session, version++)));
        requirePlansKept(engine);
        REQUIRE(engine.awaitPlan());  // the renderer took it: its handoff is set
        return EngineTestAccess::latestPlan(engine).generation;
    };
    // The renderer is its full lead ahead and waits: three plans, handed over
    // where it stands. The callback still plays the first plan.
    REQUIRE(engine.awaitRendered(EngineTestAccess::aheadFrames(engine)));
    publish();
    publish();
    const auto first = publish();
    // Eight cycles on, the renderer stands 2048 frames farther than it did,
    // more than one render block: two more plans, handed over there.
    backend.run(8);
    REQUIRE(engine.awaitRendered(EngineTestAccess::aheadFrames(engine)));
    publish();
    const auto last = publish();
    // The callback reaches the first handoff, not yet the later one.
    while (EngineTestAccess::callbackGeneration(engine) < first) {
        backend.run(1);
        REQUIRE(EngineTestAccess::callbackGeneration(engine) < last);
    }
    REQUIRE(EngineTestAccess::callbackGeneration(engine) == first);
    // One collection retires the plans before `first`, 3 plans of 2 rings,
    // while `first` and the two after it, 6 rings, are still in use.
    engine.service();
    REQUIRE(EngineTestAccess::ringsInUseKept(engine));
    CHECK(EngineTestAccess::pooledRings(engine) == 6);
    // Once the callback plays the newest, the next edit takes pooled rings.
    runAhead(engine, backend, 64, 256);
    const auto before = detail::chunkRingAllocations();
    publish();
    CHECK(detail::chunkRingAllocations() == before);
    CHECK(engine.anticipationMisses() == 0);
}

TEST_CASE("main servicing publishes a new plan for parameter clear and rescan") {
    auto [pool, media, backend, engine] =
        ManualRig({.anticipative = false}, {.sampleRate = 48000, .blockSize = 64});
    auto session = edgeSession(12);
    const auto fx = session.fx.begin()->id;
    model::EditTxn edit(session, 2);
    model::Envelope envelope;
    envelope.target = {fx, "7"};
    envelope.points = {{0, 2, model::PointShape::Linear, 0}};
    const auto env = edit.create(envelope);
    session = edit.commit().value();
    REQUIRE(engine.load(session));
    backend.run(1);
    auto* instance = pool.find(fx);
    REQUIRE(instance);
    engineEdgeControl(*instance).clear(instance->raw(), 7, CLAP_PARAM_CLEAR_ALL);
    engine.service();
    backend.run(1);
    auto checkLanes = [&] {
        for (const auto& node : EngineTestAccess::latestPlan(engine).nodes)
            for (const auto& stage : node.chain)
                if (stage.fx == fx) CHECK(stage.lanes.empty());
    };
    checkLanes();
    CHECK(session.envelopes.find(env)->points.size() == 1);
    // A valid ALL rescan happens while deactivated; request_process reactivates.
    instance->stopProcessing();
    instance->setOwner(nullptr);
    instance->deactivate();
    engineEdgeControl(*instance).rescan(instance->raw(), true);
    engineEdgeControl(*instance).requestProcess(instance->raw());
    engine.service();
    backend.run(1);
    checkLanes();
    CHECK(instance->active());
    CHECK(std::any_of(engine.warnings().begin(), engine.warnings().end(), [](const auto& warning) {
        return warning.find("orphaned automation parameter 7") != std::string::npos;
    }));
}

TEST_CASE("a plug-in's values rescan publishes a plan only when automation depends on it") {
    // ADR-0092: a plan holds a plug-in's parameter list, not its values. A
    // values or text rescan (a preset chosen in its editor) reloads only if
    // it re-enables automation the plug-in had cleared, or the FX has an
    // active envelope, whose values a new plan sends again.
    auto [pool, media, backend, engine] =
        ManualRig({.anticipative = false}, {.sampleRate = 48000, .blockSize = 64});
    auto session = edgeSession(12);
    const auto fx = session.fx.begin()->id;
    REQUIRE(engine.load(session));
    backend.run(1);
    auto* instance = pool.find(fx);
    REQUIRE(instance);
    const auto& control = engineEdgeControl(*instance);
    // Each rescan is serviced; `reloads`: whether that published a plan.
    auto rescan = [&](std::uint32_t flags, bool reloads) {
        CAPTURE(flags);
        const auto generation = engine.planGeneration();
        control.rescanFlags(instance->raw(), flags);
        engine.service();
        backend.run(1);
        CHECK(engine.planGeneration() == generation + (reloads ? 1 : 0));
    };
    rescan(CLAP_PARAM_RESCAN_VALUES, false);
    rescan(CLAP_PARAM_RESCAN_VALUES | CLAP_PARAM_RESCAN_TEXT, false);
    rescan(CLAP_PARAM_RESCAN_TEXT, false);
    rescan(CLAP_PARAM_RESCAN_INFO, true);
    rescan(CLAP_PARAM_RESCAN_ALL, true);
    rescan(0, true);  // no flags: taken as the list
    // Automation the plug-in cleared plays again after any rescan: once.
    const auto generation = engine.planGeneration();
    control.clear(instance->raw(), 7, CLAP_PARAM_CLEAR_AUTOMATIONS);
    engine.service();
    backend.run(1);
    REQUIRE(engine.planGeneration() == generation + 1);
    REQUIRE(pool.automationCleared(fx, 7));
    rescan(CLAP_PARAM_RESCAN_VALUES, true);
    CHECK_FALSE(pool.automationCleared(fx, 7));
    rescan(CLAP_PARAM_RESCAN_VALUES, false);
    // An FX with an active envelope: its values are sent again.
    model::EditTxn edit(session, 2);
    model::Envelope envelope;
    envelope.target = {fx, "7"};
    envelope.points = {{0, 2, model::PointShape::Linear, 0}};
    const auto env = edit.create(envelope);
    session = edit.commit().value();
    REQUIRE(engine.load(session));
    backend.run(1);
    rescan(CLAP_PARAM_RESCAN_VALUES, true);
    model::EditTxn off(session, 3);
    off.modify<model::Envelope>(env, [](auto& e) { e.active = false; });
    session = off.commit().value();
    REQUIRE(engine.load(session));
    backend.run(1);
    rescan(CLAP_PARAM_RESCAN_VALUES, false);  // an inactive envelope sends nothing
    CHECK(engine.processErrors() == 0);
}

TEST_CASE("replaced media plans null against fresh offline in both executors" *
          doctest::description("rt")) {
    const auto dir =
        std::filesystem::temp_directory_path() /
        ("supple-engine-rt-media-identity-" + std::to_string(supple::test::processId()));
    std::filesystem::remove_all(dir);
    audio::AudioData tone;
    tone.sampleRate = 48000;
    tone.channels.assign(2, std::vector<float>(9600));
    for (std::size_t i = 0; i < tone.frames(); ++i)
        tone.channels[0][i] = tone.channels[1][i] =
            static_cast<float>(.25 * std::sin(2 * 3.141592653589793 * 440 * double(i) / 48000));
    const auto file = dir / "media" / "tone.wav";
    model::EditTxn t(model::Session::create(model::Project::linear()), 1);
    model::Track strip;
    strip.parent = kMaster;
    const Id track = t.create(strip);
    t.modify<model::Track>(kMaster, [&](auto& master) { master.children.push_back(track); });
    const Id source = t.create(model::MediaSource{"tone.wav", "", "wav", 48000, 2, 9600});
    model::Take take;
    take.source = source;
    take.playrate = .5;
    const Id takeId = t.create(take);
    model::Item item;
    item.track = track;
    item.length = .8;
    item.takes = {takeId};
    item.activeTake = takeId;
    t.create(item);
    const auto session = t.commit().value();
    for (const auto& options : {kInCallback, EngineOptions{.workers = 0}}) {
        CAPTURE(options.anticipative);
        REQUIRE(audio::writeWav(file, tone));
        auto [pool, media, backend, engine] =
            ManualRig(options, {.sampleRate = 48000, .blockSize = 128}, {.captureFrames = 19200});
        REQUIRE(engine.load(session, dir));  // leases the original stretch variant
        REQUIRE(engine.awaitPlan());
        auto replaced = tone;
        for (auto& channel : replaced.channels)
            for (float& sample : channel) sample *= 2;
        REQUIRE(audio::writeWav(file, replaced));
        REQUIRE(engine.load(session, dir));  // replacement is detected at prepare
        REQUIRE(engine.awaitPlan());
        auto offlinePool = makePool();
        auto offline = requireValue(
            renderOffline(session, offlinePool, {.endSeconds = .4, .projectDir = dir}));
        engine.seek(0);
        engine.play();
        runCycles(engine, backend, options, 150, 128);
        engine.stop();
        CHECK(engine.processErrors() == 0);
        CHECK(maxDiff(backend.capture().channels[0], 0, offline.audio.channels[0], 19200) == 0);
        CHECK(maxDiff(backend.capture().channels[1], 0, offline.audio.channels[1], 19200) == 0);
    }
    std::filesystem::remove_all(dir);
}

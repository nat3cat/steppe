// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The executors' lifecycle on a threaded device (ADR-0107): plan adoption,
// seeks and pauses (epoch leaves, the renderer's relocate wait, patient
// here so that a missed wake hangs instead of timing out), a
// renderer that really falls behind, and what a play start resets, with the
// dummy backend calling back on a thread of its own as a device does.
//
// No case decides pass or fail by wall-clock time: the device's cycles run only
// as the test grants them (a gate in the backend's input hook, on the device
// thread), each cycle's result is logged on that thread, and every played frame
// is compared with an offline render from where its epoch began. Where an
// action lands relative to the cycles may vary from run to run; the checks do
// not depend on it.
#include <doctest/doctest.h>

#include "engine_test_access.h"
#include "realtime/realtime_support.h"

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <thread>
#include <vector>

namespace {

constexpr double kRate = 48000.0;
constexpr std::uint32_t kBlock = 128;

// Eight sine tracks, the first `live` of them monitoring device inputs 1
// and 2: with live tracks the anticipative engine's plan is split (a live
// region on the callback, fed by frontier rings), without it the renderer
// plays everything. No plug-in latency, so the device output is the render
// position's. With no live track, under Console 9 (seeded noise, which a
// relocation restarts). Not with one: a live strip runs on, unheard, while
// the transport is stopped and through a pre-roll (time held, "the
// monitored input is heard"; realtime.md), so its noise would run ahead of an
// offline render's from the epoch's start, as designed.
model::Session threadedSession(unsigned live, const char* extraFx = nullptr, unsigned tracks = 8) {
    auto base = synthSession(-18, extraFx, tracks);
    model::EditTxn edit(base, 2);
    auto project = edit.project();
    project.setConsole9(live == 0);
    project.seed = 82735;
    edit.setProject(project);
    unsigned count = 0;
    for (const auto& track : base.tracks) {
        if (track.id == kMaster || count++ >= live) continue;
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
    return edit.commit().value();
}

// What the callback had done after one cycle, logged on the device thread.
struct CycleState {
    std::uint64_t epoch = 0;        // the epoch it is in
    std::uint64_t playedEpoch = 0;  // the epoch of the last frame it played
    std::int64_t played = 0;        // frames played in playedEpoch
    std::int64_t inEpoch() const { return playedEpoch == epoch ? played : 0; }
};

// A threaded dummy device whose cycles start only as the test grants them.
// The gate is the backend's input hook, which runs on the device thread
// before each callback: it also logs what the callback did in the cycle
// before. Granted cycles run while the main thread works (loads, seeks,
// pauses race them); `grant` waits for them by their count, never a clock.
class GatedDevice {
    MediaCache media_;
    std::vector<CycleState> log_;  // written on the device thread, read after stop
    std::atomic<std::int64_t> limit_{0}, logged_{0};

    DummyBackend::Options options() {
        return {.mode = DummyBackend::Mode::Thread,
                .captureFrames = static_cast<std::int64_t>(log_.size()) * kBlock,
                .input = [this](float* const*, std::uint32_t, std::uint32_t frames,
                                std::int64_t frame) { gate(frame / frames); }};
    }
    void gate(std::int64_t index) {
        if (index > 0 && static_cast<std::size_t>(index) <= log_.size()) {
            CycleState& s = log_[static_cast<std::size_t>(index - 1)];
            s.epoch = EngineTestAccess::rtEpoch(engine);
            s.playedEpoch = EngineTestAccess::playedEpoch(engine);
            s.played = EngineTestAccess::playedFrames(engine);
            logged_.store(index);
        }
        while (index >= limit_.load()) std::this_thread::yield();
    }

  public:
    InstancePool pool = makePool();
    DummyBackend backend{options()};
    Engine engine;

    GatedDevice(std::size_t capacity, EngineOptions opts)
        : log_(capacity), engine(pool, media_, opts) {
        // Every relocation has a cycle to wake it. A missed wake must not be
        // rescued by the renderer's usual timeout.
        EngineTestAccess::patientRelocate(engine, true);
    }
    // An early REQUIRE failure must also let the audio thread out of gate()
    // before the engine destructor joins it.
    ~GatedDevice() { open(); }

    // A new engine, as after a stop, on the same pool and backend.
    void renew() {
        const EngineOptions same = engine.options();
        std::destroy_at(&engine);
        std::construct_at(&engine, pool, media_, same);
        EngineTestAccess::patientRelocate(engine, true);
    }

    void start(const model::Session& session) {
        limit_.store(0);
        logged_.store(0);
        REQUIRE(engine.start(backend, {.sampleRate = kRate, .blockSize = kBlock, .inputs = 2}));
        REQUIRE(engine.load(session));
    }

    // Lets `n` more cycles start; with `wait`, returns once they are done.
    void grant(std::int64_t n, bool wait = true) {
        limit_.fetch_add(n);
        if (wait) waitGranted();
    }
    void waitGranted() const {
        while (backend.cycles() < limit_.load()) std::this_thread::yield();
    }
    // Before Engine::stop: the backend's thread must not wait at the gate.
    void open() { limit_.store(INT64_MAX / 2); }
    // Cycles whose result is logged (each by the next cycle's hook).
    std::size_t logged() const { return static_cast<std::size_t>(logged_.load()); }
    const CycleState& state(std::size_t cycle) const { return log_[cycle]; }

    // Advances the device `cycles` cycles, never past what the renderer has
    // ready while it plays: before each batch the renderer is ahead by it (or,
    // with nothing of the epoch rendered, one cycle: a pre-roll). A miss here
    // would be the engine's.
    void step(std::int64_t cycles) {
        while (cycles > 0) {
            std::int64_t n = cycles;
            if (engine.options().anticipative) {
                while (!engine.awaitRendered(4096)) {
                }
                if (engine.transport().playing)
                    n = std::min<std::int64_t>(
                        cycles,
                        std::max<std::int64_t>(
                            1, std::min<std::int64_t>(engine.renderedAhead(), 4096) / kBlock));
            }
            grant(n);
            cycles -= n;
        }
    }

    // Runs `action` on the main thread while the device runs a batch of cycles
    // (as many as the renderer has ready, at least one), then grants a cycle only
    // if the callback still needs to enter the new epoch. A seek can land
    // before the first cycle, in which case all eight cycles can consume the
    // new epoch's 1024-frame pre-roll. An unconditional ninth would race the
    // renderer for audio the test hasn't waited for.
    template <class F>
    void race(F&& action, bool relocates) {
        std::int64_t n = 4;
        if (engine.options().anticipative) {
            while (!engine.awaitRendered(4096)) {
            }
            if (engine.transport().playing)
                n = std::clamp<std::int64_t>(
                    std::min<std::int64_t>(engine.renderedAhead(), 4096) / kBlock, 1, 8);
        }
        grant(n, false);
        action();
        waitGranted();
        // waitGranted() acquired the last completed callback's cycle count and
        // the next callback is gated. Its transport state is stable here.
        if (relocates && EngineTestAccess::rtEpoch(engine) != EngineTestAccess::epoch(engine))
            grant(1);
    }

    // Ends a run: the transport paused (a free-running device would outrun the
    // renderer: misses that are not the engine's), the device let go, the
    // engine stopped. Returns the misses counted while the test paced the device.
    std::uint64_t finish() {
        const std::uint64_t misses = engine.anticipationMisses();
        engine.pause();
        grant(1);  // the renderer's relocation waits for this entry
        if (engine.options().anticipative)
            while (!engine.awaitRendered(kBlock)) {
            }
        open();
        engine.stop();
        return misses;
    }
};

// What the cycles played, against offline renders: each epoch begins at a
// seek's sample or where the epoch before it stopped being heard (a pause),
// and every frame the callback played there is the offline render from that
// sample. A cycle that played nothing (stopped, or a pre-roll) is not
// compared. A cycle that played part of its frames (a renderer that fell
// behind: `partial`) holds them first and exact silence after.
struct Verdict {
    std::size_t compared = 0, partial = 0, silent = 0, mismatched = 0;
    std::string first;  // the first mismatch, described
};

Verdict verify(const model::Session& session, const GatedDevice& device,
               const std::map<std::uint64_t, std::int64_t>& seeks, bool partialAllowed) {
    struct Cycle {
        std::size_t index;
        std::int64_t start, from, advance;
    };
    std::vector<Cycle> cycles;
    std::map<std::uint64_t, std::int64_t> starts = seeks;
    std::map<std::int64_t, std::int64_t> needed;  // start sample -> frames to render
    starts.emplace(0, 0);
    CycleState before;  // before the first cycle: epoch 0, nothing played
    const std::size_t captured =
        static_cast<std::size_t>(device.backend.capture().channels[0].size() / kBlock);
    Verdict v;
    for (std::size_t i = 0; i < device.logged() && i < captured; ++i) {
        const CycleState& after = device.state(i);
        std::int64_t from = before.inEpoch();
        if (after.epoch != before.epoch) {
            // A pause or loop change resumes where the epoch left was heard.
            if (!starts.count(after.epoch)) starts[after.epoch] = starts[before.epoch] + from;
            from = 0;
        }
        const std::int64_t advance = after.inEpoch() - from;
        const std::int64_t start = starts[after.epoch];
        if (advance < 0 || advance > kBlock ||
            (advance > 0 && advance < kBlock && !partialAllowed)) {
            if (v.mismatched++ == 0)
                v.first = "cycle " + std::to_string(i) + " advanced " + std::to_string(advance);
        } else if (advance == 0) {
            ++v.silent;
        } else {
            cycles.push_back({i, start, from, advance});
            needed[start] = std::max(needed[start], from + kBlock);
        }
        before = after;
    }
    std::map<std::int64_t, audio::AudioData> references;
    for (const auto& [start, frames] : needed) {
        auto pool = makePool();
        references[start] = renderOffline(session, pool,
                                          {.startSeconds = double(start) / kRate,
                                           .endSeconds = double(start + frames + kBlock) / kRate})
                                .value()
                                .audio;
    }
    for (const Cycle& c : cycles) {
        const audio::AudioData& want = references[c.start];
        const std::size_t at = c.index * kBlock;
        const auto n = static_cast<std::size_t>(c.advance);
        bool same = true;
        for (unsigned ch = 0; ch < 2; ++ch) {
            const auto& got = device.backend.capture().channels[ch];
            const auto& ref = want.channels[ch];
            if (ref.size() < static_cast<std::size_t>(c.from) + n ||
                maxDiff(got, at, std::vector<float>(ref.begin() + c.from, ref.end()), n) != 0.0)
                same = false;
            for (std::size_t k = n; k < kBlock; ++k) same = same && got[at + k] == 0.0f;
        }
        ++(n == kBlock ? v.compared : v.partial);
        if (!same && v.mismatched++ == 0)
            v.first = "cycle " + std::to_string(c.index) + " (epoch from sample " +
                      std::to_string(c.start) + ", frames " + std::to_string(c.from) + "+" +
                      std::to_string(c.advance) + ")";
    }
    return v;
}

void checkVerdict(const Verdict& v) {
    INFO("first mismatch: " << v.first);
    CHECK(v.mismatched == 0);
    CHECK(v.compared > 0);
}

// The executors and their helpers: in the callback serially and with two
// live helpers; anticipative with a serial renderer and with two background
// helpers (and two live helpers for a split plan's live region).
std::string describe(const EngineOptions& o) {
    return std::string(o.anticipative ? "anticipative" : "in-callback") + ", workers " +
           std::to_string(o.workers);
}

}  // namespace

TEST_CASE("threaded device: a plan adopted while playing continues exactly, and plans retire" *
          doctest::description("rt")) {
    for (const unsigned live : {0u, 4u})
        for (const EngineOptions& options : kBothExecutors) {
            INFO(describe(options) << ", live tracks " << live);
            const auto session = threadedSession(live);
            GatedDevice device(1024, options);
            auto& engine = device.engine;
            device.start(session);
            REQUIRE(engine.outputLatency() == 0);
            const std::size_t instances = device.pool.size();
            std::map<std::uint64_t, std::int64_t> seeks{{EngineTestAccess::epoch(engine), 0}};
            engine.play();
            device.step(16);
            // Each load compiles the session again (changed MIDI settings
            // force it): a new plan with the same instances, adopted by the
            // renderer at its next block and by the callback at the handoff,
            // or by the callback at its next cycle; half of them while the
            // device runs.
            for (int i = 0; i < 6; ++i) {
                const auto reload = [&] {
                    engine.setMidiPreferences({}, {});
                    REQUIRE(engine.load(session));
                };
                if (i % 2 == 0)
                    reload();
                else
                    device.race(reload, false);
                device.step(12);
                engine.service();
            }
            // Every executor reaches the newest plan; the older ones are freed
            // (the anticipative callback only once it plays to the handoff).
            for (int k = 0; k < 400 && EngineTestAccess::plans(engine) > 1; ++k) {
                device.step(1);
                engine.service();
            }
            CHECK(EngineTestAccess::plans(engine) == 1);
            CHECK(device.pool.size() == instances);  // each compile kept every instance
            device.step(2);
            CHECK(device.finish() == 0);
            CHECK(engine.processErrors() == 0);
            CHECK(engine.lastStopOnAudioThread());
            checkVerdict(verify(session, device, seeks, false));
        }
}

TEST_CASE("threaded device: seeks and pauses relocate every executor where the listener is" *
          doctest::description("rt")) {
    for (const unsigned live : {0u, 4u})
        for (const EngineOptions& options : kBothExecutors) {
            INFO(describe(options) << ", live tracks " << live);
            const auto session = threadedSession(live);
            GatedDevice device(1024, withoutDeviceFades(options));
            auto& engine = device.engine;
            device.start(session);
            REQUIRE(engine.outputLatency() == 0);
            std::map<std::uint64_t, std::int64_t> seeks{{EngineTestAccess::epoch(engine), 0}};
            const auto seek = [&](double seconds) {
                engine.seek(seconds);
                seeks[EngineTestAccess::epoch(engine)] = time::samplesAt(seconds, kRate);
            };
            engine.play();
            device.step(12);
            // A seek between cycles, and one while the device runs.
            seek(0.25);
            device.step(12);
            device.race([&] { seek(0.5); }, true);
            device.step(12);
            // A pause: the anticipative renderer, on a threaded device, waits
            // (patient here) in relocate() for the callback to enter the new epoch
            // before it takes the position heard; the next cycle does, and
            // wakes it. Then a play start, a pause while the device runs, and
            // a play start right after it.
            engine.pause();
            device.grant(1);
            device.step(6);
            CHECK_FALSE(engine.transport().playing);
            engine.play();
            device.step(12);
            device.race([&] { engine.pause(); }, true);
            device.step(3);
            engine.play();
            device.step(12);
            // A seek racing the device right after a play start, then a
            // pause and seek between the same two cycles (one epoch leave
            // each, taken by the callback in one cycle).
            device.race([&] { seek(0.1); }, true);
            device.step(8);
            engine.pause();
            seek(0.75);
            device.grant(1);
            engine.play();
            device.step(12);
            // Every leave is settled: the renderer relocated for the newest
            // epoch, its leave not waiting for the callback's end.
            if (options.anticipative) {
                while (!engine.awaitRendered(kBlock)) {
                }
                CHECK(EngineTestAccess::rendererEpoch(engine) == EngineTestAccess::epoch(engine));
                CHECK_FALSE(EngineTestAccess::leavePending(engine));
            }
            CHECK(EngineTestAccess::rtEpoch(engine) == EngineTestAccess::epoch(engine));
            CHECK(device.finish() == 0);
            CHECK(engine.processErrors() == 0);
            CHECK(engine.lastStopOnAudioThread());
            checkVerdict(verify(session, device, seeks, false));

            // Another engine on the same pool and backend: every plug-in is
            // claimed afresh and plays from the start exactly.
            device.renew();
            device.start(session);
            seeks = {{EngineTestAccess::epoch(engine), 0}};
            seek(0.0);
            engine.play();
            device.step(24);
            CHECK(device.finish() == 0);
            CHECK(engine.processErrors() == 0);
            CHECK(engine.lastStopOnAudioThread());
            checkVerdict(verify(session, device, seeks, false));
        }
}

// Not a hook: the device runs ahead of the renderer for real (batches
// granted without waiting for it), so the callback plays what is ready and
// silence for the rest, counted as misses, and the renderer catches up.
// Only where the renderer plays everything (no split plan): in a live region
// a miss feeds the live nodes silence while their time runs on, so what
// follows is not an offline render's.
TEST_CASE("threaded device: a renderer that really falls behind plays silence, never stale audio" *
          doctest::description("rt")) {
    for (const int workers : {0, 2}) {
        INFO("workers " << workers);
        const auto session = threadedSession(0);
        GatedDevice device(8192, {.workers = workers, .smoothTransport = false});
        auto& engine = device.engine;
        device.start(session);
        std::map<std::uint64_t, std::int64_t> seeks{{EngineTestAccess::epoch(engine), 0}};
        engine.play();
        device.step(16);
        // The device outruns a renderer of eight tracks within a batch or two.
        for (int batch = 0; batch < 48 && engine.anticipationMisses() == 0; ++batch)
            device.grant(128);
        const std::uint64_t late = engine.anticipationMisses();
        if (late == 0) MESSAGE("the renderer kept up with the free-running device");
        // Caught up, then a seek, as before.
        device.step(32);
        const std::uint64_t caughtUp = engine.anticipationMisses();
        engine.seek(0.3);
        seeks[EngineTestAccess::epoch(engine)] = time::samplesAt(0.3, kRate);
        device.step(16);
        CHECK(device.finish() == caughtUp);  // none once it was ahead again
        CHECK(engine.processErrors() == 0);
        CHECK(engine.lastStopOnAudioThread());
        const Verdict v = verify(session, device, seeks, true);
        checkVerdict(v);
        if (late > 0) CHECK(v.partial + v.silent > 0);
    }
}

// Play start: both executors start every node outside the live region afresh, as
// an offline render from the play position does, and let the live region
// (monitored strips) play on. Both run one start (Engine::Impl::transition): the
// non-live nodes re-located (locateClass), which clears their voices and held
// notes, and what the executor owns on them reset (resetOwned): every running
// plug-in on a non-live node for the in-callback executor, every plug-in it owns
// for the renderer, which owns exactly those. The live region has no start of
// its own and resets nothing at a play start.
//
// A pause is a new epoch, and the transport stops: every executor resets
// every plug-in it owns once: the epoch leave (Engine::Impl::leaveEpoch) resets
// it, and the stop (Engine::Impl::transition) skips its own reset when the same
// pass relocated. A strip someone is heard on plays through it (Node::ringsOn);
// a pause of the stopped transport resets that one too, once.
TEST_CASE("threaded device: a play start resets each non-live plug-in once, a live one not at all" *
          doctest::description("rt")) {
    for (const EngineOptions& options : kBothExecutors) {
        INFO(describe(options));
        // Two tracks, each a sine and a gain; the first monitors.
        const auto session = threadedSession(1, "com.suppleaudio.test.gain", 2);
        std::vector<Id> live, timeline;
        for (const auto& t : session.tracks) {
            if (t.id == kMaster) continue;
            auto& into = t.value->record.monitor == model::Monitor::On && t.value->record.input
                             ? live
                             : timeline;
            into.insert(into.end(), t.value->chain.begin(), t.value->chain.end());
        }
        REQUIRE(live.size() == 2);
        REQUIRE(timeline.size() == 2);
        GatedDevice device(2048, options);
        auto& engine = device.engine;
        device.start(session);
        // A stopped renderer can be descheduled while the dummy runs any
        // number of cycles. Wait for its plan, then grant the callback the
        // cycle that adopts it and starts the live instances.
        while (!engine.awaitPlan()) {
        }
        device.grant(1);
        for (const auto* ids : {&live, &timeline})
            for (const Id& id : *ids) {
                const auto* instance = device.pool.find(id);
                REQUIRE(instance);
                REQUIRE(instance->processing());
            }
        const auto resets = [&](const std::vector<Id>& ids) {
            std::vector<std::uint32_t> out;
            for (const Id& id : ids) out.push_back(device.pool.find(id)->resets());
            return out;
        };
        const auto since = [](const std::vector<std::uint32_t>& now,
                              const std::vector<std::uint32_t>& then) {
            std::vector<std::uint32_t> out;
            for (std::size_t i = 0; i < now.size(); ++i) out.push_back(now[i] - then[i]);
            return out;
        };
        const auto liveBefore = resets(live), timelineBefore = resets(timeline);
        engine.play();
        for (int k = 0; k < 400 && !engine.transport().playing; ++k) device.step(1);
        REQUIRE(engine.transport().playing);
        device.step(8);
        CHECK(since(resets(timeline), timelineBefore) == std::vector<std::uint32_t>{1, 1});
        CHECK(since(resets(live), liveBefore) == std::vector<std::uint32_t>{0, 0});
        const auto livePlaying = resets(live), timelinePlaying = resets(timeline);
        engine.pause();
        device.grant(1);
        for (int k = 0; k < 400 && engine.transport().playing; ++k) device.step(1);
        REQUIRE_FALSE(engine.transport().playing);
        device.step(8);
        CHECK(since(resets(timeline), timelinePlaying) == std::vector<std::uint32_t>{1, 1});
        CHECK(since(resets(live), livePlaying) == std::vector<std::uint32_t>{0, 0});
        const auto timelineStopped = resets(timeline);
        engine.pause();
        device.grant(1);
        const auto done = [&] { return since(resets(live), livePlaying)[0] > 0; };
        for (int k = 0; k < 400 && !done(); ++k) device.step(1);
        device.step(8);
        CHECK(since(resets(timeline), timelineStopped) == std::vector<std::uint32_t>{1, 1});
        CHECK(since(resets(live), livePlaying) == std::vector<std::uint32_t>{1, 1});
        device.open();
        engine.stop();
        CHECK(engine.processErrors() == 0);
        CHECK(engine.lastStopOnAudioThread());
    }
}

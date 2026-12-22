// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Thread placement and priorities, and the live workers.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <semaphore>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#if defined(__linux__)
#include <sched.h>
#include <sys/resource.h>
#endif

#include <supple/audio/audio_file.h>
#include <supple/base/thread.h>
#include <supple/engine/realtime.h>
#include <supple/host/bridge.h>
#include <supple/test/result.h>

#include "../../../clap-host/tests/lifecycle_gate.h"
#include "engine_test_access.h"
#include "playback/native_cpus.h"
#include "playback/native_threads.h"
#include "realtime/live_workers.h"
#include "realtime/realtime_support.h"

using namespace supple;
using namespace supple::engine;

using model::Id;
using model::kMaster;

namespace {

model::Session parallelLive(unsigned liveTracks) {
    auto base = synthSession(-18, "com.suppleaudio.test.gain", 8);
    model::EditTxn edit(base, 2);
    auto project = edit.project();
    project.setConsole9(true);
    project.seed = 82735;
    edit.setProject(project);
    unsigned count = 0;
    for (const auto& track : base.tracks) {
        if (track.id == kMaster || count++ >= liveTracks) continue;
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

using Kind = ThreadPolicy::Kind;

constexpr ThreadPolicy kNormal{Kind::Normal, 0};

// A paced dummy device whose callback reports `reported`; its own thread stays
// normal (the engine only reads the callback's policy).
struct ReportingBackend : DummyBackend {
    explicit ReportingBackend(ThreadPolicy policy)
        : DummyBackend({.mode = Mode::Thread, .paced = true}), reported(policy) {}
    ThreadPolicy callbackPolicy() override { return reported; }
    ThreadPolicy reported;
};

#if defined(__linux__)
rlim_t softLimit(int resource) {
    rlimit limit{};
    REQUIRE(::getrlimit(resource, &limit) == 0);
    return limit.rlim_cur;
}

// Lowers a soft limit for the scope (process-local; restorable up to the hard limit).
struct LimitScope {
    int resource;
    rlimit saved{};
    LimitScope(int r, rlim_t value) : resource(r) {
        REQUIRE(::getrlimit(resource, &saved) == 0);
        rlimit lowered = saved;
        lowered.rlim_cur = std::min(value, saved.rlim_max);
        REQUIRE(::setrlimit(resource, &lowered) == 0);
    }
    ~LimitScope() { ::setrlimit(resource, &saved); }
};

int allowedCpus() {
    cpu_set_t set;
    CPU_ZERO(&set);
    REQUIRE(::sched_getaffinity(0, sizeof(set), &set) == 0);
    return CPU_COUNT(&set);
}

// Whether this process may run `threads` background threads real-time at `priority`.
bool mayElevate(int threads, int priority) {
    return softLimit(RLIMIT_RTTIME) == RLIM_INFINITY &&
           softLimit(RLIMIT_RTPRIO) >= static_cast<rlim_t>(priority) &&
           threads + 2 <= allowedCpus();
}

// The policy the background pool and renderer ask for at `priority`.
ThreadPolicy elevated(int priority) { return {Kind::Fifo, priority}; }

#else
// Off Linux the pool asks for the platform's high policy, with no priority
// levels or rlimits (Engine::start): only the two-free-CPUs rule refuses it.
bool mayElevate(int threads, int) { return threads + 2 <= static_cast<int>(allowedCpuCount()); }

ThreadPolicy elevated(int) { return {Kind::High, 0}; }

#endif
// Whether the engine warned that its background threads run normal, `because`.
[[maybe_unused]] bool warnsNormal(const Engine& engine, std::string_view because) {
    for (const auto& w : engine.warnings())
        if (w.find("background audio threads run at normal priority") != std::string::npos &&
            w.find(because) != std::string::npos)
            return true;
    return false;
}

}  // namespace

TEST_CASE("live multiprocessing: exact offline output with frontier and all-live graphs" *
          doctest::description("rt")) {
    for (unsigned live : {4u, 8u}) {
        const auto session = parallelLive(live);
        auto offlinePool = makePool();
        const auto offline =
            renderOffline(session, offlinePool, {.startSeconds = 0, .endSeconds = 0.25}).value();
        for (bool ahead : {false, true})
            for (int helpers : {0, 1, 2, 7}) {
                INFO("live " << live << " ahead " << ahead << " helpers " << helpers);
                auto [pool, media, backend, engine] =
                    ManualRig({.anticipative = ahead, .workers = helpers},
                              {.blockSize = 128, .inputs = 2}, {.captureFrames = 12288});
                CHECK(engine.liveHelpers() ==
                      std::min(static_cast<unsigned>(helpers), detail::LiveWorkers::maxHelpers()));
                REQUIRE(engine.load(session));
                engine.play();
                if (ahead)
                    runAhead(engine, backend, 96, 128);
                else
                    backend.run(96);
                engine.stop();
                CHECK(engine.processErrors() == 0);
                CHECK(engine.anticipationMisses() == 0);
                CHECK(engine.lastStopOnAudioThread());
                for (unsigned c = 0; c < 2; ++c)
                    CHECK(maxDiff(backend.capture().channels[c], engine.outputLatency(),
                                  offline.audio.channels[c], 12000) == 0.0);
            }
    }
}

TEST_CASE("live multiprocessing: delayed departure protects plans during transport edits" *
          doctest::description("rt")) {
    // Same sequence with and without preemption must have exactly the same state
    // and audio. The gate is released by the test, never by an elapsed deadline.
    for (bool ahead : {false, true}) {
        audio::AudioData reference;
        for (bool delayed : {false, true}) {
            struct Gate {
                std::atomic<bool> enabled{false}, claimed{false}, joining{false};
                std::binary_semaphore entered{0}, resume{0};
            } gate;
            auto [pool, media, backend, engine] =
                ManualRig({.anticipative = ahead, .workers = 3}, {.blockSize = 128, .inputs = 2},
                          {.captureFrames = 128 * 12});
            EngineTestAccess::liveHooks(
                engine, {[](void* p, detail::LiveWorkers::Event event) {
                             auto& g = *static_cast<Gate*>(p);
                             // Ensure this tiny job has a helper
                             // inside it before the caller can
                             // close it. No scheduling deadline.
                             if (event == detail::LiveWorkers::Event::Published && g.enabled.load())
                                 while (!g.claimed.load()) rt::relax();
                             if (event == detail::LiveWorkers::Event::Leave && g.enabled.load() &&
                                 !g.claimed.exchange(true)) {
                                 g.entered.release();
                                 g.resume.acquire();
                             }
                             if (event == detail::LiveWorkers::Event::JoinWait) g.joining = true;
                         },
                         &gate});
            auto session = parallelLive(8);
            REQUIRE(engine.load(session));
            engine.play();
            if (ahead) REQUIRE(engine.awaitRendered(4096));
            backend.run(1);
            // Stall a helper with completed DSP but retained job/plan ownership.
            gate.enabled = delayed;
            gate.joining = false;
            std::atomic<bool> returned{false};
            std::thread cycle([&] {
                backend.run(1);
                returned = true;
            });
            if (delayed) {
                gate.entered.acquire();
                while (!gate.joining.load()) std::this_thread::yield();
                CHECK_FALSE(returned.load());
            } else
                cycle.join();
            engine.pause();
            engine.seek(0.125);
            engine.setLoop(0.125, 0.129, true);  // non-block-aligned wrap
            model::EditTxn edit(session, 3);
            edit.modify<model::Track>(Id{model::Kind::Track, 1},
                                      [](model::Track& t) { t.volumeDb = -21; });
            const auto& point = *session.tempo.begin();
            edit.put(point.id, *point.value);  // force a plan reload
            REQUIRE(engine.load(edit.commit().value()));
            engine.service();
            if (delayed) {
                CHECK(EngineTestAccess::plans(engine) >= 2);
                CHECK_FALSE(returned.load());
                gate.resume.release();
                cycle.join();
            }
            if (ahead) REQUIRE(engine.awaitPlan());
            backend.run(1);  // acknowledge pause/seek/plan
            if (ahead) REQUIRE(engine.awaitRendered(0));
            engine.play();
            if (ahead) REQUIRE(engine.awaitRendered(4096));
            backend.run(9);
            engine.stop();
            CHECK(engine.lastStopOnAudioThread());
            CHECK(engine.processErrors() == 0);
            if (!delayed)
                reference = backend.capture();
            else
                CHECK(backend.capture().channels == reference.channels);
        }
    }
}

TEST_CASE("live multiprocessing: scheduling failure is serial and survives plan reloads") {
    struct RefusingBackend : DummyBackend {
        RefusingBackend() : DummyBackend({.mode = Mode::Manual, .captureFrames = 256}) {}
        Status prepareLiveThread(std::thread::native_handle_type) override {
            return Error("engine.live_threads", "test denied scheduling", {},
                         "test corrective hint");
        }
    } backend;
    auto pool = makePool();
    MediaCache media;
    Engine engine(pool, media, {.anticipative = false, .workers = 1});
    REQUIRE(engine.start(backend, {.blockSize = 128}));
    CHECK(engine.liveHelpers() == 0);
    REQUIRE(engine.load(parallelLive(8)));
    REQUIRE(engine.warnings().size() == 1);
    CHECK(engine.warnings()[0].find("test corrective hint") != std::string::npos);
    engine.play();
    backend.run(1);
    REQUIRE(engine.load(parallelLive(4)));
    CHECK(engine.warnings().size() == 1);
    backend.run(1);
    engine.stop();
    CHECK(engine.processErrors() == 0);
}

// The names the OS shows (native_threads.h: /proc on Linux, Mach thread info
// on macOS, GetThreadDescription on Windows), as a debugger or crash report does.
TEST_CASE("the engine's threads carry their role names, as the OS shows them") {
    DummyBackend backend({.mode = DummyBackend::Mode::Thread, .paced = true});
    auto pool = makePool();
    MediaCache media;
    Engine engine(pool, media, {.workers = 2});
    REQUIRE(engine.start(backend, {.blockSize = 128}));
    REQUIRE(engine.liveHelpers() == 2);
    const std::set<std::string> want = {"audio-dummy", "audio-render", "audio-bg-1",
                                        "audio-bg-2",  "audio-live-1", "audio-live-2"};
    auto named = [&] {
        const auto names = supple::test::osThreadNames();
        return std::includes(names.begin(), names.end(), want.begin(), want.end());
    };
    // Each thread names itself as it starts; the deadline only bounds a failure.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!named() && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK(named());
    engine.stop();
}

TEST_CASE("the automatic live pool honours the device workgroup width on the first job") {
    struct Device : DummyBackend {
        Device() : DummyBackend({}) {}
        // Step this device between checks so the callback's demand is safe to inspect.
        bool ownsThread() const override { return true; }
        CpuPlacement recommendation{};
        Result<CpuPlacement> placeLiveThreads(const LiveThreads& threads) override {
            CHECK(threads.automatic);
            return recommendation;
        }
    } backend;
    auto pool = makePool();
    MediaCache media;
    const auto session = synthSession(-30, nullptr, 16);
    auto firstJob = [&](CpuPlacement placement) {
        backend.recommendation = placement;
        Engine engine(pool, media, {.anticipative = false});
        REQUIRE(engine.start(backend, {.blockSize = 64}));
        REQUIRE(engine.load(session));
        engine.play();
        backend.run(1);
        const auto helpers = EngineTestAccess::liveDemand(engine);
        if (engine.liveHelpers() && placement.method == CpuPlacement::Method::System)
            CHECK(helpers > 0);
        engine.stop();
        return helpers;
    };
    const auto ordinary = firstJob({});
    CHECK(firstJob({CpuPlacement::Method::Workgroup, 0}) == 0);
    CHECK(firstJob({CpuPlacement::Method::Workgroup, 1}) == std::min(ordinary, 1u));
    CHECK(firstJob({CpuPlacement::Method::Ideal, 1}) == ordinary);
}

TEST_CASE("CPU placement runs once before publication, respects opt-out and fails safely") {
    struct BackendProbe : ReportingBackend {
        BackendProbe() : ReportingBackend(kNormal) {}
        unsigned calls = 0, configured = 0;
        bool fail = false;
        Status prepareLiveThread(std::thread::native_handle_type) override {
            ++configured;
            return okStatus();
        }
        Result<CpuPlacement> placeLiveThreads(const LiveThreads& threads) override {
            ++calls;
            CHECK_FALSE(threads.automatic);
            CHECK(threads.helpers.size() == configured);
            if (fail)
                return Error("engine.cpu_placement", "test rollback failure", {}, "check affinity");
            return CpuPlacement{CpuPlacement::Method::Hybrid, configured};
        }
    };
    for (bool enabled : {false, true}) {
        auto pool = makePool();
        MediaCache media;
        BackendProbe backend;
        for (bool fail : {false, true}) {
            Engine engine(pool, media, {.workers = 1, .hybridScheduling = enabled});
            backend.fail = fail;
            backend.configured = 0;
            REQUIRE(engine.start(backend, {.blockSize = 128}));
            CHECK(backend.calls == (enabled ? (fail ? 2 : 1) : 0));
            const auto placement = engine.scheduling().placement;
            const bool applied = enabled && !fail;
            CHECK(placement.method ==
                  (applied ? CpuPlacement::Method::Hybrid : CpuPlacement::Method::System));
            CHECK(placement.preferredLiveHelpers == (applied ? backend.configured : 0));
            CHECK(engine.liveHelpers() == (enabled && fail ? 0 : backend.configured));
            REQUIRE(engine.load(parallelLive(2)));
            if (enabled && fail)
                CHECK(std::ranges::any_of(engine.warnings(), [](const auto& warning) {
                    return warning.find("test rollback failure") != std::string::npos;
                }));
            engine.stop();
            CHECK(engine.scheduling().placement.method == CpuPlacement::Method::System);
        }
    }
}

TEST_CASE("background threads run real-time below a real-time callback (ADR-0026)") {
    auto pool = makePool();
    MediaCache media;
    struct Case {
        ThreadPolicy callback;
        int expected;  // the background priority
    };
    const std::array<Case, 3> cases = {Case{{Kind::Fifo, 83}, Engine::kBackgroundPriority},
                                       Case{{Kind::RoundRobin, 40}, Engine::kBackgroundPriority},
                                       Case{{Kind::Fifo, 5}, 4}};
    for (const Case& c : cases) {
        CAPTURE(c.callback.priority);
        ReportingBackend backend(c.callback);
        Engine engine(pool, media, {.workers = 2});
        REQUIRE(engine.start(backend, {.blockSize = 128}));
        const Engine::Scheduling& s = engine.scheduling();
        CHECK(s.callback == c.callback);
        if (engine.liveHelpers() > 0) CHECK(s.live == kNormal);  // a dummy's stay normal
        if (mayElevate(3, c.expected)) {
            const ThreadPolicy fifo = elevated(c.expected);
            CHECK(s.renderer == fifo);
            CHECK(s.background == fifo);
            CHECK(host::bridgeAudioPolicy() == fifo);
            CHECK(engine.warnings().empty());
        } else {
            MESSAGE("no real-time scheduling permission: the fallback is checked instead");
            CHECK(s.renderer == kNormal);
            CHECK(s.background == kNormal);
            CHECK(engine.warnings().size() == 1);
        }
        REQUIRE(engine.load(parallelLive(2)));  // start warnings stay with plan warnings
        CHECK(engine.warnings().size() == (mayElevate(3, c.expected) ? 0u : 1u));
        engine.stop();
        CHECK(engine.scheduling().renderer == ThreadPolicy{});
        CHECK(engine.scheduling().callback == ThreadPolicy{});
        CHECK(host::bridgeAudioPolicy() == kNormal);
    }
}

TEST_CASE("background threads stay normal under a normal callback or when forced normal") {
    auto pool = makePool();
    MediaCache media;
    {
        DummyBackend backend({.mode = DummyBackend::Mode::Thread, .paced = true});
        Engine engine(pool, media, {.workers = 2});
        REQUIRE(engine.start(backend, {.blockSize = 128}));
        CHECK(engine.scheduling().callback == kNormal);
        CHECK(engine.scheduling().renderer == kNormal);
        CHECK(engine.scheduling().background == kNormal);
        CHECK(engine.warnings().empty());
        engine.stop();
    }
    {
        ReportingBackend backend({Kind::Fifo, 83});
        Engine engine(pool, media, {.workers = 2, .background = EngineOptions::Background::Normal});
        REQUIRE(engine.start(backend, {.blockSize = 128}));
        CHECK(engine.scheduling().renderer == kNormal);
        CHECK(engine.scheduling().background == kNormal);
        CHECK(engine.warnings().empty());
        engine.stop();
    }
    {
        // Not anticipative: no renderer or background pool to schedule.
        ReportingBackend backend({Kind::Fifo, 83});
        Engine engine(pool, media, {.anticipative = false, .workers = 2});
        REQUIRE(engine.start(backend, {.blockSize = 128}));
        CHECK(engine.scheduling().renderer == ThreadPolicy{});
        CHECK(engine.scheduling().background == ThreadPolicy{});
        CHECK(host::bridgeAudioPolicy() == kNormal);
        engine.stop();
    }
}

TEST_CASE("forced background policies apply for benchmarks, within the same checks") {
    auto pool = makePool();
    MediaCache media;
    DummyBackend backend({.mode = DummyBackend::Mode::Thread, .paced = true});
    Engine engine(
        pool, media,
        {.workers = 2, .background = EngineOptions::Background::Fifo, .backgroundPriority = 3});
    REQUIRE(engine.start(backend, {.blockSize = 128}));
    if (mayElevate(3, 3)) {  // forced even under a normal callback
        CHECK(engine.scheduling().renderer == elevated(3));
        CHECK(engine.scheduling().background == elevated(3));
    } else {
        CHECK(engine.scheduling().renderer == kNormal);
        CHECK(engine.warnings().size() == 1);
    }
    engine.stop();
}

// The cases above size their pools to need five CPUs; native CI's runners have
// three (macOS) and four (Windows). Default pools leave exactly two CPUs free, so
// this one takes the elevated path on any machine with three, macOS's
// self-applied one included (the renderer's alone on three, with no helpers).
TEST_CASE("default pools run real-time below a real-time callback with three CPUs or more") {
    const int cpus = static_cast<int>(allowedCpuCount());
    const int threads = (cpus > 3 ? cpus - 3 : 0) + 1;  // the helpers and the renderer
    if (cpus < 3 || !mayElevate(threads, Engine::kBackgroundPriority)) {
        MESSAGE("no real-time scheduling permission or fewer than three CPUs");
        return;
    }
    auto pool = makePool();
    MediaCache media;
    ReportingBackend backend({Kind::Fifo, 83});
    Engine engine(pool, media);  // default (Automatic) pools
    REQUIRE(engine.start(backend, {.blockSize = 128}));
    CHECK(engine.scheduling().renderer == elevated(Engine::kBackgroundPriority));
    // `background` is the helpers' policy: on three CPUs the pool has none.
    CHECK(engine.scheduling().background ==
          (threads > 1 ? elevated(Engine::kBackgroundPriority) : ThreadPolicy{}));
    CHECK(engine.warnings().empty());
    REQUIRE(engine.load(parallelLive(2)));
    CHECK(engine.warnings().empty());
    engine.stop();
    CHECK(engine.scheduling().renderer == ThreadPolicy{});
}

// Not on macOS, which has no CPU affinity. Linux restricts the starting
// thread, Windows the process (native_cpus.h): what allowedCpuCount reads.
#if defined(__linux__) || defined(_WIN32)
TEST_CASE("under a restricted CPU mask the default pools fit it and stay real-time") {
    const std::vector<int> cpus = supple::test::allowedCpuList();
    if (cpus.size() < 4) {
        MESSAGE("fewer than four allowed CPUs: no smaller mask to try");
        return;
    }
    // One CPU fewer than allowed, as taskset or a cpuset would give. Sized
    // from every online core, the default pool would exceed the cap.
    const std::size_t n = cpus.size() - 1;
    auto pool = makePool();
    MediaCache media;
    bool restricted = false, started = false, elevated = false, capWarning = true;
    unsigned live = 0;
    ThreadPolicy renderer, background;
    std::thread([&] {
        const supple::test::CpuRestriction only(cpus, n);
        restricted = only.ok();
        ReportingBackend backend({Kind::Fifo, 83});
        Engine engine(pool, media);  // default (Automatic) pools
        started = engine.start(backend, {.blockSize = 128}).ok();
        if (!started) return;
        live = engine.liveHelpers();
        renderer = engine.scheduling().renderer;
        background = engine.scheduling().background;
        capWarning = warnsNormal(engine, "allowed CPUs");
        elevated = mayElevate(static_cast<int>(n) - 2, Engine::kBackgroundPriority);
        engine.stop();
    }).join();
    REQUIRE(restricted);
    REQUIRE(started);
    CHECK(live <= n - 1);
    CHECK_FALSE(capWarning);
    if (elevated) {
        CHECK(renderer == ::elevated(Engine::kBackgroundPriority));
        // `background` is the helpers' policy: a default pool on three CPUs
        // has none (a four-CPU machine, such as native CI's Windows runner).
        CHECK(background == (n > 3 ? renderer : ThreadPolicy{}));
    }
}

#endif
// Linux only: real-time elevation limits are RLIMIT_RTPRIO/RLIMIT_RTTIME.
#if defined(__linux__)
TEST_CASE("background elevation refusals keep every background thread normal and warn") {
    auto pool = makePool();
    MediaCache media;
    const ThreadPolicy callback{Kind::Fifo, 83};
    SUBCASE("the pool would leave fewer than two CPUs to the system") {
        ReportingBackend backend(callback);
        Engine engine(pool, media, {.workers = allowedCpus()});
        REQUIRE(engine.start(backend, {.blockSize = 128}));
        CHECK(engine.scheduling().renderer == kNormal);
        CHECK(engine.scheduling().background == kNormal);
        // A zero RT priority limit is refused before the CPU cap (ADR-0026).
        CHECK(warnsNormal(engine, softLimit(RLIMIT_RTPRIO) < 1 ? "RLIMIT_RTPRIO" : "allowed CPUs"));
        engine.stop();
    }
    SUBCASE("no real-time priority within RLIMIT_RTPRIO") {
        LimitScope rtprio(RLIMIT_RTPRIO, 0);
        ReportingBackend backend(callback);
        Engine engine(pool, media, {.workers = 2});
        REQUIRE(engine.start(backend, {.blockSize = 128}));
        CHECK(engine.scheduling().renderer == kNormal);
        CHECK(engine.scheduling().background == kNormal);
        CHECK(warnsNormal(engine, "RLIMIT_RTPRIO"));
        CHECK(host::bridgeAudioPolicy() == kNormal);
        engine.stop();
    }
    SUBCASE("a finite real-time CPU time limit") {
        LimitScope rttime(RLIMIT_RTTIME, 200000);
        ReportingBackend backend(callback);
        Engine engine(pool, media, {.workers = 2});
        REQUIRE(engine.start(backend, {.blockSize = 128}));
        CHECK(engine.scheduling().renderer == kNormal);
        CHECK(engine.scheduling().background == kNormal);
        if (softLimit(RLIMIT_RTPRIO) >= 1 && allowedCpus() >= 5)
            CHECK(warnsNormal(engine, "RLIMIT_RTTIME"));
        engine.stop();
    }
}

#endif

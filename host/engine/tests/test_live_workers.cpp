// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The live pool (ADR-0024): exact-once dependencies and claim/close lifetime.
#include <doctest/doctest.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <random>
#include <semaphore>
#include <thread>
#include <utility>
#include <vector>

#include "live_workers.h"
#include "supple/diagctx/table.h"
#include "supple/host/clap_host.h"

using namespace supple::engine::detail;

namespace {
// Registered threads of `role` in this process's execution table, by worker number.
std::vector<unsigned> registered(supple::diagctx::ThreadRole role) {
    std::vector<unsigned> numbers;
    for (const auto& slot : supple::diagctx::table().threads) {
        const auto id = slot.id.load(std::memory_order_acquire);
        if (id == 0 || id == supple::diagctx::kClaiming) continue;
        const auto info = supple::diagctx::slotInfo(slot.info.load(std::memory_order_relaxed));
        if (info.role == role) numbers.push_back(info.ordinal);
    }
    std::sort(numbers.begin(), numbers.end());
    return numbers;
}
// Threads register as they start, a moment after the constructor returns: wait on that
// state (no clock) until `count` have.
bool awaitRegistered(supple::diagctx::ThreadRole role, std::size_t count) {
    for (long spin = 0; spin < 200'000'000L; ++spin) {
        if (registered(role).size() == count) return true;
        std::this_thread::yield();
    }
    return false;
}
}  // namespace

namespace {

struct Run {
    std::vector<std::vector<std::uint32_t>> deps;
    std::unique_ptr<std::atomic<int>[]> done;  // times each task ran
    std::atomic<int> violations{0};
    int spin = 0;
    std::thread::id caller = std::this_thread::get_id();
    std::uint32_t serialFrom = UINT32_MAX;
};

// Brute force for graphs under 64 tasks. Each bit identifies a predecessor
// reachable by any path. A gap ends the candidate serial chain.
std::uint32_t expectedTail(const Run& r) {
    REQUIRE(r.deps.size() < 64);
    std::uint64_t before[64]{};
    std::uint32_t cut = 0;
    for (std::uint32_t i = 0; i < r.deps.size(); ++i) {
        for (auto dep : r.deps[i]) before[i] |= before[dep] | (std::uint64_t{1} << dep);
        if (before[i] != (std::uint64_t{1} << i) - 1) cut = i + 1;
    }
    return cut;
}

void task(void* ctx, std::uint32_t t) SUPPLE_RT {
    auto* r = static_cast<Run*>(ctx);
    if (t >= r->serialFrom && std::this_thread::get_id() != r->caller) ++r->violations;
    for (std::uint32_t d : r->deps[t])
        if (r->done[d].load(std::memory_order_acquire) != 1) r->violations.fetch_add(1);
    // Unsigned, so the sum wraps: a long spin overflows an int (UBSan).
    volatile unsigned sink = 0;
    for (int i = 0; i < r->spin; ++i) sink = sink + static_cast<unsigned>(i);  // overlap tasks
    r->done[t].fetch_add(1, std::memory_order_release);
}

}  // namespace

TEST_CASE("live pool: runs every task once, after its dependencies") {
    std::mt19937 rng(7);
    for (unsigned helpers : {0u, 1u, 3u, 7u}) {
        LiveWorkers workers(helpers);
        CHECK(workers.helpers() == helpers);
        for (int graph = 0; graph < 125; ++graph) {
            Run r;
            const std::uint32_t n = 1 + rng() % 58;
            r.deps.resize(n);
            for (std::uint32_t i = 1; i < n; ++i)
                for (std::uint32_t k = rng() % 4; k > 0; --k) r.deps[i].push_back(rng() % i);
            if (graph % 2 != 0) {  // join every branch, then a chain with extra edges
                r.deps.emplace_back();
                for (std::uint32_t i = 0; i < n; ++i) r.deps.back().push_back(i);
                for (unsigned j = rng() % 5; j > 0; --j) {
                    r.deps.push_back({static_cast<std::uint32_t>(r.deps.size() - 1),
                                      static_cast<std::uint32_t>(rng() % n)});
                }
            }
            r.serialFrom = expectedTail(r);
            r.spin = static_cast<int>(rng() % 2000);
            TaskGraph g;
            g.build(r.deps);
            REQUIRE(g.serialFrom == r.serialFrom);
            for (int rep = 0; rep < 5; ++rep) {  // a graph is reused block after block
                r.done = std::make_unique<std::atomic<int>[]>(g.size());
                workers.run(g, &task, &r);
                for (std::uint32_t i = 0; i < g.size(); ++i) REQUIRE(r.done[i].load() == 1);
            }
            CHECK(r.violations.load() == 0);
        }
    }
}

namespace {
// Counts helpers' parks (LiveWorkers::Event::Park).
LiveWorkers::Hooks countParks(std::atomic<int>& parks) {
    LiveWorkers::Hooks hooks;
    hooks.context = &parks;
    hooks.event = [](void* c, LiveWorkers::Event e) {
        if (e == LiveWorkers::Event::Park) static_cast<std::atomic<int>*>(c)->fetch_add(1);
    };
    return hooks;
}
// A task that holds a blocking bridged wait, as a late-answering bridged call
// counts one (ADR-0085), until `until` holds or a bound of iterations passes.
template <typename Until>
void blockLikeABridgedCall(Until until) SUPPLE_RT {
    const supple::host::LiveBridgeBlocked blocked;
    for (long i = 0; i < 100'000'000 && !until(); ++i) supple::rt::relax();
}
}  // namespace

TEST_CASE("live pool: idle helpers park while a bridged call blocks, and run its successors") {
    // ADR-0085. Task 0 blocks as a bridged call does; tasks 1 to 3 wait on
    // it, so the job's idle helpers find nothing ready and park. Task 0's
    // wait ends only once one has parked, and its end must wake them.
    std::atomic<int> parks{0};
    LiveWorkers workers(3, countParks(parks));
    struct Ctx {
        Run run;
        std::atomic<int>* parks;
    } ctx;
    ctx.parks = &parks;
    ctx.run.deps = {{}, {0}, {0}, {0}};
    TaskGraph g;
    g.build(ctx.run.deps);
    REQUIRE(g.parallelism >= 3);  // two helpers join: one is idle whoever runs task 0
    for (int rep = 0; rep < 20; ++rep) {
        parks.store(0);
        ctx.run.done = std::make_unique<std::atomic<int>[]>(4);
        workers.run(
            g,
            [](void* c, std::uint32_t t) SUPPLE_RT {
                auto* x = static_cast<Ctx*>(c);
                if (t == 0) blockLikeABridgedCall([x]() SUPPLE_RT { return x->parks->load() > 0; });
                task(&x->run, t);
            },
            &ctx);
        REQUIRE(parks.load() > 0);
        for (int i = 0; i < 4; ++i) REQUIRE(ctx.run.done[i].load() == 1);
        CHECK(ctx.run.violations.load() == 0);
    }
}

TEST_CASE("live pool: helpers never park in a job without blocked bridged calls") {
    // In-process work is unchanged by ADR-0085: helpers idle behind a long
    // task spin, as ADR-0024 has them.
    std::atomic<int> parks{0};
    LiveWorkers workers(3, countParks(parks));
    Run r;
    r.deps = {{}, {0}, {0}, {0}};
    r.spin = 2'000'000;
    TaskGraph g;
    g.build(r.deps);
    for (int rep = 0; rep < 5; ++rep) {
        r.done = std::make_unique<std::atomic<int>[]>(4);
        workers.run(g, &task, &r);
        for (int i = 0; i < 4; ++i) REQUIRE(r.done[i].load() == 1);
    }
    CHECK(parks.load() == 0);
}

TEST_CASE("live pool: helpers that park while bridged calls block still run every task once") {
    // Some tasks block as bridged calls do, briefly, so helpers park and are
    // woken by pushes and by waits' ends in every order (also under TSan and
    // rtsan).
    std::atomic<int> parks{0};
    std::mt19937 rng(11);
    for (unsigned helpers : {1u, 3u, 7u}) {
        LiveWorkers workers(helpers, countParks(parks));
        for (int graph = 0; graph < 40; ++graph) {
            Run r;
            const std::uint32_t n = 1 + rng() % 40;
            r.deps.resize(n);
            for (std::uint32_t i = 1; i < n; ++i)
                for (std::uint32_t k = rng() % 3; k > 0; --k) r.deps[i].push_back(rng() % i);
            r.spin = static_cast<int>(rng() % 20000);
            const std::uint32_t every = 1 + rng() % 4;  // every n-th task blocks
            struct Ctx {
                Run* run;
                std::uint32_t every;
            } ctx{&r, every};
            TaskGraph g;
            g.build(r.deps);
            for (int rep = 0; rep < 5; ++rep) {
                r.done = std::make_unique<std::atomic<int>[]>(n);
                workers.run(
                    g,
                    [](void* c, std::uint32_t t) SUPPLE_RT {
                        auto* x = static_cast<Ctx*>(c);
                        if (t % x->every == 0) {
                            int left = x->run->spin;
                            blockLikeABridgedCall([&left]() SUPPLE_RT { return --left < 0; });
                        }
                        task(x->run, t);
                    },
                    &ctx);
                for (std::uint32_t i = 0; i < n; ++i) REQUIRE(r.done[i].load() == 1);
            }
            CHECK(r.violations.load() == 0);
        }
    }
    CHECK(parks.load() > 0);  // the path ran
}

TEST_CASE("live pool: a helper leaves once every task is claimed; the callback stays") {
    // Hold the helper until the callback takes task 0. It must finish task 1
    // and leave while the callback is still in a simulated blocked call.
    struct Gate {
        std::atomic<bool> holding{false}, ran{false}, left{false}, parked{false};
        bool finishedInCall = false;
    } gate;
    LiveWorkers pool(1, {[](void* p, LiveWorkers::Event e) {
                             auto& g = *static_cast<Gate*>(p);
                             if (e == LiveWorkers::Event::Entered)
                                 while (!g.holding.load()) supple::rt::relax();
                             if (e == LiveWorkers::Event::Leave) g.left = true;
                             if (e == LiveWorkers::Event::Park) g.parked = true;
                         },
                         &gate});
    TaskGraph pair;
    pair.build({{}, {}});
    REQUIRE(pair.parallelism == 2);
    for (int rep = 0; rep < 4; ++rep) {  // the queue head moves on every run
        gate.holding = gate.ran = gate.left = gate.parked = false;
        gate.finishedInCall = false;
        pool.run(
            pair,
            [](void* p, std::uint32_t t) SUPPLE_RT {
                auto& g = *static_cast<Gate*>(p);
                if (t == 1) {
                    g.ran = true;
                    return;
                }
                g.holding = true;
                blockLikeABridgedCall([&g]() SUPPLE_RT { return g.left || g.parked; });
                g.finishedInCall = g.left && g.ran;
            },
            &gate);
        CHECK(gate.finishedInCall);
        CHECK_FALSE(gate.parked);
    }
}

TEST_CASE("live pool: an empty graph and a chain") {
    LiveWorkers workers(3);
    TaskGraph empty;
    empty.build({});
    workers.run(empty, &task, nullptr);  // returns at once
    Run r;
    r.deps = {{}, {0}, {1}, {2}, {3}};
    TaskGraph g;
    g.build(r.deps);
    r.done = std::make_unique<std::atomic<int>[]>(5);
    workers.run(g, &task, &r);
    CHECK(r.violations.load() == 0);
    for (int i = 0; i < 5; ++i) CHECK(r.done[i].load() == 1);
}

TEST_CASE("live pool: preempted claim and departure retain graph and context") {
    for (auto pause : {LiveWorkers::Event::Claimed, LiveWorkers::Event::Leave}) {
        struct Gate {
            LiveWorkers::Event pause;
            std::atomic<bool> claimed{false}, held{false}, joining{false};
            std::binary_semaphore entered{0}, resume{0};
        } gate{pause};
        LiveWorkers pool(7, {[](void* p, LiveWorkers::Event e) {
                                 auto& x = *static_cast<Gate*>(p);
                                 if (e == x.pause && !x.claimed.exchange(true)) {
                                     x.held = true;
                                     x.entered.release();
                                     x.resume.acquire();
                                 }
                                 // Force an actual claim before the caller can
                                 // complete this otherwise tiny graph.
                                 if (e == LiveWorkers::Event::Published)
                                     while (!x.held.load()) supple::rt::relax();
                                 if (e == LiveWorkers::Event::JoinWait) x.joining.store(true);
                             },
                             &gate});
        Run r;
        r.deps = {{}, {}, {0, 1}};
        r.done = std::make_unique<std::atomic<int>[]>(3);
        auto graph = std::make_unique<TaskGraph>();
        graph->build(r.deps);
        std::atomic<bool> returned{false};
        std::thread submit([&] {
            pool.run(*graph, task, &r);
            returned = true;
        });
        gate.entered.acquire();
        while (!gate.joining.load()) std::this_thread::yield();
        CHECK_FALSE(returned.load());
        gate.resume.release();
        submit.join();
        CHECK(returned.load());
        for (unsigned i = 0; i < 3; ++i) CHECK(r.done[i] == 1);
        graph.reset();
        for (unsigned width : {8u, 1u, 2u, 16u, 4u}) {
            Run next;
            next.deps.resize(width);
            next.done = std::make_unique<std::atomic<int>[]>(width);
            TaskGraph replacement;
            replacement.build(next.deps);
            pool.run(replacement, task, &next);
            for (unsigned i = 0; i < width; ++i) CHECK(next.done[i] == 1);
        }
    }
}

TEST_CASE("live pool: a helper delayed before claiming cannot retain a closed job") {
    struct Gate {
        std::atomic<bool> first{true};
        std::atomic<unsigned> enteredJobs{0}, missedJobs{0};
        std::binary_semaphore entered{0}, resume{0}, parked{0};
    } gate;
    LiveWorkers pool(1, {[](void* p, LiveWorkers::Event e) {
                             auto& x = *static_cast<Gate*>(p);
                             if (e == LiveWorkers::Event::Join && x.first.exchange(false)) {
                                 x.entered.release();
                                 x.resume.acquire();
                             }
                             if (e == LiveWorkers::Event::Entered) ++x.enteredJobs;
                             if (e == LiveWorkers::Event::Missed) ++x.missedJobs;
                             if (e == LiveWorkers::Event::Idle && !x.first.load())
                                 x.parked.release();
                         },
                         &gate});
    auto r = std::make_unique<Run>();
    r->deps = {{}, {}, {0, 1}};
    r->done = std::make_unique<std::atomic<int>[]>(3);
    auto graph = std::make_unique<TaskGraph>();
    graph->build(r->deps);
    std::thread submit([&] { pool.run(*graph, task, r.get()); });
    gate.entered.acquire();
    // No clock threshold: joining the caller before releasing the helper
    // proves it can return while that helper is preempted before its claim.
    submit.join();
    for (unsigned i = 0; i < 3; ++i) CHECK(r->done[i] == 1);
    graph.reset();
    r.reset();
    gate.resume.release();
    gate.parked.acquire();  // late claim/check/decrement has finished
    CHECK(gate.enteredJobs == 0);
    CHECK(gate.missedJobs == 1);
}

TEST_CASE("live pool: an old wake may claim the next open job") {
    struct Gate {
        std::atomic<bool> first{true}, nextPublished{false}, nextEntered{false};
        unsigned publications = 0;  // caller only
        std::binary_semaphore entered{0}, resume{0};
    } gate;
    LiveWorkers pool(1, {[](void* p, LiveWorkers::Event e) {
                             auto& x = *static_cast<Gate*>(p);
                             if (e == LiveWorkers::Event::Join && x.first.exchange(false)) {
                                 x.entered.release();
                                 x.resume.acquire();
                             }
                             if (e == LiveWorkers::Event::Entered) x.nextEntered = true;
                             if (e == LiveWorkers::Event::Published && ++x.publications == 2) {
                                 x.nextPublished = true;
                                 while (!x.nextEntered.load()) supple::rt::relax();
                             }
                         },
                         &gate});
    {
        TaskGraph graph;
        graph.build({{}, {}});
        pool.run(graph, [](void*, std::uint32_t) {}, nullptr);
        gate.entered.acquire();
    }  // retire the first graph before permitting its wake to claim anything
    Run next;
    next.deps = {{}, {}, {0, 1}};
    next.done = std::make_unique<std::atomic<int>[]>(3);
    TaskGraph replacement;
    replacement.build(next.deps);
    std::thread submit([&] { pool.run(replacement, task, &next); });
    // Wait for publication, not elapsed time, before releasing the old wake.
    // The callback's Published hook waits for the helper to enter this job.
    while (!gate.nextPublished.load()) std::this_thread::yield();
    gate.resume.release();
    submit.join();
    CHECK(gate.nextEntered.load());
    CHECK(next.violations == 0);
    for (unsigned i = 0; i < 3; ++i) CHECK(next.done[i] == 1);
}

TEST_CASE("live pool: publication before parking is not lost; chains wake nobody") {
    struct Gate {
        std::atomic<bool> first{true};
        std::atomic<unsigned> joins{0}, calls{0};
        std::binary_semaphore entered{0}, resume{0}, parked{0};
    } gate;
    LiveWorkers pool(1, {[](void* p, LiveWorkers::Event e) {
                             auto& x = *static_cast<Gate*>(p);
                             if (e == LiveWorkers::Event::Idle && x.first.exchange(false)) {
                                 x.entered.release();
                                 x.resume.acquire();
                             }
                             if (e == LiveWorkers::Event::Join) ++x.joins;
                             if (e == LiveWorkers::Event::Idle && x.joins.load() != 0)
                                 x.parked.release();
                         },
                         &gate});
    gate.entered.acquire();
    TaskGraph chain;
    chain.build({{}, {0}, {1}});
    auto count = [](void* p, std::uint32_t) { ++static_cast<Gate*>(p)->calls; };
    pool.run(chain, count, &gate);
    CHECK(gate.calls == 3);
    CHECK(gate.joins == 0);
    TaskGraph parallel;
    parallel.build({{}, {}});
    std::thread submit([&] { pool.run(parallel, count, &gate); });
    submit.join();
    // Publication already happened; the helper hasn't entered futex wait yet.
    gate.resume.release();
    gate.parked.acquire();
    CHECK(gate.joins == 1);
    CHECK(gate.calls == 5);
}

TEST_CASE("live pool: a delayed node publishes state once before its dependent") {
    struct State {
        std::atomic<bool> rootEntered{false}, helperJoined{false}, resume{false};
        int rootState = 0, dependentState = 0;
        std::atomic<unsigned> roots{0};
    } state;
    LiveWorkers pool(1, {[](void* p, LiveWorkers::Event e) {
                             if (e == LiveWorkers::Event::Entered)
                                 static_cast<State*>(p)->helperJoined = true;
                         },
                         &state});
    TaskGraph graph;
    graph.build({{}, {}, {0, 1}});
    std::atomic<bool> returned{false};
    std::thread submit([&] {
        pool.run(
            graph,
            [](void* p, std::uint32_t taskIndex) SUPPLE_RT {
                auto& s = *static_cast<State*>(p);
                if (taskIndex == 0) {
                    s.rootEntered = true;
                    while (!s.resume.load()) supple::rt::relax();
                    s.rootState = 123;
                }
                if (taskIndex < 2)
                    ++s.roots;
                else
                    s.dependentState = s.rootState + static_cast<int>(s.roots.load());
            },
            &state);
        returned = true;
    });
    while (!state.rootEntered.load() || !state.helperJoined.load()) std::this_thread::yield();
    CHECK_FALSE(returned.load());
    state.resume = true;
    submit.join();
    CHECK(state.roots == 2);
    CHECK(state.dependentState == 125);
}

TEST_CASE("live pool: each helper registers as a numbered audio thread and releases its slot") {
    using supple::diagctx::ThreadRole;
    constexpr auto role = ThreadRole::AudioLive;
    CHECK(registered(role).empty());
    {
        LiveWorkers workers(3);
        REQUIRE(awaitRegistered(role, 3));
        CHECK(registered(role) == std::vector<unsigned>{1, 2, 3});
    }
    CHECK(registered(role).empty());  // the pool joined its threads, so their slots are free
}

TEST_CASE("live pool: the serial tail runs on the callback once helpers are released") {
    // Tasks 2 and 3 end unordered branches, so they must still run at once:
    // each waits for the other to start. Tail task 4 (and 5, 6) waits for
    // the helper to leave: a helper must not stay in the job for the tail.
    struct Ctx {
        Run run;
        std::atomic<bool> entered{false}, left{false};
        std::atomic<bool> started[2]{};
        std::atomic<bool> met{true}, released{true};
    } ctx;
    LiveWorkers pool(1, {[](void* p, LiveWorkers::Event e) {
                             auto& x = *static_cast<Ctx*>(p);
                             if (e == LiveWorkers::Event::Entered) x.entered = true;
                             if (e == LiveWorkers::Event::Leave) x.left = true;
                             // The helper is in the job before any task runs.
                             if (e == LiveWorkers::Event::Published)
                                 while (!x.entered.load()) supple::rt::relax();
                         },
                         &ctx});
    ctx.run.deps = {{}, {}, {0}, {1}, {2, 3}, {4}, {5, 0}};
    TaskGraph g;
    g.build(ctx.run.deps);
    REQUIRE(g.serialFrom == 4);
    ctx.run.serialFrom = g.serialFrom;
    for (int rep = 0; rep < 8; ++rep) {
        ctx.run.done = std::make_unique<std::atomic<int>[]>(7);
        ctx.entered = ctx.left = false;
        ctx.started[0] = ctx.started[1] = false;
        pool.run(
            g,
            [](void* p, std::uint32_t t) SUPPLE_RT {
                auto& x = *static_cast<Ctx*>(p);
                auto waitFor = [](const std::atomic<bool>& flag) SUPPLE_RT {
                    for (long i = 0; i < 100'000'000 && !flag.load(); ++i) supple::rt::relax();
                    return flag.load();
                };
                if (t == 2 || t == 3) {
                    x.started[t - 2] = true;
                    if (!waitFor(x.started[3 - t])) x.met = false;
                }
                if (t == 4 && !waitFor(x.left)) x.released = false;
                task(&x.run, t);
            },
            &ctx);
        for (std::uint32_t i = 0; i < 7; ++i) REQUIRE(ctx.run.done[i].load() == 1);
    }
    CHECK(ctx.met.load());
    CHECK(ctx.released.load());
    CHECK(ctx.run.violations.load() == 0);
}

namespace {
// A live mix: `count` independent strips of `weight` each beyond their task
// (TaskGraph::prefixWeight; `bridged` of them with a bridged stage), then a
// master that reads them all.
std::vector<std::vector<std::uint32_t>> stripDeps(std::uint32_t count) {
    std::vector<std::vector<std::uint32_t>> deps(count + 1);
    for (std::uint32_t i = 0; i < count; ++i) deps[count].push_back(i);
    return deps;
}
void strips(TaskGraph& g, std::uint32_t count, std::uint32_t weight = 1,
            std::uint32_t bridged = 0) {
    g.build(stripDeps(count));
    g.prefixWeight = count * weight;
    g.prefixBridged = bridged;
}
// `count` callbacks, each a job on `g` then its time as `percent` of its
// period; the level they leave.
unsigned callbacks(LiveDemand& d, const TaskGraph& g, unsigned cap, int percent,
                   std::uint32_t count) {
    for (std::uint32_t i = 0; i < count; ++i) {
        (void)d.select(g, cap);
        d.endCallback(std::int64_t{percent} * 10'000, 1'000'000);  // of a 1 ms period
    }
    return d.level();
}
}  // namespace

TEST_CASE("live demand: a graph's static cost seeds its helpers, within its caps") {
    LiveDemand d;
    d.enable(true);
    TaskGraph g;
    for (std::uint32_t small : {8u, 32u, 64u}) {  // Gain 8, 32, 64, Yarrow 32: serial
        LiveDemand fresh;
        strips(g, small);
        CHECK(fresh.select(g, 7) == 0);
    }
    strips(g, 128);  // 128 strips of one plug-in: one helper
    CHECK(d.select(g, 7) == 1);
    LiveDemand large;
    strips(g, 512);
    CHECK(large.select(g, 7) == 6);
    LiveDemand capped;
    CHECK(capped.select(g, 3) == 3);  // never above the pool's or the graph's width
    // Blocking bridged calls keep their concurrency, whatever the cost.
    LiveDemand bridged;
    strips(g, 4, 1, 4);
    CHECK(bridged.select(g, 7) == 3);
    LiveDemand narrow;
    CHECK(narrow.select(g, 1) == 1);
    // Two chains: two bridged tasks can block at once, not four.
    LiveDemand chains;
    g.build({{}, {}, {0}, {1}, {2, 3}});
    REQUIRE(g.parallelism == 2);
    REQUIRE(g.serialFrom == 4);
    g.prefixWeight = 4;
    g.prefixBridged = 4;
    CHECK(chains.select(g, 7) == 1);
}

// What plan_prepare's weigh gives a strip of an instrument and two effects:
// a weight per stage, 28 more for the instrument.
constexpr std::uint32_t kSynthStrip = 3 + 28;

TEST_CASE("live demand waits for sustained pressure before adding a slower helper") {
    using Method = supple::engine::CpuPlacement::Method;
    TaskGraph g;
    strips(g, 7, kSynthStrip);
    for (bool elevated : {false, true}) {
        LiveDemand d;
        d.enable(elevated, {Method::Hybrid, 5});
        CHECK(d.select(g, 6) == 1);
        const int threshold = elevated ? 28 : 40;
        REQUIRE(callbacks(d, g, 6, threshold + 1, 4 * LiveDemand::kGrowAfter) == 5);
        // Neither two stalls nor scattered note attacks carry into a later window.
        CHECK(callbacks(d, g, 6, 120, 2) == 5);
        CHECK(callbacks(d, g, 6, threshold, LiveDemand::kWindow - 2) == 5);
        for (unsigned i = 0; i < 16; ++i) {
            CHECK(callbacks(d, g, 6, 70, 1) == 5);
            CHECK(callbacks(d, g, 6, 20, 7) == 5);
        }
        CHECK(callbacks(d, g, 6, threshold + 1, 16) == 5);
        CHECK(callbacks(d, g, 6, threshold + 1, 1) == 6);
    }

    // An ideal processor is only a hint. The OS can still move any helper.
    LiveDemand hinted;
    hinted.enable(true, {Method::Ideal, 5});
    CHECK(callbacks(hinted, g, 6, 35, LiveDemand::kWindow) == 6);

    // Heavy cold starts and parallel bridge calls can use all the helpers.
    // If few tracks sound, retire only the extra helpers at moderate load.
    for (bool bridged : {false, true}) {
        LiveDemand initial;
        initial.enable(true, {Method::Hybrid, 5});
        strips(g, bridged ? 8 : 40, bridged ? 1 : kSynthStrip, bridged ? 8 : 0);
        CHECK(initial.select(g, 7) == 7);
        constexpr auto quiet = LiveDemand::kWindow * LiveDemand::kHold;
        CHECK(callbacks(initial, g, 7, 29, 17) == 7);  // one busy window at capacity
        CHECK(callbacks(initial, g, 7, 28, quiet) == (bridged ? 7 : 6));
        CHECK(callbacks(initial, g, 7, 20, 2 * quiet) == (bridged ? 7 : 5));
        if (!bridged) {
            // Adding one instrument to a mostly silent session keeps the
            // measured width. Doubling the load still scales it back up.
            strips(g, 41, kSynthStrip);
            CHECK(initial.select(g, 7) == 5);
            strips(g, 82, kSynthStrip);
            CHECK(initial.select(g, 7) == 7);
            strips(g, 40, kSynthStrip);
            CHECK(initial.select(g, 7) == 7);  // previously saturated
        }
    }
}

TEST_CASE("live demand recruits extra helpers for periodic deadline overruns") {
    LiveDemand d;
    d.enable(true, {supple::engine::CpuPlacement::Method::Hybrid, 5});
    TaskGraph g;
    strips(g, 25, kSynthStrip);
    REQUIRE(d.select(g, 7) == 5);
    // Processing one hop in eight callbacks. Two stalls don't trigger a
    // spill, and a callback exactly at budget isn't an overrun.
    for (int peak : {120, 120, 100}) {
        CHECK(callbacks(d, g, 7, peak, 1) == 5);
        CHECK(callbacks(d, g, 7, 10, 7) == 5);
    }
    CHECK(callbacks(d, g, 7, 120, 1) == 6);
    // Each new level starts with a clean window.
    CHECK(callbacks(d, g, 7, 120, 2) == 6);
    CHECK(callbacks(d, g, 7, 10, LiveDemand::kWindow - 2) == 6);
    CHECK(callbacks(d, g, 7, 120, LiveDemand::kGrowAfter - 1) == 6);
    CHECK(callbacks(d, g, 7, 120, 1) == 7);
}

TEST_CASE("the workgroup recommendation bounds automatic CPU work and preserves bridge width") {
    TaskGraph g;
    for (unsigned preferred : {0u, 2u, 8u}) {
        CAPTURE(preferred);
        LiveDemand d;
        d.enable(true, {supple::engine::CpuPlacement::Method::Workgroup, preferred});
        strips(g, 64, kSynthStrip);
        const unsigned limit = std::min(preferred, 7u);
        CHECK(d.select(g, 7) == limit);
        strips(g, 16, 1, 5);
        CHECK(d.select(g, 7) == 4);
        CHECK(callbacks(d, g, 7, 90, 5 * LiveDemand::kGrowAfter) == std::max(4u, limit));
        CHECK(d.select(g, 1) == 1);
        strips(g, 16);
        CHECK(callbacks(d, g, 7, 90, 10 * LiveDemand::kGrowAfter) == limit);
    }
}

TEST_CASE("live demand: instruments seed helpers from the first callback; effects do not") {
    TaskGraph g;
    for (std::uint32_t tracks : {8u, 24u, 32u}) {  // effects alone stay serial
        LiveDemand d;
        strips(g, tracks, 3);
        CHECK(d.select(g, 7) == 0);
    }
    const std::pair<std::uint32_t, unsigned> seeds[] = {{4, 0},  {5, 1},  {8, 1}, {12, 2},
                                                        {24, 4}, {32, 6}, {40, 7}};
    for (auto [tracks, helpers] : seeds) {
        LiveDemand d;
        d.enable(true);
        strips(g, tracks, kSynthStrip);
        CAPTURE(tracks);
        CHECK(d.select(g, 7) == helpers);
        CHECK(d.select(g, 3) == std::min(helpers, 3u));  // the graph changed: within the cap
    }
    // An instrument's weight never overflows the rescale, and the cap holds.
    LiveDemand huge;
    g.build(stripDeps(64));
    g.prefixWeight = UINT32_MAX;
    CHECK(huge.select(g, 7) == 7);
    TaskGraph light;
    strips(light, 8);
    CHECK(huge.select(light, 7) == 0);
    CHECK(huge.select(g, 7) == 7);
}

TEST_CASE("live demand: an instrument edit rescales the level; removing them scales it down") {
    LiveDemand d;
    d.enable(true);
    TaskGraph synths;
    strips(synths, 24, kSynthStrip);
    REQUIRE(d.select(synths, 7) == 4);
    REQUIRE(callbacks(d, synths, 7, 30, LiveDemand::kGrowAfter) == 5);
    // One instrument fewer: one strip of effects alone. The level carries.
    TaskGraph edited;
    edited.build(stripDeps(24));
    edited.prefixWeight = 23 * kSynthStrip + 3;
    CHECK(d.select(edited, 7) == 5);
    // A second instrument on one track: the measured level carries too.
    edited.prefixWeight = 24 * kSynthStrip + 1 + 28;
    CHECK(d.select(edited, 7) == 5);
    // Every instrument removed: the level scales down to a helper, which
    // sustained low use then removes.
    TaskGraph effects;
    strips(effects, 24, 3);
    CHECK(d.select(effects, 7) == 1);
    const std::uint32_t hold = LiveDemand::kHold * LiveDemand::kWindow;
    CHECK(callbacks(d, effects, 7, 10, hold - 1) == 1);
    CHECK(callbacks(d, effects, 7, 10, 1) == 0);
    // And back: the instruments seed their helpers again.
    CHECK(d.select(synths, 7) == 4);
}

TEST_CASE("live demand: sustained pressure adds a helper at a time; a spike adds none") {
    LiveDemand d;
    d.enable(true);
    TaskGraph g;
    strips(g, 128);
    REQUIRE(d.select(g, 7) == 1);
    // One spike a window, the rest between the thresholds: nothing changes.
    for (int window = 0; window < 6; ++window) {
        CHECK(callbacks(d, g, 7, 95, 1) == 1);
        CHECK(callbacks(d, g, 7, 20, LiveDemand::kWindow - 1) == 1);
    }
    // Over 28% of the period, a high p99: one more helper after kGrowAfter
    // callbacks, and one more after as many again.
    CHECK(callbacks(d, g, 7, 30, LiveDemand::kGrowAfter - 1) == 1);
    CHECK(callbacks(d, g, 7, 30, 1) == 2);
    CHECK(callbacks(d, g, 7, 30, LiveDemand::kGrowAfter) == 3);
    CHECK(callbacks(d, g, 7, 99, 10 * LiveDemand::kGrowAfter) == 7);  // the cap holds
    // Normal-priority helpers need more pressure.
    LiveDemand normal;
    normal.enable(false);
    REQUIRE(normal.select(g, 7) == 1);
    CHECK(callbacks(normal, g, 7, 35, 3 * LiveDemand::kWindow) == 1);
    CHECK(callbacks(normal, g, 7, 45, LiveDemand::kGrowAfter) == 2);
}

TEST_CASE("live demand: sustained low use removes a helper slowly; a rebound slows the next") {
    LiveDemand d;
    d.enable(true);
    TaskGraph g;
    strips(g, 512);
    REQUIRE(d.select(g, 7) == 6);
    const std::uint32_t hold = LiveDemand::kHold * LiveDemand::kWindow;
    CHECK(callbacks(d, g, 7, 10, hold - 1) == 6);
    CHECK(callbacks(d, g, 7, 10, 1) == 5);
    // Between the thresholds nothing moves, however long.
    CHECK(callbacks(d, g, 7, 20, 4 * hold) == 5);
    // A removal undone in the next window doubles the quiet time for the next.
    CHECK(callbacks(d, g, 7, 10, hold) == 4);
    CHECK(callbacks(d, g, 7, 30, LiveDemand::kGrowAfter) == 5);
    CHECK(callbacks(d, g, 7, 10, 2 * hold - 1) == 5);
    CHECK(callbacks(d, g, 7, 10, 1) == 4);
    // Never below the blocking bridged width.
    LiveDemand bridged;
    bridged.enable(true);
    strips(g, 4, 1, 3);
    REQUIRE(bridged.select(g, 7) == 2);
    CHECK(callbacks(bridged, g, 7, 1, 20 * hold) == 2);
}

TEST_CASE("live demand: a new graph rescales the level and gathers evidence afresh") {
    LiveDemand d;
    d.enable(true);
    TaskGraph g;
    strips(g, 128);
    REQUIRE(d.select(g, 7) == 1);
    REQUIRE(callbacks(d, g, 7, 30, 2 * LiveDemand::kGrowAfter) == 3);
    // One high callback before an edit and one after are two windows' spikes.
    CHECK(callbacks(d, g, 7, 20, 20) == 3);
    CHECK(callbacks(d, g, 7, 95, 1) == 3);
    TaskGraph edited;
    strips(edited, 130);
    CHECK(callbacks(d, edited, 7, 95, 1) == 3);  // the level carries
    CHECK(callbacks(d, edited, 7, 20, LiveDemand::kGrowAfter) == 3);
    // A far lighter graph falls to its own seed, and back.
    TaskGraph light;
    strips(light, 8);
    CHECK(d.select(light, 7) == 0);
    CHECK(d.select(g, 7) == 1);
}

namespace {
// Counts helpers' joins (LiveWorkers::Event::Join).
LiveWorkers::Hooks countJoins(std::atomic<int>& joins) {
    LiveWorkers::Hooks hooks;
    hooks.context = &joins;
    hooks.event = [](void* c, LiveWorkers::Event e) {
        if (e == LiveWorkers::Event::Join) static_cast<std::atomic<int>*>(c)->fetch_add(1);
    };
    return hooks;
}
bool awaitJoins(const std::atomic<int>& joins, int count) {
    for (long spin = 0; spin < 200'000'000L && joins.load() < count; ++spin)
        std::this_thread::yield();
    return joins.load() == count;
}
}  // namespace

TEST_CASE("live pool: Auto runs light jobs on the callback and adds a helper under pressure") {
    std::atomic<int> joins{0};
    LiveWorkers pool(3, countJoins(joins));
    pool.enableAuto();
    Run r;
    r.deps = stripDeps(32);
    TaskGraph g;
    strips(g, 32);
    r.serialFrom = g.serialFrom;
    auto cycle = [&](int percent) {
        r.done = std::make_unique<std::atomic<int>[]>(g.size());
        const unsigned chosen = pool.run(g, &task, &r);
        for (std::uint32_t i = 0; i < g.size(); ++i) REQUIRE(r.done[i].load() == 1);
        pool.endCallback(std::int64_t{percent} * 10'000, 1'000'000);
        return chosen;
    };
    for (std::uint32_t i = 0; i < LiveDemand::kWindow; ++i) CHECK(cycle(10) == 0);
    CHECK(joins.load() == 0);  // nothing woken: no helper can have joined
    // Over either threshold, later callbacks' jobs take one helper.
    for (std::uint32_t i = 0; i < LiveDemand::kGrowAfter; ++i) CHECK(cycle(60) == 0);
    CHECK(cycle(10) == 1);
    CHECK(awaitJoins(joins, 1));
    CHECK(r.violations.load() == 0);
    // Without Auto (an explicit count) a job takes every helper it can use,
    // whatever the callbacks report.
    LiveWorkers fixed(3);
    CHECK_FALSE(fixed.demand().enabled());
    for (int i = 0; i < 4; ++i) {
        r.done = std::make_unique<std::atomic<int>[]>(g.size());
        CHECK(fixed.run(g, &task, &r) == 3);
        fixed.endCallback(10'000, 1'000'000);
    }
}

namespace {
bool isLiveHelper(std::uint16_t ordinal) {
    const auto self = supple::diagctx::findThread(supple::diagctx::currentThreadId());
    return self.role == supple::diagctx::ThreadRole::AudioLive && self.ordinal == ordinal;
}
}  // namespace

TEST_CASE("live pool: a wake left from a wider job does not widen the next") {
    // Helper 2 is held before its claim on a job that chose two helpers; the
    // next chooses one. Released while that one is open, helper 2 misses it.
    struct Gate {
        std::atomic<bool> held{false}, narrow{false}, published{false}, decided{false};
        std::atomic<int> entered{0};
        std::binary_semaphore holding{0}, resume{0};
    } gate;
    LiveWorkers pool(2,
                     {[](void* p, LiveWorkers::Event e) {
                          auto& x = *static_cast<Gate*>(p);
                          if (e == LiveWorkers::Event::Published && x.narrow.load()) {
                              x.published = true;
                              while (!x.decided.load()) supple::rt::relax();
                          }
                          // Thread ID lookup can issue a syscall. These three events
                          // belong to the helper loop outside its audio job.
                          if (e != LiveWorkers::Event::Join && e != LiveWorkers::Event::Entered &&
                              e != LiveWorkers::Event::Missed)
                              return;
                          if (!isLiveHelper(2)) return;
                          if (e == LiveWorkers::Event::Join && !x.held.exchange(true)) {
                              x.holding.release();
                              x.resume.acquire();
                          }
                          if (x.narrow.load() && e == LiveWorkers::Event::Entered) ++x.entered;
                          if (x.narrow.load() &&
                              (e == LiveWorkers::Event::Entered || e == LiveWorkers::Event::Missed))
                              x.decided = true;
                      },
                      &gate});
    REQUIRE(awaitRegistered(supple::diagctx::ThreadRole::AudioLive, 2));
    {
        TaskGraph wide;
        wide.build({{}, {}, {}});
        CHECK(pool.run(wide, [](void*, std::uint32_t) {}, nullptr) == 2);
        gate.holding.acquire();
    }  // retired before the held wake may claim anything
    Run next;
    next.deps = {{}, {}, {0, 1}};
    next.done = std::make_unique<std::atomic<int>[]>(3);
    TaskGraph narrow;
    narrow.build(next.deps);
    gate.narrow = true;
    unsigned chosen = 0;
    std::thread submit([&] { chosen = pool.run(narrow, task, &next); });
    // Release it once the narrow job is open, which then waits for its choice.
    while (!gate.published.load()) std::this_thread::yield();
    gate.resume.release();
    submit.join();
    CHECK(chosen == 1);
    CHECK(gate.decided.load());
    CHECK(gate.entered.load() == 0);
    CHECK(next.violations == 0);
    for (unsigned i = 0; i < 3; ++i) CHECK(next.done[i] == 1);
}

namespace {
// A list that a job's tasks share (drainShared, as Engine::resetOwned's
// resets): each item records how often and by which thread it was taken.
// With `split`, an item waits until the caller and a helper have each taken
// one, so both take part however the threads are scheduled.
struct SharedList {
    static constexpr std::size_t kItems = 64;
    std::atomic<std::size_t> next{0};
    std::atomic<int> times[kItems]{};
    std::thread::id by[kItems]{};
    std::thread::id caller = std::this_thread::get_id();
    bool split = false;
    std::atomic<bool> callerTook{false}, helperTook{false};
};
void takeShared(void* context, std::uint32_t) SUPPLE_RT {
    auto& list = *static_cast<SharedList*>(context);
    drainShared(list.next, SharedList::kItems, [&](std::size_t i) SUPPLE_RT {
        const std::thread::id self = std::this_thread::get_id();
        list.times[i].fetch_add(1, std::memory_order_relaxed);
        list.by[i] = self;
        (self == list.caller ? list.callerTook : list.helperTook).store(true);
        // On state only: a thread waits holding one task, and the eight
        // strips leave the caller one, so both sides come.
        while (list.split && !(list.callerTook.load() && list.helperTook.load()))
            supple::rt::relax();
    });
}
}  // namespace

TEST_CASE("live pool: a job's tasks share one list, each item taken once, by caller and helpers") {
    // Eight strips and their master (a serial tail): the first task a thread
    // runs takes the list's items in turn; the rest find it empty. With
    // helpers the caller and a helper each take some; without, the caller
    // takes all, the same items once.
    TaskGraph g;
    g.build(stripDeps(8));
    REQUIRE(g.parallelism >= 4);
    for (unsigned helpers : {0u, 1u, 3u}) {
        INFO("helpers " << helpers);
        LiveWorkers workers(helpers);
        for (int rep = 0; rep < 8; ++rep) {
            SharedList list;
            list.split = helpers > 0;
            CHECK(workers.run(g, &takeShared, &list) == helpers);
            CHECK(list.next.load() >= SharedList::kItems);
            std::size_t byCaller = 0;
            for (std::size_t i = 0; i < SharedList::kItems; ++i) {
                REQUIRE(list.times[i].load() == 1);
                if (list.by[i] == list.caller) ++byCaller;
            }
            if (helpers == 0) {
                CHECK(byCaller == SharedList::kItems);
            } else {
                CHECK(byCaller > 0);
                CHECK(byCaller < SharedList::kItems);
            }
        }
    }
}

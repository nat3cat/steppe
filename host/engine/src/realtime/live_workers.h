// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Callback-only fork-join executor (ADR-0024). The background Workers pool
// parks within jobs and must never be called from the device callback.
#pragma once

#include <climits>

#include "playback/workers.h"
#include "realtime/thread_startup.h"
#include "supple/base/result.h"
#include "supple/engine/backend.h"
#include "supple/host/bridge_live.h"

namespace supple::engine::detail {

// The Auto helper count: how many helpers a job wakes, from its graph's
// static cost (TaskGraph::prefixWeight, prefixBridged) and the measured time
// of callbacks that have ended. Plain state the callback owns (enable() runs
// on main before the pool is published): no clock, atomics, loops or graph
// references. It seeds a graph serial unless it is heavy, adds one helper
// under pressure (sustained before expanding beyond the fast cores), and
// removes one after quiet windows, never below the blocking bridged width.
class LiveDemand {
  public:
    static constexpr std::uint32_t kWindow = 128;    // callbacks per p99 estimate
    static constexpr std::uint32_t kGrowAfter = 16;  // the fewest before adding a helper
    static constexpr unsigned kHold = 4;             // quiet windows before removing one

    // Main thread, before publication. `elevated`: real-time helpers, which
    // join sooner, so less pressure adds one. A workgroup limits CPU width,
    // while the Linux fast-core count guides growth and retirement.
    void enable(bool elevated, CpuPlacement placement = {});
    bool enabled() const { return enabled_; }
    // Callback: the helpers for a job on `g`, of `cap` (> 0) it could use.
    unsigned select(const TaskGraph& g, unsigned cap) SUPPLE_RT;
    // Callback, once after its last job: its time and its period.
    void endCallback(std::int64_t elapsedNs, std::int64_t budgetNs) SUPPLE_RT;
    unsigned level() const { return level_; }  // the callback's (or a test's)

  private:
    struct Shape {
        std::uint32_t tasks = 0, weight = 0, bridged = 0, parallelism = 0;
        unsigned cap = 0;
        bool operator==(const Shape&) const = default;
    };
    Shape shape_;  // the last job's, by value
    bool enabled_ = false;
    bool measured_ = false;  // this callback ran a job with a choice
    bool rebound_ = false;   // a helper was removed and no window has passed since
    std::int64_t upPercent_ = 0;
    unsigned level_ = 0, floor_ = 0, ceiling_ = 0;
    unsigned workgroupLimit_ = UINT_MAX, fastHelpers_ = UINT_MAX;
    unsigned hold_ = kHold, quiet_ = 0;                        // quiet windows needed, and in a row
    std::uint32_t seen_ = 0, high_ = 0, busy_ = 0, late_ = 0;  // this window's callbacks
    void clearWindow() SUPPLE_RT { seen_ = high_ = busy_ = late_ = 0; }
};

// A job whose tasks share one list (Engine::Impl::resetOwned): each task a thread
// runs takes the indices of [0, n) left at `next` in turn, so each goes to
// one thread, and the first task run takes all that are left. Once none is
// left, a task only reads `next`. Relaxed: run() orders the job's work.
template <class Each>
void drainShared(std::atomic<std::size_t>& next, std::size_t n, Each&& each) SUPPLE_RT {
    if (next.load(std::memory_order_relaxed) >= n) return;
    for (std::size_t i = next.fetch_add(1, std::memory_order_relaxed); i < n;
         i = next.fetch_add(1, std::memory_order_relaxed))
        each(i);
}

class LiveWorkers {
  public:
    using Fn = Workers::Fn;
    // Test seams: Join precedes the claim; Claimed precedes the open check;
    // Entered/Leave surround job access; Missed: the job was closed or chose
    // fewer helpers. Published/JoinWait run on the caller.
    // Park: a helper is about to wait within a job, which it does only while
    // one of the job's bridged calls blocks (ADR-0085).
    enum class Event { Join, Claimed, Entered, Leave, Missed, Idle, Published, JoinWait, Park };
    struct Hooks {
        void (*event)(void*, Event) = nullptr;
        void* context = nullptr;
    };
    explicit LiveWorkers(unsigned helpers);
    LiveWorkers(unsigned helpers, Hooks hooks, Backend* backend = nullptr);
    Status startupStatus() const { return startupStatus_; }
    ~LiveWorkers();
    LiveWorkers(const LiveWorkers&) = delete;
    LiveWorkers& operator=(const LiveWorkers&) = delete;

    unsigned helpers() const { return static_cast<unsigned>(threads_.size()); }
    // Main thread: the helpers' native handles.
    std::vector<std::thread::native_handle_type> handles() {
        std::vector<std::thread::native_handle_type> out;
        for (auto& t : threads_) out.push_back(t.native_handle());
        return out;
    }
    // Main thread, before publication: CPU capacity and backend RT scheduling.
    static unsigned maxHelpers();
    Status configure(Backend& backend);
    ThreadPolicy policy();  // main thread: the first helper's (None without helpers)
    // Main thread, after configure() and before publication: Auto chooses
    // each job's helpers (LiveDemand). Without it a job takes every helper
    // it can use, as an explicit helper count asks.
    void enableAuto(CpuPlacement placement = {});
    const LiveDemand& demand() const { return demand_; }  // the callback's (or a test's)
    // One callback at a time. No helper can access this job after return.
    // The graph's serial tail (TaskGraph::serialFrom) runs on the callback
    // after the rest, with helpers released. Returns the helpers it chose
    // (0: the caller ran every task).
    unsigned run(TaskGraph& graph, Fn fn, void* context) SUPPLE_RT;
    // The callback, once after its last run(): its time and its period, which
    // Auto weighs for later callbacks' jobs. Nothing without Auto.
    void endCallback(std::int64_t elapsedNs, std::int64_t budgetNs) SUPPLE_RT {
        demand_.endCallback(elapsedNs, budgetNs);
    }

  private:
    void shutDown();
    void loop(unsigned index);
    // `self`: the helper's index, or -1 for the callback (which never parks
    // and never leaves early: it alone waits for every task to finish).
    void help(TaskGraph& graph, Fn fn, void* context, int self) SUPPLE_RT;
    void park(TaskGraph& graph, int self) SUPPLE_RT;
    // Wakes up to `count` parked helpers, or all of them.
    void unpark(int count, bool all) SUPPLE_RT;
    static void bridgeWaitEnded(void* self) SUPPLE_RT;
    void event(Event e) {
        if (hooks_.event) hooks_.event(hooks_.context, e);
    }
    struct alignas(64) Slot {
        std::atomic<std::uint32_t> sequence{0};
        std::atomic<std::uint32_t> park{0};  // bumped to wake it from park()
    };
    std::unique_ptr<Slot[]> slots_;
    ThreadStartup startup_;
    Status startupStatus_;
    Backend* nativeBackend_ = nullptr;
    std::vector<std::thread> threads_;
    Hooks hooks_;
    std::atomic<unsigned> active_{0};
    std::atomic<bool> open_{false};
    std::atomic<bool> quit_{false};
    TaskGraph* job_ = nullptr;
    Fn fn_ = nullptr;
    void* context_ = nullptr;
    // graph.ready.popped() once every task of this job is claimed; published
    // with job_. A helper idle at that point has nothing left to run.
    std::size_t claimed_ = 0;
    // Tasks the job's threads run together: graph.serialFrom, published with
    // job_. The callback runs the rest alone, in order, once these finish.
    std::uint32_t parallelEnd_ = 0;
    // The helpers the job chose, published with job_: only helpers below it
    // enter, so a wake left from a wider job cannot widen this one.
    unsigned width_ = 0;
    LiveDemand demand_;
    // The callback's bridge deadline for this job (ADR-0081), which helpers
    // take for their bridged calls; 0 for none.
    std::int64_t deadline_ = 0;
    // The job's threads' blocking bridged waits (ADR-0085), set on each of
    // them for the job; helpers park only while one blocks.
    host::LiveBridgeWaiters waiters_{.ended = &LiveWorkers::bridgeWaitEnded, .context = this};
    std::atomic<std::uint64_t> parked_{0};  // a bit per parked helper
};

}  // namespace supple::engine::detail

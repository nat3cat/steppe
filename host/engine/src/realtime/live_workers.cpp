// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "realtime/live_workers.h"

#include "supple/host/bridge_live.h"

#include <algorithm>
#include <bit>
#include <string>

#include "supple/base/thread.h"
#include "supple/diagctx/table.h"

#include "supple/engine/realtime.h"

namespace supple::engine::detail {

namespace {
// A graph seeds one helper per this much static weight (prefix tasks plus
// TaskGraph::prefixWeight): 128 strips of one effect seed one, 32 or 64 seed
// none; five strips of an instrument and two effects (32 each) seed one.
constexpr std::uint64_t kWeightPerHelper = 160;
// A callback is high above this share of its period (percent), and busy
// above kBusyPercent. Normal-priority helpers join later, so they need more.
constexpr std::int64_t kUpElevated = 28, kUpNormal = 40, kBusyPercent = 15;
constexpr unsigned kMaxHold = 64;
}  // namespace

void LiveDemand::enable(bool elevated, CpuPlacement placement) {
    enabled_ = true;
    const auto preferred = static_cast<unsigned>(placement.preferredLiveHelpers);
    workgroupLimit_ = placement.method == CpuPlacement::Method::Workgroup ? preferred : UINT_MAX;
    fastHelpers_ = placement.method == CpuPlacement::Method::Hybrid ? preferred : UINT_MAX;
    upPercent_ = elevated ? kUpElevated : kUpNormal;
}

unsigned LiveDemand::select(const TaskGraph& g, unsigned cap) SUPPLE_RT {
    const Shape shape{std::min(g.serialFrom, g.size()), g.prefixWeight, g.prefixBridged,
                      g.parallelism, cap};
    if (shape != shape_) {
        // Another graph: carry the level in proportion to the static weight
        // (an edit keeps it, a far lighter graph falls to its seed), keep the
        // blocking bridged width, and gather evidence afresh.
        const std::uint64_t was = std::uint64_t{shape_.tasks} + shape_.weight;
        const std::uint64_t weight = std::uint64_t{shape.tasks} + shape.weight;
        const std::uint64_t carried = was == 0 ? 0 : (level_ * weight + was / 2) / was;
        auto seed = weight / kWeightPerHelper;
        // A wide graph can settle below its initial estimate when only a
        // few instruments sound. Preserve that saving across small edits.
        // Large increases in cost can still bring extra helpers back via
        // the proportional carry. A fresh or saturated graph seeds in full.
        if (level_ < ceiling_ && was / kWeightPerHelper > fastHelpers_)
            seed = std::min<std::uint64_t>(seed, fastHelpers_);
        const unsigned width = std::min(shape.parallelism, shape.bridged);
        floor_ = std::min(cap, width > 0 ? width - 1 : 0u);
        ceiling_ = std::clamp(workgroupLimit_, floor_, cap);
        level_ = static_cast<unsigned>(
            std::clamp<std::uint64_t>(std::max(seed, carried), floor_, ceiling_));
        shape_ = shape;
        hold_ = kHold;
        quiet_ = 0;
        clearWindow();
        rebound_ = false;
    }
    measured_ = measured_ || ceiling_ > floor_;
    return level_;
}

void LiveDemand::endCallback(std::int64_t elapsedNs, std::int64_t budgetNs) SUPPLE_RT {
    if (!measured_) return;  // no job had a choice: no evidence
    measured_ = false;
    if (budgetNs <= 0) return;
    ++seen_;
    if (elapsedNs > budgetNs) ++late_;
    if (elapsedNs * 100 > budgetNs * upPercent_) ++high_;
    // A wide graph may have few sounding instruments. Let the extra helpers
    // retire once the p99 stays below the real-time growth threshold. The
    // fast group still needs much quieter windows before it shrinks.
    const auto busy = level_ > fastHelpers_ ? kUpElevated : kBusyPercent;
    if (elapsedNs * 100 > budgetNs * busy) ++busy_;
    // Two high callbacks put the window's p99 over the threshold. Beyond
    // the fast cores a new helper can become the last finisher on every
    // note attack. Require sustained pressure (> 1/8 of a window) there.
    // Repeated overruns also count, even when a plug-in only has heavy
    // work once per hop. Two isolated stalls alone never trigger a spill.
    const auto tolerated = level_ >= fastHelpers_ ? kWindow / 8 : 1u;
    if ((high_ > tolerated || late_ > 2) && seen_ >= kGrowAfter) {
        if (rebound_) hold_ = std::min(hold_ * 2, kMaxHold);  // the last removal was one too many
        level_ = std::min(level_ + 1, ceiling_);
        rebound_ = false;
        quiet_ = 0;
        clearWindow();
        return;
    }
    if (seen_ < kWindow) return;
    // A window without pressure. Remove a helper after hold_ in a row whose
    // p99 was at or below the busy threshold.
    quiet_ = busy_ > 1 ? 0 : quiet_ + 1;
    rebound_ = false;
    if (quiet_ >= hold_ && level_ > floor_) {
        --level_;
        quiet_ = 0;
        rebound_ = true;
    }
    clearWindow();
}

LiveWorkers::LiveWorkers(unsigned helpers) : LiveWorkers(helpers, Hooks{}) {}
LiveWorkers::LiveWorkers(unsigned helpers, Hooks hooks, Backend* backend)
    : slots_(std::make_unique<Slot[]>(helpers)),
      startup_(helpers, backend, true),
      nativeBackend_(backend),
      hooks_(hooks) {
    threads_.reserve(helpers);
    try {
        for (unsigned i = 0; i < helpers; ++i)
            threads_.emplace_back([this, i] {
                nameThread("audio-live-" + std::to_string(i + 1));
                (void)diagctx::registerThread(diagctx::ThreadRole::AudioLive,
                                              static_cast<std::uint16_t>(i + 1));
                rt::prefaultStack();  // ADR-0025
                const bool elevated = startup_.enter(i);
                ThreadStartup::Cleanup cleanup{elevated ? nativeBackend_ : nullptr};
                loop(i);
            });
    } catch (...) {
        startup_.cancel();
        shutDown();  // even a partially constructed pool must reap its threads
        throw;
    }
    startupStatus_ = startup_.finish();
}

LiveWorkers::~LiveWorkers() { shutDown(); }

void LiveWorkers::shutDown() {
    // The backend must be stopped before destroying the pool.
    quit_.store(true, std::memory_order_release);
    for (unsigned i = 0; i < helpers(); ++i) {
        slots_[i].sequence.fetch_add(1, std::memory_order_release);
        rt::wake(slots_[i].sequence);
    }
    for (auto& thread : threads_) thread.join();
}

unsigned LiveWorkers::maxHelpers() {
    const unsigned cpus = allowedCpuCount();
    return cpus > 1 ? cpus - 1 : 0;
}

Status LiveWorkers::configure(Backend& backend) {
    SUPPLE_TRY(startupStatus_);
    if (nativeBackend_) return okStatus();
    for (auto& thread : threads_) SUPPLE_TRY(backend.prepareLiveThread(thread.native_handle()));
    return okStatus();
}

ThreadPolicy LiveWorkers::policy() {
    return threads_.empty()                   ? ThreadPolicy{}
           : nativeBackend_ && startupStatus_ ? ThreadPolicy{ThreadPolicy::Kind::High, 0}
                                              : threadPolicy(threads_.front().native_handle());
}

void LiveWorkers::enableAuto(CpuPlacement placement) {
    const ThreadPolicy helper = policy();
    demand_.enable(helper.realtime() || helper.kind == ThreadPolicy::Kind::High, placement);
}

void LiveWorkers::help(TaskGraph& g, Fn fn, void* context, int self) SUPPLE_RT {
    // ADR-0085: an idle helper parks only while one of the job's bridged
    // calls blocks; otherwise (and always in-process) it spins, as before.
    const bool mayPark = self >= 0 && self < 64;
    while (g.remaining.load(std::memory_order_acquire) != 0) {
        std::uint32_t task = 0;
        if (!g.ready.pop(task)) {
            // Once every task is claimed nothing more is pushed, and only
            // their claimers can finish the job: an idle helper leaves rather
            // than spin or park until the last one ends. The callback stays.
            // A stale (smaller) head only means another empty turn.
            if (self >= 0 && g.ready.popped() == claimed_) return;
            if (mayPark && waiters_.blocked.load(std::memory_order_relaxed) != 0) {
                park(g, self);
                continue;
            }
            rt::relax();
            continue;
        }
        fn(context, task);
        int pushed = 0;
        for (std::uint32_t next : g.succ[task]) {
            if (next >= parallelEnd_) break;  // ascending; the callback runs the tail
            if (g.pending[next].fetch_sub(1, std::memory_order_acq_rel) == 1) {
                g.ready.push(next);
                ++pushed;
            }
        }
        // Best effort: a push may miss a helper parking at that moment, which
        // then runs no later than the blocked wait's end (bridgeWaitEnded),
        // while this thread runs what it pushed. In-process, parked_ is never
        // written, and this is one load of an unshared line.
        if (pushed > 0 && parked_.load(std::memory_order_relaxed) != 0) unpark(pushed, false);
        g.remaining.fetch_sub(1, std::memory_order_acq_rel);
    }
}

// A helper parks only while a bridged call blocks, and every blocked call's
// end wakes every parked helper: the helper sets its bit, fences, then reads
// `blocked`; the call decrements `blocked`, fences, then reads the bits
// (LiveBridgeBlocked). Either the helper sees no call blocking and does not
// wait, or the call's end sees its bit. The last task of a job finishes after
// every bridged wait in it has ended, so no helper is parked past the job.
void LiveWorkers::park(TaskGraph& g, int self) SUPPLE_RT {
    const std::uint64_t bit = std::uint64_t{1} << self;
    std::atomic<std::uint32_t>& word = slots_[static_cast<std::size_t>(self)].park;
    parked_.fetch_or(bit, std::memory_order_seq_cst);
    std::atomic_thread_fence(std::memory_order_seq_cst);
    const std::uint32_t seen = word.load(std::memory_order_acquire);
    if (waiters_.blocked.load(std::memory_order_seq_cst) != 0 && g.ready.empty() &&
        g.remaining.load(std::memory_order_acquire) != 0) {
        event(Event::Park);
        // ADR-0085: a helper's wait within a job, only while a bridged call
        // in the job blocks; woken by a push or by that call's end.
        rt::ScopedSanctionedSyscall wait;
        rt::wait(word, seen);
    }
    parked_.fetch_and(~bit, std::memory_order_seq_cst);
}

void LiveWorkers::unpark(int count, bool all) SUPPLE_RT {
    std::uint64_t waiting = parked_.load(std::memory_order_seq_cst);
    while (waiting != 0 && (all || count-- > 0)) {
        const int i = std::countr_zero(waiting);
        waiting &= waiting - 1;
        std::atomic<std::uint32_t>& word = slots_[static_cast<std::size_t>(i)].park;
        word.fetch_add(1, std::memory_order_release);
        rt::wake(word);
    }
}

void LiveWorkers::bridgeWaitEnded(void* self) SUPPLE_RT {
    static_cast<LiveWorkers*>(self)->unpark(0, true);
}

unsigned LiveWorkers::run(TaskGraph& g, Fn fn, void* context) SUPPLE_RT {
    const auto n = g.size();
    if (n == 0) return 0;
    unsigned selected = std::min(helpers(), g.parallelism - 1);
    if (selected > 0 && demand_.enabled()) selected = demand_.select(g, selected);
    if (selected == 0) {
        for (std::uint32_t i = 0; i < n; ++i) fn(context, i);
        return 0;
    }
    // Helpers share tasks [0, end); every root is among them (each tail task
    // waits for all of them). The tail's counters are never touched.
    const std::uint32_t end = std::min(g.serialFrom, n);
    for (std::uint32_t i = 0; i < end; ++i)
        g.pending[i].store(g.preds[i], std::memory_order_relaxed);
    g.remaining.store(end, std::memory_order_relaxed);
    // Every earlier run of this graph (either pool) drained its queue and was
    // joined, so only this job moves the head: once per shared task.
    claimed_ = g.ready.popped() + end;  // wraps with the head (unsigned)
    parallelEnd_ = end;
    width_ = selected;
    for (std::uint32_t i = 0; i < end; ++i)
        if (g.preds[i] == 0) g.ready.push(i);
    job_ = &g;
    fn_ = fn;
    context_ = context;
    deadline_ = host::currentLiveBridgeDeadline();
    // The preceding close/join excludes readers of the old job. A late claim
    // either sees closed and reads no fields, or acquires this publication.
    open_.store(true, std::memory_order_seq_cst);
    for (unsigned i = 0; i < selected; ++i) {
        slots_[i].sequence.fetch_add(1, std::memory_order_release);
        rt::wake(slots_[i].sequence);
    }
    event(Event::Published);
    {
        const host::LiveBridgeWaitScope waits(&waiters_);
        help(g, fn, context, -1);
    }
    // This store/load and the helper's increment/open check form a Dekker
    // handshake: either we see its claim, or it sees closed. Acquire/release
    // alone would let both sides miss each other and retire a job still read.
    open_.store(false, std::memory_order_seq_cst);
    // The tail, while helpers acknowledge. Its inputs were acquired with
    // remaining == 0 above. A helper still in the job only sees remaining
    // == 0 (or a drained queue) and leaves: nothing it reads changes until
    // the join below, and no job is published before it.
    for (std::uint32_t i = end; i < n; ++i) fn(context, i);
    while (active_.load(std::memory_order_seq_cst) != 0) {
        event(Event::JoinWait);
        rt::relax();
    }
    return selected;
}

void LiveWorkers::loop(unsigned index) {
    auto& sequence = slots_[index].sequence;
    std::uint32_t seen = 0;
    for (;;) {
        event(Event::Idle);
        rt::wait(sequence, seen);
        seen = sequence.load(std::memory_order_acquire);
        if (quit_.load(std::memory_order_acquire)) return;
        event(Event::Join);
        active_.fetch_add(1, std::memory_order_seq_cst);
        event(Event::Claimed);
        // Only the helpers the job chose enter it: a wake left from a wider
        // job may still claim this one, within its width.
        if (open_.load(std::memory_order_seq_cst) && index < width_) {
            event(Event::Entered);
            const host::LiveBridgeDeadline deadline(deadline_);
            const host::LiveBridgeWaitScope waits(&waiters_);
            help(*job_, fn_, context_, static_cast<int>(index));
            event(Event::Leave);
        } else {
            // The graph and context may already be gone. An old notification
            // is only a chance to claim an open job it fits, not ownership.
            event(Event::Missed);
        }
        // No job/graph/context access after acknowledgement; the callback can
        // already be publishing a new job or reclaiming the old plan.
        active_.fetch_sub(1, std::memory_order_release);
    }
}

}  // namespace supple::engine::detail

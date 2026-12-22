// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the engine sets and reads for every bridge: scheduling, deadlines, the live scopes of
// its audio threads (ADR-0081) and the timing of calls.
#include "supple/host/bridge_live.h"

#include <algorithm>
#include <chrono>
#include <cmath>

#include "bridge_timing.h"
#include "supple/host/bridge.h"

namespace supple::host {

namespace {
// ThreadPolicy as kind << 8 | priority, read on audio threads.
std::atomic<std::uint32_t> gBridgeAudioPolicy{static_cast<std::uint32_t>(ThreadPolicy::Kind::Normal)
                                              << 8};
std::atomic<std::uint32_t> gLiveBridgeAudioPolicy{
    static_cast<std::uint32_t>(ThreadPolicy::Kind::Normal) << 8};
// The device period in nanoseconds while an engine runs (0: none).
std::atomic<std::uint32_t> gLiveBridgePeriodNs{0};

std::uint32_t pack(ThreadPolicy policy) {
    return static_cast<std::uint32_t>(policy.kind) << 8 |
           static_cast<std::uint32_t>(std::clamp(policy.priority, 0, 99));
}
ThreadPolicy unpack(std::uint32_t packed) SUPPLE_RT {
    return {static_cast<ThreadPolicy::Kind>(packed >> 8), static_cast<int>(packed & 0xff)};
}

std::atomic<int> gBridgeDeadlineMs{2000};

thread_local std::int64_t tLiveDeadline = 0;             // ADR-0081; 0: none
thread_local LiveBridgeWaiters* tLiveWaiters = nullptr;  // ADR-0085
}  // namespace

TimingCounters gTiming[2];
std::atomic<std::uint64_t> gLateCalls{0};

void setBridgeAudioPolicy(ThreadPolicy policy) {
    gBridgeAudioPolicy.store(pack(policy), std::memory_order_relaxed);
}

ThreadPolicy bridgeAudioPolicy() SUPPLE_RT {
    return unpack(gBridgeAudioPolicy.load(std::memory_order_relaxed));
}

int lifecycleDeadlineMs(int deadlineMs) SUPPLE_RT {
    return static_cast<int>(
        std::min<std::int64_t>(5 * std::int64_t(deadlineMs) / 2 + 2000, INT32_MAX));
}
int lifecycleLeftMs(int limitMs, std::int64_t elapsedNs) SUPPLE_RT {
    const std::int64_t left = std::int64_t{limitMs} * 1'000'000 - elapsedNs;
    return left <= 0
               ? 0
               : static_cast<int>(std::min<std::int64_t>((left + 999'999) / 1'000'000, INT32_MAX));
}
void setBridgeDeadlineMs(int ms) {
    gBridgeDeadlineMs.store(std::max(ms, 1), std::memory_order_relaxed);
}
int bridgeDeadlineMs() SUPPLE_RT { return gBridgeDeadlineMs.load(std::memory_order_relaxed); }

void setLiveBridgeAudioPolicy(ThreadPolicy policy, std::uint32_t periodFrames, double sampleRate) {
    gLiveBridgeAudioPolicy.store(pack(policy), std::memory_order_relaxed);
    // A duration, not frames: an oversampled plug-in runs at another rate
    // than the device whose period this is.
    const double ns = periodFrames && sampleRate > 0 ? periodFrames * 1e9 / sampleRate : 0.0;
    gLiveBridgePeriodNs.store(static_cast<std::uint32_t>(std::clamp(
                                  std::llround(ns), 0LL, static_cast<long long>(UINT32_MAX))),
                              std::memory_order_relaxed);
}

ThreadPolicy liveBridgeAudioPolicy() SUPPLE_RT {
    return unpack(gLiveBridgeAudioPolicy.load(std::memory_order_relaxed));
}

std::uint32_t liveBridgePeriodNs() SUPPLE_RT {
    return gLiveBridgePeriodNs.load(std::memory_order_relaxed);
}

LiveBridgeDeadline::LiveBridgeDeadline(std::int64_t steadyNs) SUPPLE_RT : previous_(tLiveDeadline) {
    tLiveDeadline = steadyNs > 0 ? steadyNs : 0;
}
std::int64_t currentLiveBridgeDeadline() SUPPLE_RT { return tLiveDeadline; }
LiveBridgeDeadline::~LiveBridgeDeadline() SUPPLE_RT { tLiveDeadline = previous_; }
LiveBridgeWaitScope::LiveBridgeWaitScope(LiveBridgeWaiters* waiters) SUPPLE_RT
    : previous_(tLiveWaiters) {
    tLiveWaiters = waiters;
}
LiveBridgeWaitScope::~LiveBridgeWaitScope() SUPPLE_RT { tLiveWaiters = previous_; }
LiveBridgeBlocked::LiveBridgeBlocked() SUPPLE_RT : waiters_(tLiveWaiters) {
    if (waiters_) waiters_->blocked.fetch_add(1, std::memory_order_seq_cst);
}
LiveBridgeBlocked::~LiveBridgeBlocked() SUPPLE_RT {
    if (!waiters_) return;
    // The decrement, then a fence, then ended() reads who parked: a helper
    // sets its parked bit, fences and reads `blocked` before it waits, so
    // either it sees this wait over or ended() sees it parked.
    waiters_->blocked.fetch_sub(1, std::memory_order_seq_cst);
    std::atomic_thread_fence(std::memory_order_seq_cst);
    if (waiters_->ended) waiters_->ended(waiters_->context);
}
std::int64_t steadyNanoseconds() SUPPLE_RT {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
std::uint64_t bridgeLateCalls() SUPPLE_RT { return gLateCalls.load(std::memory_order_relaxed); }

BridgeWaits bridgeLiveWaits() SUPPLE_RT {
    return {gTiming[1].calls.load(std::memory_order_relaxed) +
                gTiming[1].settles.load(std::memory_order_relaxed),
            gTiming[1].waitSum.load(std::memory_order_relaxed)};
}

BridgeTiming bridgeTiming() {
    BridgeTiming out;
    for (int k = 0; k < 2; ++k) {
        const TimingCounters& t = gTiming[k];
        BridgeTiming::Calls& c = k ? out.live : out.background;
        auto get = [](const auto& a) { return a.load(std::memory_order_relaxed); };
        c.calls = get(t.calls);
        c.late = get(t.late);
        c.pastDeadline = get(t.pastDeadline);
        c.settles = get(t.settles);
        c.lateSettles = get(t.lateSettles);
        c.spun = get(t.spun);
        c.waitMaxNs = get(t.waitMax);
        c.waitSumNs = get(t.waitSum);
        c.wakeMaxNs = get(t.wakeMax);
        c.wakeSumNs = get(t.wakeSum);
        c.workMaxNs = get(t.workMax);
        c.workSumNs = get(t.workSum);
        c.returnMaxNs = get(t.returnMax);
        c.returnSumNs = get(t.returnSum);
        c.wakesOver200us = get(t.wakesOver200us);
        c.wakesOver1ms = get(t.wakesOver1ms);
        c.bridgeCpus = get(t.bridgeCpus);
        c.classMismatches = get(t.classMismatches);
        c.migrations = get(t.migrations);
        for (std::size_t b = 0; b < c.wakeBuckets.size(); ++b) {
            c.wakeBuckets[b] = get(t.wakeBuckets[b]);
            c.returnBuckets[b] = get(t.returnBuckets[b]);
        }
    }
    return out;
}

void resetBridgeTiming() {
    for (TimingCounters& t : gTiming) {
        for (auto* a : {&t.calls, &t.late, &t.pastDeadline, &t.spun, &t.settles, &t.lateSettles,
                        &t.wakesOver200us, &t.wakesOver1ms, &t.bridgeCpus, &t.classMismatches})
            a->store(0, std::memory_order_relaxed);
        for (auto* a : {&t.waitMax, &t.waitSum, &t.wakeMax, &t.wakeSum, &t.workMax, &t.workSum,
                        &t.returnMax, &t.returnSum})
            a->store(0, std::memory_order_relaxed);
        t.migrations.store(0, std::memory_order_relaxed);
        for (std::size_t b = 0; b < t.wakeBuckets.size(); ++b) {
            t.wakeBuckets[b].store(0, std::memory_order_relaxed);
            t.returnBuckets[b].store(0, std::memory_order_relaxed);
        }
    }
}

}  // namespace supple::host

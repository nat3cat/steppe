// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: how long a bridge may take to answer, and the record of how long it took
// (bridge_live.h reads it out).
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>

#include "supple/base/rt.h"
#include "supple/host/bridge_live.h"

namespace supple::host {

// A lifecycle command's failure deadline for a `process` deadline of
// `deadlineMs` (ADR-0013 §5): 5/2 of it plus 2 s.
int lifecycleDeadlineMs(int deadlineMs) SUPPLE_RT;
// What is left of a `limitMs` deadline `elapsedNs` after it began, in whole
// milliseconds rounded up, at least 0: a start posted under a live deadline
// and waited for off the callback has only the rest of its lifecycle
// deadline (ADR-0101; review round 126 B1).
int lifecycleLeftMs(int limitMs, std::int64_t elapsedNs) SUPPLE_RT;

// Bridged calls' timing (BridgeTiming), live and background apart.
struct TimingCounters {
    std::atomic<std::uint64_t> calls{0}, late{0}, pastDeadline{0}, spun{0};
    std::atomic<std::uint64_t> settles{0}, lateSettles{0};
    std::atomic<std::int64_t> waitMax{0}, waitSum{0}, wakeMax{0}, wakeSum{0};
    std::atomic<std::int64_t> workMax{0}, workSum{0}, returnMax{0}, returnSum{0};
    std::atomic<std::uint64_t> wakesOver200us{0}, wakesOver1ms{0}, bridgeCpus{0};
    std::atomic<std::uint64_t> classMismatches{0};
    std::atomic<std::uint32_t> migrations{0};
    std::array<std::atomic<std::uint64_t>, 9> wakeBuckets{}, returnBuckets{};
};
extern TimingCounters gTiming[2];  // 0: background, 1: live
extern std::atomic<std::uint64_t> gLateCalls;

inline void raise(std::atomic<std::int64_t>& to, std::int64_t value) SUPPLE_RT {
    std::int64_t now = to.load(std::memory_order_relaxed);
    while (value > now && !to.compare_exchange_weak(now, value, std::memory_order_relaxed)) {
    }
}
inline void add(std::atomic<std::int64_t>& max, std::atomic<std::int64_t>& sum,
                std::int64_t value) SUPPLE_RT {
    value = std::max<std::int64_t>(value, 0);
    raise(max, value);
    sum.fetch_add(value, std::memory_order_relaxed);
}
// Counts a duration under the first of BridgeTiming::kTimingBucketsUs it is
// below, or in the last bucket.
inline void bucket(std::array<std::atomic<std::uint64_t>, 9>& buckets, std::int64_t ns) SUPPLE_RT {
    std::size_t b = 0;
    while (b < BridgeTiming::kTimingBucketsUs.size() &&
           ns >= std::int64_t{BridgeTiming::kTimingBucketsUs[b]} * 1000)
        ++b;
    buckets[b].fetch_add(1, std::memory_order_relaxed);
}

}  // namespace supple::host

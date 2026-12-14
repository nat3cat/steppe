// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The device callback's deadline telemetry and its last-line output scrub
// (engine.status `deadline`): the callback writes, the main thread reads.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>

#include "supple/base/rt.h"
#include "supple/engine/realtime.h"

namespace supple::engine::detail {

// Each quantum (a callback with frames) against its budget. One writer, the
// callback: each write is a relaxed load and store, no read-modify-write.
// Every count of a snapshot comes from one copy of the histogram, so it
// agrees with itself while the callback runs on.
class DeadlineStats {
  public:
    // Buckets of elapsed over budget, rounded up to 1 %: 0 took no time,
    // kBudget exactly the budget, kTop twice it or more.
    static constexpr std::size_t kBudget = 100, kTop = 200;

    // Callback: one quantum, timed. The one place elapsed and budget meet.
    void record(std::int64_t elapsedNs, std::int64_t budgetNs) SUPPLE_RT {
        if (budgetNs <= 0) return;
        const std::int64_t e = std::max<std::int64_t>(elapsedNs, 0);
        const auto bucket = e >= 2 * budgetNs
                                ? kTop
                                : static_cast<std::size_t>((e * 100 + budgetNs - 1) / budgetNs);
        bump(buckets_[bucket]);
        if (e > maxNs_.load(std::memory_order_relaxed)) maxNs_.store(e, std::memory_order_relaxed);
    }
    // Callback: a callback longer than the plan's block, played silent.
    void oversize() SUPPLE_RT { bump(oversize_); }
    // Callback: output samples scrubbed to 0.
    void scrubbed(std::uint64_t samples) SUPPLE_RT {
        nonfinite_.store(nonfinite_.load(std::memory_order_relaxed) + samples,
                         std::memory_order_relaxed);
    }

    // Main thread.
    DeadlineReport snapshot() const {
        std::array<std::uint64_t, kTop + 1> counts{};
        DeadlineReport r;
        for (std::size_t b = 0; b <= kTop; ++b) {
            counts[b] = buckets_[b].load(std::memory_order_relaxed);
            r.quanta += counts[b];
            if (b > kBudget) r.overBudget += counts[b];
        }
        // Nearest rank: the least load 99 % of the quanta stayed within.
        const std::uint64_t rank = (r.quanta * 99 + 99) / 100;
        std::uint64_t seen = 0;
        for (std::size_t b = 0; rank > 0 && b <= kTop; ++b)
            if ((seen += counts[b]) >= rank) {
                r.p99Load = static_cast<double>(b) / 100.0;
                break;
            }
        r.maxUs = static_cast<double>(maxNs_.load(std::memory_order_relaxed)) / 1000.0;
        r.oversize = oversize_.load(std::memory_order_relaxed);
        r.nonfinite = nonfinite_.load(std::memory_order_relaxed);
        return r;
    }
    // Main thread, while no callback runs (Engine::start).
    void reset() {
        for (auto& n : buckets_) n.store(0, std::memory_order_relaxed);
        maxNs_.store(0, std::memory_order_relaxed);
        oversize_.store(0, std::memory_order_relaxed);
        nonfinite_.store(0, std::memory_order_relaxed);
    }

  private:
    static void bump(std::atomic<std::uint64_t>& n) SUPPLE_RT {
        n.store(n.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    }
    std::array<std::atomic<std::uint64_t>, kTop + 1> buckets_{};
    std::atomic<std::int64_t> maxNs_{0};
    std::atomic<std::uint64_t> oversize_{0}, nonfinite_{0};
};

// The last line before the device: each NaN or infinite sample of the first
// `channels` outputs becomes 0; finite samples pass untouched (no clipping).
// Null channels are skipped. Returns how many it replaced. A first pass only
// counts (branch-free, by the exponent bits), so a clean block is one read.
inline std::uint64_t scrubNonFinite(float* const* out, std::uint32_t channels,
                                    std::uint32_t frames) SUPPLE_RT {
    const auto bad = [](float v) {
        return (std::bit_cast<std::uint32_t>(v) & 0x7f800000u) == 0x7f800000u;
    };
    std::uint64_t total = 0;
    for (std::uint32_t c = 0; out && c < channels; ++c) {
        float* x = out[c];
        if (!x) continue;
        std::uint32_t n = 0;
        for (std::uint32_t i = 0; i < frames; ++i) n += bad(x[i]) ? 1u : 0u;
        if (n == 0) continue;
        for (std::uint32_t i = 0; i < frames; ++i)
            if (bad(x[i])) x[i] = 0.0f;
        total += n;
    }
    return total;
}

}  // namespace supple::engine::detail

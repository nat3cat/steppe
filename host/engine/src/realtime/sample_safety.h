// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// NaN and infinity on the audio path: what a stage hears and plays
// (plan_process.cpp) and the device's last line (deadline_stats.h). Tested by
// the bits, so whatever the floating-point mode, and branch-free, so a clean
// block costs one vectorized read.
#pragma once

#include <bit>
#include <cstdint>
#include <limits>

#include "supple/base/rt.h"

namespace supple::engine::detail {

// NaN or infinity: every exponent bit set.
inline bool nonFinite(float x) noexcept SUPPLE_RT {
    static_assert(std::numeric_limits<float>::is_iec559 && sizeof(float) == sizeof(std::uint32_t));
    return (std::bit_cast<std::uint32_t>(x) & 0x7f800000u) == 0x7f800000u;
}

// How many of the `frames` samples at `x` are NaN or infinite.
inline std::uint32_t countNonFinite(const float* x, std::uint32_t frames) noexcept SUPPLE_RT {
    std::uint32_t bad = 0;
    for (std::uint32_t i = 0; i < frames; ++i) bad += nonFinite(x[i]) ? 1u : 0u;
    return bad;
}

// Each NaN or infinite sample becomes 0; finite samples pass untouched (no
// clipping). Returns how many it replaced: a clean block is only read.
inline std::uint32_t scrubNonFinite(float* x, std::uint32_t frames) noexcept SUPPLE_RT {
    const std::uint32_t bad = countNonFinite(x, frames);
    if (bad)
        for (std::uint32_t i = 0; i < frames; ++i)
            if (nonFinite(x[i])) x[i] = 0.0f;
    return bad;
}

// The first `channels` of `x`, as above; null channels (or a null `x`) are skipped.
inline std::uint64_t scrubNonFinite(float* const* x, std::uint32_t channels,
                                    std::uint32_t frames) noexcept SUPPLE_RT {
    std::uint64_t total = 0;
    for (std::uint32_t c = 0; x && c < channels; ++c)
        if (x[c]) total += scrubNonFinite(x[c], frames);
    return total;
}

// `x` as a float, or 0 where that is NaN or infinite (a finite double past
// float's range rounds to infinity), counted in `bad`. Every float-representable
// value passes as the cast rounds it: no clamping.
inline float narrowFinite(double x, std::uint32_t& bad) noexcept SUPPLE_RT {
    const float y = static_cast<float>(x);
    const bool invalid = nonFinite(y);
    bad += invalid ? 1u : 0u;
    return invalid ? 0.0f : y;
}

// No sample of the first `channels` of `x` is NaN or infinite (null skipped).
inline bool allFinite(const float* const* x, std::uint32_t channels,
                      std::uint32_t frames) noexcept SUPPLE_RT {
    for (std::uint32_t c = 0; x && c < channels; ++c)
        if (x[c] && countNonFinite(x[c], frames) != 0) return false;
    return true;
}

}  // namespace supple::engine::detail

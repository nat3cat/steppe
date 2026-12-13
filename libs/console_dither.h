// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Console dither arithmetic: Copyright (c) 2018 Chris Johnson, MIT.
// License and original reference: third_party/airwindows-everyconsole/LICENSE.
#pragma once

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <type_traits>

#include "supple/base/rng.h"

namespace supple::console {
template <class Seeds>
Seeds clamped(Seeds s) SUPPLE_RT {
    return {std::max(s.left, uint32_t{16386}), std::max(s.right, uint32_t{16386})};
}

template <class Seeds>
Seeds streams(uint64_t seed, uint64_t salt) SUPPLE_RT {
    uint64_t state = seed ^ splitmix64(salt);
    return clamped(Seeds{uint32_t(splitmix64(state)), uint32_t(splitmix64(state))});
}

inline double ditherScale(float sample) SUPPLE_RT {
    static_assert(std::numeric_limits<float>::is_iec559 && std::numeric_limits<double>::is_iec559);
    const auto biased = (std::bit_cast<uint32_t>(sample) >> 23) & 0xffu;
    if (biased != 0 && biased != 255) {
        // frexp's exponent is one above the unbiased binary32 exponent.
        // Form 2^(exponent + 62) directly with the binary64 bias.
        return std::bit_cast<double>(uint64_t{biased + (1 - 127 + 62 + 1023)} << 52);
    }
    int exponent = 0;
    std::frexp(sample, &exponent);
    return std::ldexp(1.0, exponent + 62);
}

template <class T>
double dither(double sample, uint32_t& state) SUPPLE_RT {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    // Double I/O advances the stream without adding noise. Float I/O keeps
    // the reference's long-double expression and final double rounding.
    if constexpr (std::is_same_v<T, float>) {
        const long double noise = (static_cast<long double>(state) - 0x7fffffff) * 5.5e-36L;
        const long double scale = static_cast<long double>(ditherScale(static_cast<float>(sample)));
        sample = static_cast<double>(static_cast<long double>(sample) + noise * scale);
    }
    return sample;
}
}  // namespace supple::console

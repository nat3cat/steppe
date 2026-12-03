// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// EveryConsole, Console 6 and PurestConsole 3 arithmetic: Copyright (c) 2018
// Chris Johnson, MIT. License and original reference:
// third_party/airwindows-everyconsole/LICENSE.
#include "supple/everyconsole/everyconsole.h"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <type_traits>

namespace supple::everyconsole {
namespace {
uint64_t splitmix(uint64_t& state) {
    uint64_t z = (state += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}
// Symmetric clamp in the upstream form: two comparisons, NaN passes through.
double limit(double x, double c) {
    if (x > c) x = c;
    if (x < -c) x = -c;
    return x;
}

// Unity input clamps: the stationary crest of each curve that would otherwise
// fold or run away, and ±1 ahead of the decodes that grow without bound.
constexpr double kOriginalCrest = 0.7635231934029856;  // 1/sqrt(3·0.83³)
constexpr double kBShiftyCrest = 2.0458081538970943;   // first zero of the encode slope
constexpr double kZeroScale = 1.4137166941154;         // ConsoleZero's own clamp

// Every expression below keeps the upstream operation order and constants
// (EveryConsoleProc.cpp, Console6*Proc.cpp, PurestConsole3*Proc.cpp) so the
// Native staging is bit-identical to the reference.
template <Algorithm A, Staging S>
double encode(double x) {
    constexpr bool unity = S == Staging::Unity;
    if constexpr (A == Algorithm::Original) {
        if constexpr (unity) x = limit(x, kOriginalCrest);
        double half = x * 0.83;
        const double falf = std::fabs(half);
        half *= falf;
        half *= falf;
        x -= half;
    } else if constexpr (A == Algorithm::SinAsin) {
        x = std::sin(limit(x, std::numbers::pi / 2));
    } else if constexpr (A == Algorithm::Console6) {
        if constexpr (unity) x *= 0.5;
        if (x > 1.0)
            x = 1.0;
        else if (x > 0.0)
            x = x * (2.0 - x);
        if (x < -1.0)
            x = -1.0;
        else if (x < 0.0)
            x = x * (x + 2.0);
    } else if constexpr (A == Algorithm::Console7) {
        x = limit(x, 1.097);
        const double ax = std::fabs(x);
        x = ((std::sin(x * ax) / ((ax == 0.0) ? 1 : ax)) * 0.8) + (std::sin(x) * 0.2);
    } else if constexpr (A == Algorithm::BShifty) {
        if constexpr (unity) x = limit(x, kBShiftyCrest);
        // std::pow, not repeated products: they round differently from upstream.
        x += ((std::pow(x, 5) / 128.0) + (std::pow(x, 9) / 262144.0)) -
             ((std::pow(x, 3) / 8.0) + (std::pow(x, 7) / 4096.0));
    } else {
        if constexpr (unity) x /= kZeroScale;
        x = limit(x, kZeroScale);
        if (x > 0.0)
            x = (x / 2.0) * (2.8274333882308 - x);
        else
            x = -(x / -2.0) * (2.8274333882308 + x);
    }
    return x;
}
template <Algorithm A, Staging S>
double decode(double x) {
    constexpr bool unity = S == Staging::Unity;
    if constexpr (A == Algorithm::Original) {
        if constexpr (unity) x = limit(x, 1.0);
        double half = x * 0.885;
        const double falf = std::fabs(half);
        half *= falf;
        half *= falf;
        x += half;
    } else if constexpr (A == Algorithm::SinAsin) {
        x = std::asin(limit(x, 1.0));
    } else if constexpr (A == Algorithm::Console6) {
        if (x > 1.0)
            x = 1.0;
        else if (x > 0.0)
            x = x / (1.0 + std::sqrt(1.0 - x));
        if (x < -1.0)
            x = -1.0;
        else if (x < 0.0)
            x = x / (std::sqrt((x + 1.0)) + 1.0);
        if constexpr (unity) x *= 2.0;
    } else if constexpr (A == Algorithm::Console7) {
        x = limit(x, 1.0);
        const double ax = std::fabs(x);
        x = ((std::asin(x * ax) / ((ax == 0.0) ? 1 : ax)) * 0.618033988749894848204586) +
            (std::asin(x) * 0.381966011250105);
    } else if constexpr (A == Algorithm::BShifty) {
        if constexpr (unity) x = limit(x, 1.0);
        x += (std::pow(x, 3) / 4.0) + (std::pow(x, 5) / 8.0) + (std::pow(x, 7) / 16.0) +
             (std::pow(x, 9) / 32.0);
    } else {
        x = limit(x, 2.8);
        if (x > 0.0)
            x = (x * 2.0) / (3.0 - x);
        else
            x = -(x * -2.0) / (3.0 + x);
        if constexpr (unity) x *= 1.5;
    }
    return x;
}
template <bool E, Algorithm A, Staging S>
double curve(double x) {
    if constexpr (E)
        return encode<A, S>(x);
    else
        return decode<A, S>(x);
}
// Calls f.template operator()<A, S>() for the runtime choice: one switch per
// block, a branch-free curve inside the sample loop.
template <class F>
decltype(auto) select(Algorithm a, Staging s, F&& f) {
    const auto pick = [&]<Algorithm A>() -> decltype(auto) {
        if (s == Staging::Unity) return f.template operator()<A, Staging::Unity>();
        return f.template operator()<A, Staging::Native>();
    };
    switch (a) {
        case Algorithm::SinAsin:
            return pick.template operator()<Algorithm::SinAsin>();
        case Algorithm::Console6:
            return pick.template operator()<Algorithm::Console6>();
        case Algorithm::Console7:
            return pick.template operator()<Algorithm::Console7>();
        case Algorithm::BShifty:
            return pick.template operator()<Algorithm::BShifty>();
        case Algorithm::ConsoleZero:
            return pick.template operator()<Algorithm::ConsoleZero>();
        case Algorithm::Original:
            break;
    }
    return pick.template operator()<Algorithm::Original>();
}
template <class T>
double dither(double sample, uint32_t& state) {
    int expon = 0;
    if constexpr (std::is_same_v<T, float>) ::frexpf(static_cast<float>(sample), &expon);
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    if constexpr (std::is_same_v<T, float>) {
        // Keep the reference's long-double expression and final double rounding;
        // ldexp(1, e) is pow(2, e) exactly (console9 proves it for every float exponent).
        sample =
            static_cast<double>(static_cast<long double>(sample) +
                                (static_cast<long double>(double(state) - uint32_t(0x7fffffff)) *
                                 5.5e-36l * static_cast<long double>(std::ldexp(1.0, expon + 62))));
    }
    // Reference double I/O advances the RNG, but its additive dither is commented out.
    return sample;
}
Algorithm checked(Algorithm a) {
    return static_cast<unsigned>(a) < kAlgorithms ? a : Algorithm::Original;
}
}  // namespace

Seeds seedsFor(uint64_t projectSeed, uint64_t salt) SUPPLE_RT {
    uint64_t saltState = salt;
    uint64_t state = projectSeed ^ splitmix(saltState);
    // Fixed work, no rejection loop on the audio path.
    return {std::max(uint32_t(splitmix(state)), uint32_t(16386)),
            std::max(uint32_t(splitmix(state)), uint32_t(16386))};
}
double encodeCurve(Algorithm algorithm, Staging staging, double x) SUPPLE_RT {
    return select(checked(algorithm), staging,
                  [x]<Algorithm A, Staging S>() { return encode<A, S>(x); });
}
double decodeCurve(Algorithm algorithm, Staging staging, double x) SUPPLE_RT {
    return select(checked(algorithm), staging,
                  [x]<Algorithm A, Staging S>() { return decode<A, S>(x); });
}

namespace detail {
template <bool E>
void Stage<E>::setAlgorithm(Algorithm algorithm) SUPPLE_RT {
    algorithm_ = checked(algorithm);
}
template <bool E>
void Stage<E>::setStaging(Staging staging) SUPPLE_RT {
    staging_ = staging == Staging::Unity ? Staging::Unity : Staging::Native;
}
template <bool E>
void Stage<E>::reset(Seeds seeds) SUPPLE_RT {
    streams_ = {std::max(seeds.left, uint32_t(16386)), std::max(seeds.right, uint32_t(16386))};
}
template <bool E>
template <class T, Algorithm A, Staging S>
void Stage<E>::render(const T* inL, const T* inR, T* outL, T* outR, uint32_t frames, double gain) {
    for (uint32_t i = 0; i < frames; ++i) {
        // Read both inputs before writing, including duplicated mono input in place.
        const double samples[2]{double(inL[i]), double(inR[i])};
        for (uint32_t c = 0; c < 2; ++c) {
            auto& state = c == 0 ? streams_.left : streams_.right;
            double x = std::isfinite(samples[c]) ? samples[c] : 0;
            if (std::fabs(x) < 1.18e-23) x = state * 1.18e-17;
            // ×1.0 is exact, the same as upstream's `if (inTrim != 1.0)` skip.
            if constexpr (E) x *= gain;
            x = curve<E, A, S>(x);
            if constexpr (!E) x *= gain;
            x = dither<T>(x, state);
            (c == 0 ? outL : outR)[i] = static_cast<T>(x);
        }
    }
}
template <bool E>
template <class T>
void Stage<E>::dispatch(const T* inL, const T* inR, T* outL, T* outR, uint32_t frames,
                        double gain) {
    gain = std::isnan(gain) ? 0.0 : std::clamp(gain, 0.0, 4.0);
    select(algorithm_, staging_,
           [&]<Algorithm A, Staging S>() { render<T, A, S>(inL, inR, outL, outR, frames, gain); });
}
template <bool E>
void Stage<E>::sample(float inL, float inR, float& outL, float& outR, double gain) SUPPLE_RT {
    dispatch(&inL, &inR, &outL, &outR, 1, gain);
}
template <bool E>
void Stage<E>::sample(double inL, double inR, double& outL, double& outR, double gain) SUPPLE_RT {
    dispatch(&inL, &inR, &outL, &outR, 1, gain);
}
template <bool E>
void Stage<E>::process(const float* const* in, float* const* out, uint32_t frames,
                       double gain) SUPPLE_RT {
    dispatch(in[0], in[1], out[0], out[1], frames, gain);
}
template <bool E>
void Stage<E>::process(const double* const* in, double* const* out, uint32_t frames,
                       double gain) SUPPLE_RT {
    dispatch(in[0], in[1], out[0], out[1], frames, gain);
}
template class Stage<true>;
template class Stage<false>;
}  // namespace detail
}  // namespace supple::everyconsole

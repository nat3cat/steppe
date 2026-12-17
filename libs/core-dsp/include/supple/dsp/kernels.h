// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Scalar numerical kernels shared by the DAW's offline and real-time DSP:
// windows, the sinc and Bessel functions behind Kaiser designs, windowed-sinc
// phase design and four-point interpolation. Each formula is written once, in
// the exact evaluation order its callers already used, so moving a caller
// here keeps its output bit-identical (docs/specs/numerical-kernels.md,
// ADR-0149).
//
// These live in supple::dsp::kernel, not supple::dsp: the standalone plug-in
// framework (plugins/template/framework) defines inline supple::dsp::sinc,
// besselI0, kaiser and hermite with other bodies, and both can be linked into
// one binary (host/engine/tests/test_dsp_link.cpp). Same-signature names in
// one namespace would break the one-definition rule.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <span>

#include "supple/base/rt.h"

namespace supple::dsp::kernel {

// Normalized sinc, sin(pi x) / (pi x), exactly 1 within 1e-12 of zero.
inline double sinc(double x) SUPPLE_RT {
    constexpr double pi = std::numbers::pi;
    return std::abs(x) < 1e-12 ? 1.0 : std::sin(pi * x) / (pi * x);
}

// Zeroth-order modified Bessel function of the first kind, I0, by its power
// series: at most 29 terms, stopping once a term falls below 1e-15 of the sum.
// Converged to double precision for x <= 15 and within 1e-12 relative at 20;
// truncation reaches 2e-9 at 25 and 1e-6 at 30. Kaiser betas here are <= 11.
inline double besselI0(double x) SUPPLE_RT {
    double sum = 1, term = 1;
    for (int k = 1; k < 30; ++k) {
        term *= x * x / (4.0 * k * k);
        sum += term;
        if (term < sum * 1e-15) break;
    }
    return sum;
}

// Symmetric windows sampled at i of n (both ends included, i in [0, n)).
// n <= 1 gives 1.
inline double hann(std::size_t i, std::size_t n) SUPPLE_RT {
    return n <= 1 ? 1 : 0.5 - 0.5 * std::cos(2 * std::numbers::pi * i / (n - 1));
}
// Classic Blackman (0.42, 0.5, 0.08), evaluated from one cosine:
// 0.42 - 0.5 cos p + 0.08 cos 2p == 0.34 - 0.5 c + 0.16 c^2.
inline double blackman(std::size_t i, std::size_t n) SUPPLE_RT {
    if (n <= 1) return 1;
    const double c = std::cos(2 * std::numbers::pi * i / (n - 1));
    return .34 - .5 * c + .16 * c * c;
}
// Four-term Blackman-Harris (92 dB side lobes).
inline double blackmanHarris(std::size_t i, std::size_t n) SUPPLE_RT {
    if (n <= 1) return 1;
    const double p = 2 * std::numbers::pi * i / (n - 1);
    return 0.35875 - 0.48829 * std::cos(p) + 0.14128 * std::cos(2 * p) - 0.01168 * std::cos(3 * p);
}
inline double kaiser(std::size_t i, std::size_t n, double beta) SUPPLE_RT {
    if (n <= 1) return 1;
    const double t = 2.0 * i / (n - 1) - 1;
    return besselI0(beta * std::sqrt(std::max(0.0, 1 - t * t))) / besselI0(beta);
}
// Blackman at continuous offset x from its centre, spanning `width` in all:
// 1 at x = 0, 0 at x = +-width / 2. For tables whose taps fall between window
// samples (fractional-delay phases).
inline double blackmanCentred(double x, double width) SUPPLE_RT {
    return .42 + .5 * std::cos(2 * std::numbers::pi * x / width) +
           .08 * std::cos(4 * std::numbers::pi * x / width);
}

// One phase of a windowed-sinc low-pass: out[t] = cutoff * sinc(cutoff * x)
// * window[t] at x = (t - centre) + fraction, scaled to unity DC gain.
// `cutoff` is a fraction of the input Nyquist. out and window are the same
// length. Returns the unnormalized sum (0 leaves out unnormalized).
inline double windowedSinc(std::span<double> out, std::span<const double> window, double centre,
                           double fraction, double cutoff) SUPPLE_RT {
    const auto taps = std::min(out.size(), window.size());
    double sum = 0;
    for (std::size_t t = 0; t < taps; ++t) {
        const double x = (static_cast<double>(t) - centre) + fraction;
        const double h = cutoff * sinc(cutoff * x) * window[t];
        out[t] = h;
        sum += h;
    }
    if (sum != 0)
        for (std::size_t t = 0; t < taps; ++t) out[t] /= sum;
    return sum;
}

// Four-point, third-order Catmull-Rom (cubic Hermite with centred-difference
// slopes) between b (t = 0) and c (t = 1). The plug-in framework's
// supple::dsp::hermite is the same polynomial in Horner order; results agree
// to rounding, not bit for bit.
inline double catmullRom(double a, double b, double c, double d, double t) SUPPLE_RT {
    const double start = .5 * (c - a), end = .5 * (d - b);
    return b + t * (start + t * (3 * (c - b) - 2 * start - end + t * (start + end - 2 * (c - b))));
}
inline double linear(double a, double b, double t) SUPPLE_RT { return a + (b - a) * t; }

}  // namespace supple::dsp::kernel

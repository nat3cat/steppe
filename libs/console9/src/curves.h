// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Console 9 arithmetic: Copyright (c) 2018 Chris Johnson, MIT.
// License and original reference: third_party/airwindows-everyconsole/LICENSE.
// Private to console9 and its tests: the undithered curves.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace supple::console9::detail {
template <bool Encode>
double curve(double sample) {
    constexpr double exponent = Encode ? 1.618033988749895 : 0.6180339887498949;
    if (sample >= 1.0)
        sample = 1.0;
    else if (sample > 0.0)
        sample = -std::expm1(std::log1p(-sample) * exponent);
    if (sample <= -1.0)
        sample = -1.0;
    else if (sample < 0.0)
        sample = std::expm1(std::log1p(sample) * exponent);
    return sample;
}
// Unity float fast path. For t = |x| <= 1/4 the curve is ±(t + t · h(t)), where
// h(t) = (1 - (1 - t)^a) / t - 1 is interpolated at 11 Chebyshev–Lobatto nodes
// on [0, 1/4] (both ends included, so h(0) is exactly a - 1) for the binary64
// exponents above. Horner in double without contraction stays within 2e-14
// relative error. The exact t term keeps the curve monotone below the edge
// and copysign keeps signed zero. Each lane takes the
// exact curve past 1/4 on its own, so block partitions never change a sample.
inline constexpr double kPolyEdge = 0.25;
inline constexpr std::array<double, 11> kEncodeH{
    0.6180339887498949,     -0.49999999999990535,  -0.06366100190031515,  -0.021994333209305206,
    -0.010478024378717105,  -0.005904563563176684, -0.003714474348879738, -0.0023582039691402152,
    -0.0023600654582070554, 0.0003271591793030661, -0.0032463304970806986};
inline constexpr std::array<double, 11> kDecodeH{
    -0.3819660112501051,  0.11803398874920883,   0.05437298705812153,  0.032378637195528366,
    0.021901224866364612, 0.015984223330655502,  0.012422463339714003, 0.008883803170375765,
    0.012307809368284623, -0.004801073546211006, 0.02145974411544455};
template <bool Encode, std::size_t N>
void unityCurves(double (&x)[N]) {
    if (std::all_of(x, x + N, [](double v) { return std::fabs(v) > kPolyEdge; })) {
        for (double& v : x) v = curve<Encode>(v);
        return;
    }
    const auto& c = Encode ? kEncodeH : kDecodeH;
    double t[N], h[N];
    for (std::size_t l = 0; l < N; ++l) {
        // A loud lane beside a quiet one still runs Horner. Bound its
        // argument so even FLT_MAX cannot overflow a discarded result.
        t[l] = std::min(std::fabs(x[l]), 1.0);
        h[l] = c.back();
    }
    for (std::size_t k = c.size() - 1; k-- > 0;)
        for (std::size_t l = 0; l < N; ++l) h[l] = h[l] * t[l] + c[k];
    for (std::size_t l = 0; l < N; ++l)
        x[l] = t[l] <= kPolyEdge ? std::copysign(t[l] + t[l] * h[l], x[l]) : curve<Encode>(x[l]);
}
template <bool Encode, bool Fast, std::size_t N>
void curves(double (&x)[N]) {
    if constexpr (Fast)
        unityCurves<Encode>(x);
    else
        for (double& v : x) v = curve<Encode>(v);
}
}  // namespace supple::console9::detail

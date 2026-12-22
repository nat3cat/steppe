// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// The constants, conversions and interpolation the DSP library uses. The
// library (framework/dsp) depends on nothing of the product's.
#pragma once

#include <algorithm>
#include <cmath>

namespace supple::dsp {

inline constexpr double kPi = 3.14159265358979323846;

inline double dbToGain(double db) { return std::pow(10.0, db * 0.05); }
inline double gainToDb(double gain, double floorDb = -120.0) {
    return gain > 0.0 ? std::max(20.0 * std::log10(gain), floorDb) : floorDb;
}

// Four points, third order: between x0 and x1, at t in [0, 1), from the
// samples either side.
inline double hermite(double xm1, double x0, double x1, double x2, double t) {
    const double c1 = 0.5 * (x1 - xm1);
    const double c2 = xm1 - 2.5 * x0 + 2.0 * x1 - 0.5 * x2;
    const double c3 = 0.5 * (x2 - xm1) + 1.5 * (x0 - x1);
    return ((c3 * t + c2) * t + c1) * t + x0;
}

}  // namespace supple::dsp

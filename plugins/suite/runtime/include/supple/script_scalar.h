// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// The scalar formulas that <supple/script.h> gives scripts, defined once.
//
// Script Player's runtime (script.h, numbers.cpp) and the music library's
// component interpreter both evaluate clamp, lerp, sign, mtof and the rest;
// they must agree to the bit, so both take the formula from here. Each body
// fixes its comparisons and operation order: min returns a when the two
// compare equal or either is NaN, clamp tests lo first and passes NaN, sign of NaN and of
// either zero is 0, and lerp is a + (b - a) * t (not a * (1 - t) + b * t).
//
// Self-contained on purpose: no standard header, so script.h keeps its rule
// of naming no standard math. The two functions that need the C library take
// it as an argument, std::exp2 or std::log2 from the caller. Plain C++20,
// cross-platform, carried by source exports with the rest of the runtime.
// The namespace is supple::scalar, not supple::script::scalar, because
// script.h ends with `using namespace supple::script` and a script's own
// `scalar` must not become ambiguous in an export.
#pragma once

namespace supple::scalar {

inline constexpr double abs(double x) { return x < 0.0 ? -x : x; }
inline constexpr int abs(int x) { return x < 0 ? -x : x; }
inline constexpr double min(double a, double b) { return b < a ? b : a; }
inline constexpr int min(int a, int b) { return b < a ? b : a; }
inline constexpr double max(double a, double b) { return a < b ? b : a; }
inline constexpr int max(int a, int b) { return a < b ? b : a; }
inline constexpr double clamp(double x, double lo, double hi) {
    return x < lo ? lo : (hi < x ? hi : x);
}
inline constexpr int clamp(int x, int lo, int hi) { return x < lo ? lo : (hi < x ? hi : x); }
inline constexpr double lerp(double a, double b, double t) { return a + (b - a) * t; }
// -1, 0 or +1; 0 for NaN and for -0.
inline constexpr double sign(double x) { return x > 0.0 ? 1.0 : (x < 0.0 ? -1.0 : 0.0); }
// True unless x is NaN or infinite.
inline constexpr bool isFinite(double x) { return x - x == 0.0; }

// MIDI note to Hz (69 is 440 Hz) and back. `exp2` and `log2` are the C
// library's, passed in: [](double x) { return std::exp2(x); }.
template <class Exp2>
inline double mtof(double note, Exp2 exp2) {
    return 440.0 * exp2((note - 69.0) / 12.0);
}
template <class Log2>
inline double ftom(double hz, Log2 log2) {
    return 69.0 + 12.0 * log2(hz / 440.0);
}

}  // namespace supple::scalar

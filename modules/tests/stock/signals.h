// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Inputs, transports and edge readers shared by the stock modules' tests.
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "measure_sound.h"
#include "module_harness.h"

namespace supple::rack::test {

// A constant input.
inline ModuleHarness::Signal constant(double v) {
    return [v](int, std::int64_t) { return v; };
}

// Gates 100 frames long every `period` frames.
inline ModuleHarness::Signal clockOf(int period) {
    return [period](int, std::int64_t n) { return (n % period) < 100 ? 1.0 : 0.0; };
}

// One 48-frame (1 ms) trigger at frame `at`.
inline ModuleHarness::Signal pulseAt(std::int64_t at) {
    return [at](int, std::int64_t n) { return n >= at && n < at + 48 ? 1.0 : 0.0; };
}

// A sine of amplitude `a` at hz, frame n, at 48 kHz.
inline double sine(std::int64_t n, double hz, double a = 1.0) {
    return a * std::sin(2 * kPi * hz * static_cast<double>(n) / 48000.0);
}

// A playing transport at `tempo` beats a minute, from song position `beats`.
inline void song(ModuleHarness& h, double tempo, double beats = 0.0) {
    ModuleHarness::Transport t;
    t.playing = true;
    t.tempo = tempo;
    t.beats = beats;
    h.transport(t);
}

// The frames in [from, to) where y rises to 0.5 or more (to < 0: the end);
// frame 0 counts when it starts high.
inline std::vector<std::int64_t> rises(const std::vector<double>& y, std::int64_t from = 0,
                                       std::int64_t to = -1) {
    if (to < 0) to = static_cast<std::int64_t>(y.size());
    std::vector<std::int64_t> at;
    for (std::int64_t n = from; n < to; ++n) {
        const auto i = static_cast<std::size_t>(n);
        if (y[i] >= 0.5 && (n == 0 || y[i - 1] < 0.5)) at.push_back(n);
    }
    return at;
}

}  // namespace supple::rack::test

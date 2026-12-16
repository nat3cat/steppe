// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// CC names and 16 steps per quarter. Shared by notation and music programs.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>

namespace supple::notation {
inline const std::map<std::string, int>& ccNames() {
    static const std::map<std::string, int> names = {
        {"mod", 1},        {"breath", 2},     {"foot", 4},        {"porta_time", 5},
        {"volume", 7},     {"pan", 10},       {"expression", 11}, {"sustain", 64},
        {"porta", 65},     {"sostenuto", 66}, {"soft", 67},       {"legato", 68},
        {"resonance", 71}, {"release", 72},   {"attack", 73},     {"cutoff", 74}};
    return names;
}

// Emit only the interior of the ramp. Both endpoints are supplied by
// the caller, which also handles simultaneous changes in written order.
template <class Emit>
void interpolateLane(std::int64_t start, int from, std::int64_t end, int to, int ppq,
                     std::string_view shape, Emit emit) {
    if (shape == "step" || end <= start || from == to) return;
    const auto interval = std::max(1, ppq / 16);
    int last = from;
    // A pickup can put the end within one interval of INT64_MAX.
    for (auto tick = start; end - tick > interval;) {
        tick += interval;
        double phase = static_cast<double>(tick - start) / static_cast<double>(end - start);
        if (shape == "slow")
            phase *= phase;
        else if (shape == "fast")
            phase = 1 - (1 - phase) * (1 - phase);
        const int value = static_cast<int>(std::lround(from + (to - from) * phase));
        if (value != last) emit(tick, value);
        last = value;
    }
}
}  // namespace supple::notation

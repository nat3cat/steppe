// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Sounds that are cut into files, and how a cut that is stretched is measured.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <numbers>
#include <vector>

namespace join_sounds {
constexpr double kRate = 48000;
using Samples = std::vector<float>;
using Sound = std::function<double(double)>;  // at a time in seconds

inline double sine(double t) { return .4 * std::sin(2 * std::numbers::pi * 220.3 * t + .7); }
inline double chord(double t) {
    double y = 0;
    for (const double hz : {196., 246.94, 293.66, 392.1, 587.3, 1174.7})
        y += .1 * std::sin(2 * std::numbers::pi * hz * t + hz);
    return y;
}
inline double bass(double t) {
    double y = 0;
    for (int k = 1; k < 14; ++k)
        y += .3 / k * std::sin(2 * std::numbers::pi * 55.7 * k * t + k * k);
    return y;
}
// Pulses of a voice whose pitch sways, through three formants.
inline double voice(double t) {
    const double turns = 130 * t + 130 * .02 / 5 * std::sin(5 * t);
    double y = 0;
    for (int k = 1; k < 40; ++k) {
        double level = 0;
        for (const auto& [hz, wide] :
             {std::pair(600., 110.), std::pair(1100., 140.), std::pair(2600., 200.)})
            level += 1 / (1 + std::pow((k * 130 - hz) / wide, 2));
        y += .12 * level * std::sin(2 * std::numbers::pi * k * turns + .3 * k);
    }
    return y;
}
// Hits every .37 s that ring on, and a cymbal.
inline double drums(double t) {
    double y = 0;
    const auto hit = static_cast<int>(std::floor(t / .37));
    for (int h = std::max(0, hit - 4); h <= hit; ++h) {
        const double in = t - h * .37;
        y += .4 * std::exp(-in * 7) *
             std::sin(2 * std::numbers::pi * (90 + 60 * std::exp(-in * 30)) * in);
        for (int k = 0; k < 12; ++k)
            y += .012 * std::exp(-in * 3) *
                 std::sin(2 * std::numbers::pi * (3100. + 613.7 * k + 37 * (h % 5)) * in + k * k);
    }
    return y;
}

inline double rms(const Samples& y, std::int64_t from, std::int64_t to) {
    double sum = 0;
    for (std::int64_t k = from; k < to; ++k)
        sum += double(y[std::size_t(k)]) * double(y[std::size_t(k)]);
    return std::sqrt(sum / double(to - from));
}
inline std::int64_t frames(double seconds) { return std::llround(seconds * kRate); }
inline double dB(double x) { return 20 * std::log10(std::max(x, 1e-9)); }

// The peak of what is above 5 kHz within 5 ms of `at`, to the level around it.
inline double click(const Samples& y, std::int64_t at) {
    constexpr int kSide = 200;
    static const std::vector<double> taps = [] {
        std::vector<double> h(2 * kSide + 1);
        for (int k = -kSide; k <= kSide; ++k) {
            const double x = std::numbers::pi * k, c = 5000 / (kRate / 2);
            const double window = .5 + .5 * std::cos(std::numbers::pi * k / (kSide + 1));
            h[std::size_t(k + kSide)] =
                ((k == 0 ? 1 : 0) - (k == 0 ? c : std::sin(c * x) / x)) * window;
        }
        return h;
    }();
    double most = 0;
    for (std::int64_t k = at - 240; k < at + 240; ++k) {
        double sum = 0;
        for (int i = -kSide; i <= kSide; ++i)
            sum += taps[std::size_t(i + kSide)] * double(y[std::size_t(k + i)]);
        most = std::max(most, std::abs(sum));
    }
    return dB(most / rms(y, at - 4800, at + 4800));
}
}  // namespace join_sounds

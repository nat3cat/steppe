// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

//
// Random-access pitched playback. Each read has the same bounded cost even
// for a deep transposition or a loose cloud of independently moving grains.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

#include "dsp/Fir.h"
#include "supple/script.h"
#include "supple/script_files.h"

namespace supple::script {
namespace detail {
namespace {

constexpr int kRadius = 48;
constexpr int kPhases = 128;
constexpr int kBands = 32;
constexpr double kRange = 0.66;
constexpr double kCross = 2.5;
constexpr double kFade = 0.125;

// Centre each new sample on the even sample of the previous octave.
// Keeping the same time origin lets a moving head blend adjacent octaves.
std::vector<float> halve(const std::vector<float>& x, const std::vector<double>& h) {
    std::vector<float> y((x.size() + 1) / 2);
    const size_t half = h.size() / 2;
    for (size_t i = 0; i < y.size(); ++i) {
        const size_t centre = i * 2;
        double sum = h[half] * static_cast<double>(x[centre]);
        // Every other coefficient of a half-band filter is zero.
        if (centre >= half && centre + half < x.size()) {
            for (size_t j = 1; j < half; j += 2)
                sum += h[half + j] *
                       (static_cast<double>(x[centre - j]) + static_cast<double>(x[centre + j]));
        } else {
            for (size_t j = 1; j < half; j += 2) {
                if (centre >= j) sum += h[half + j] * static_cast<double>(x[centre - j]);
                if (centre + j < x.size()) sum += h[half + j] * static_cast<double>(x[centre + j]);
            }
        }
        y[i] = static_cast<float>(sum);
    }
    return y;
}
}  // namespace

struct MeasuredAudio::Kernels {
    using Row = std::array<float, 2 * kRadius>;
    std::vector<std::array<Row, kPhases + 1>> rows;

    Kernels() : rows(kBands + 1) {
        const double beta = dsp::kaiserBeta(96.0);
        for (size_t phase = 0; phase <= kPhases; ++phase) {
            const double offset = (kRadius - 1) + static_cast<double>(phase) / kPhases;
            std::array<double, 2 * kRadius> window{};
            for (size_t i = 0; i < window.size(); ++i)
                window[i] = dsp::kaiser((static_cast<double>(i) - offset) / kRadius, beta);
            for (size_t b = 0; b <= kBands; ++b) {
                const double cutoff = 1.0 - kRange * static_cast<double>(b) / kBands;
                Row& row = rows[b][phase];
                double sum = 0.0;
                for (size_t i = 0; i < row.size(); ++i) {
                    const double t = static_cast<double>(i) - offset;
                    const double v = window[i] * dsp::sinc(cutoff * t);
                    row[i] = static_cast<float>(v);
                    sum += v;
                }
                for (float& v : row) v = static_cast<float>(static_cast<double>(v) / sum);
            }
        }
    }

    double read(const std::vector<float>& x, double frame, double speed) const {
        // Ease the transition band in around unity so a slow pitch bend
        // through the original speed has no switch in brightness.
        const double roll = std::min(0.042, 0.55 * std::abs(speed - 1.0));
        const double band = (1.0 - 1.0 / std::max(1.0, speed) + roll) * (kBands / kRange);
        const auto b = static_cast<size_t>(band);
        const double whole = std::floor(frame);
        const double phase = (frame - whole) * kPhases;
        const auto p = static_cast<size_t>(phase);
        const Row& a0 = rows[b][p];
        const Row& a1 = rows[b][p + 1];
        const Row& b0 = rows[b + 1][p];
        const Row& b1 = rows[b + 1][p + 1];

        const auto centre = static_cast<size_t>(whole);
        const size_t from = centre >= kRadius - 1 ? 0 : kRadius - 1 - centre;
        const size_t to = std::min(a0.size(), x.size() - centre + (kRadius - 1));
        // Four independent lanes let the compiler use packed operations
        // without reassociating floating point sums. At a file end, read
        // the same taps with silence beyond the first or last frame.
        auto dot = [&](const Row& a) {
            std::array<float, 4> s{};
            if (from == 0 && to == a0.size()) {
                const float* input = x.data() + (centre - (kRadius - 1));
                for (size_t i = 0; i < a.size(); i += 4)
                    for (size_t k = 0; k < 4; ++k) s[k] += a[i + k] * input[i + k];
            } else {
                for (size_t i = from; i < to; ++i) s[i % 4] += a[i] * x[centre + i - (kRadius - 1)];
            }
            return static_cast<double>(s[0]) + static_cast<double>(s[1]) +
                   static_cast<double>(s[2]) + static_cast<double>(s[3]);
        };
        const double s0 = dot(a0), s1 = dot(a1), t0 = dot(b0), t1 = dot(b1);
        const double mix = phase - static_cast<double>(p);
        const double f = s0 + (s1 - s0) * mix;
        const double g = t0 + (t1 - t0) * mix;
        return f + (g - f) * (band - static_cast<double>(b));
    }
};

void MeasuredAudio::prepareSampler() {
    // Shared once per module. Only the loader encounters the static guard.
    static const Kernels bank;
    kernels = &bank;
    const auto h = dsp::lowpassKernel(81, 0.25);
    const auto* source = &audio.channel;
    for (auto& octave : octaves) {
        octave.resize(source->size());
        for (size_t c = 0; c < octave.size(); ++c) octave[c] = halve((*source)[c], h);
        source = &octave;
    }
}

double MeasuredAudio::pitched(int channel, double frame, double speed) const {
    if (!kernels || channel < 0 || !(frame >= 0.0 && frame < static_cast<double>(audio.frames())) ||
        !std::isfinite(speed))
        return 0.0;
    const size_t c = std::min(static_cast<size_t>(channel), audio.channel.size() - 1);
    const auto* x = &audio.channel[c];
    speed = std::min(64.0, std::abs(speed));
    if (speed == 1.0 && frame == std::floor(frame))
        return static_cast<double>((*x)[static_cast<size_t>(frame)]);
    size_t index = 0;
    while (speed > kCross) {
        x = &octaves[index++][c];
        speed *= 0.5;
        frame *= 0.5;
    }
    const double y = kernels->read(*x, frame, speed);
    if (speed <= kCross - kFade || index == octaves.size()) return y;
    const double z = kernels->read(octaves[index][c], frame * 0.5, speed * 0.5);
    const double u = (speed - (kCross - kFade)) / kFade;
    return y + (z - y) * u * u * (3.0 - 2.0 * u);
}
}  // namespace detail

double AudioFile::readPitched(int channel, double frame, double speed) const {
    if (!contents_) return 0.0;
    return contents_->kernels ? contents_->pitched(channel, frame, speed) : read(channel, frame);
}
}  // namespace supple::script

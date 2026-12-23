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

constexpr int kPhases = 128;
constexpr int kBands = 64;
constexpr double kRange = 0.6875;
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
    // Keep a generous transition band above hearing. At each doubling
    // of the project rate we can spend half as many taps. The crossover
    // and cutoff margin keep images out of the audible band.
    const size_t radius;
    const double cross;
    std::vector<float> rows;

    explicit Kernels(size_t r)
        : radius(r), cross(r == 48 ? 2.375 : 2.25), rows((kBands + 1) * (kPhases + 1) * 2 * r) {
        const double beta = dsp::kaiserBeta(96.0);
        for (size_t phase = 0; phase <= kPhases; ++phase) {
            const double half = static_cast<double>(radius);
            const double offset = (half - 1.0) + static_cast<double>(phase) / kPhases;
            std::array<double, 96> window{};
            for (size_t i = 0; i < 2 * radius; ++i)
                window[i] = dsp::kaiser((static_cast<double>(i) - offset) / half, beta);
            for (size_t b = 0; b <= kBands; ++b) {
                const double cutoff = 1.0 - kRange * static_cast<double>(b) / kBands;
                float* row = rows.data() + (b * (kPhases + 1) + phase) * 2 * radius;
                double sum = 0.0;
                for (size_t i = 0; i < 2 * radius; ++i) {
                    const double t = static_cast<double>(i) - offset;
                    const double v = window[i] * dsp::sinc(cutoff * t);
                    row[i] = static_cast<float>(v);
                    sum += v;
                }
                for (size_t i = 0; i < 2 * radius; ++i)
                    row[i] = static_cast<float>(static_cast<double>(row[i]) / sum);
            }
        }
    }

    double read(const std::vector<float>& x, double frame, double speed) const {
        if (radius == 48) return interpolate<48>(x, frame, speed);
        if (radius == 24) return interpolate<24>(x, frame, speed);
        return interpolate<12>(x, frame, speed);
    }

    template <size_t kRadius>
    double interpolate(const std::vector<float>& x, double frame, double speed) const {
        // Ease the transition band in around unity so a slow pitch bend
        // through the original speed has no switch in brightness.
        constexpr size_t taps = 2 * kRadius;
        constexpr double margin = kRadius == 48 ? .032 : kRadius == 24 ? .086 : .120;
        const double roll = std::min(margin, 0.9 * std::abs(speed - 1.0));
        const double band = (1.0 - 1.0 / std::max(1.0, speed) + roll) * (kBands / kRange);
        const auto b = std::min(static_cast<size_t>(band), static_cast<size_t>(kBands - 1));
        const double whole = std::floor(frame);
        const double phase = (frame - whole) * kPhases;
        const auto p = static_cast<size_t>(phase);
        const float* a0 = rows.data() + (b * (kPhases + 1) + p) * taps;
        const float* a1 = a0 + taps;
        const float* b0 = a0 + (kPhases + 1) * taps;
        const float* b1 = b0 + taps;

        const auto centre = static_cast<size_t>(whole);
        const size_t from = centre >= kRadius - 1 ? 0 : kRadius - 1 - centre;
        const size_t to = std::min(taps, x.size() - centre + (kRadius - 1));
        // Four independent lanes let the compiler use packed operations
        // without reassociating floating point sums. At a file end, read
        // the same taps with silence beyond the first or last frame.
        auto dot = [&](const float* a) {
            std::array<float, 4> s{};
            if (from == 0 && to == taps) {
                const float* input = x.data() + (centre - (kRadius - 1));
                for (size_t i = 0; i < taps; i += 4)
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

void MeasuredAudio::findAttacks() {
    attacks.clear();
    if (audio.frames() == 0 || !(audio.sampleRate > 0.0)) return;
    // Energy of the waveform and its first two differences. A hat on
    // top of a sustained bass can be almost invisible in broadband RMS.
    // Sum energies to keep anti-phase recordings useful.
    using Bands = std::array<double, 3>;
    const size_t hop = static_cast<size_t>(std::max(1.0, std::round(audio.sampleRate * .001)));
    const size_t count = (audio.frames() + hop - 1) / hop;
    std::vector<Bands> flux(count + 18);
    for (const auto& channel : audio.channel) {
        double last = 0.0, previous = 0.0;
        size_t i = 0;
        for (size_t n = 0; n < count; ++n) {
            Bands& row = flux[n + 16];
            const size_t end = std::min(i + hop, channel.size());
            for (; i < end; ++i) {
                const double x = static_cast<double>(channel[i]);
                const double d = x - last, dd = d - previous;
                last = x;
                previous = d;
                row[0] += x * x;
                row[1] += d * d;
                row[2] += dd * dd;
            }
        }
    }
    Bands ceiling{1e-16, 1e-16, 1e-16};
    for (const Bands& row : flux)
        for (size_t j = 0; j < 3; ++j) ceiling[j] = std::max(ceiling[j], row[j]);
    for (Bands& row : flux)
        for (size_t j = 0; j < 3; ++j) row[j] = std::sqrt(row[j] / ceiling[j]);

    // Look ahead by two small windows. The nearest energetic rise wins
    // ties. Compare against a peak over 16 ms so that a resonating note
    // does not trigger anew on every zero crossing.
    std::vector<double> score(count + 2);
    for (size_t n = 16; n < count + 16; ++n) {
        for (size_t j = 0; j < 3; ++j) {
            const double peak = std::max({flux[n][j], .95 * flux[n + 1][j], .89 * flux[n + 2][j]});
            double history = 0.0;
            for (size_t k = n - 16; k < n; ++k) history = std::max(history, flux[k][j]);
            if (peak <= 1.34 * history) continue;
            const double rise = (peak - 1.34 * history) / (peak + .015);
            score[n - 15] = std::max(score[n - 15], rise * std::pow(peak, .225));
        }
    }
    for (size_t n = 1; n <= count; ++n) {
        if (score[n] < .08 || score[n] <= score[n - 1] || score[n] < score[n + 1]) continue;
        const auto frame = static_cast<int>((n - 1) * hop);
        if (!attacks.empty() && frame - attacks.back().frame < static_cast<int>(18 * hop)) {
            if (score[n] <= attacks.back().strength) continue;
            attacks.pop_back();
        }
        attacks.push_back({frame, score[n]});
    }
}

void MeasuredAudio::prepareSampler() {
    findAttacks();
    // Shared once per module. Only the loader encounters the static guard.
    if (audio.sampleRate >= 160000.0) {
        static const Kernels bank(12);
        kernels = &bank;
    } else if (audio.sampleRate >= 80000.0) {
        static const Kernels bank(24);
        kernels = &bank;
    } else {
        static const Kernels bank(48);
        kernels = &bank;
    }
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
    while (speed > kernels->cross) {
        x = &octaves[index++][c];
        speed *= 0.5;
        frame *= 0.5;
    }
    const double y = kernels->read(*x, frame, speed);
    if (speed <= kernels->cross - kFade || index == octaves.size()) return y;
    const double z = kernels->read(octaves[index][c], frame * 0.5, speed * 0.5);
    const double u = (speed - (kernels->cross - kFade)) / kFade;
    return y + (z - y) * u * u * (3.0 - 2.0 * u);
}
}  // namespace detail

double AudioFile::readPitched(int channel, double frame, double speed) const {
    if (!contents_) return 0.0;
    return contents_->kernels ? contents_->pitched(channel, frame, speed) : read(channel, frame);
}

int AudioFile::onsets() const {
    return contents_ ? static_cast<int>(contents_->attacks.size()) : 0;
}
int AudioFile::onsetFrame(int index) const {
    if (index < 0 || index >= onsets()) return -1;
    return contents_->attacks[static_cast<size_t>(index)].frame;
}
double AudioFile::onsetStrength(int index) const {
    if (index < 0 || index >= onsets()) return 0.0;
    return contents_->attacks[static_cast<size_t>(index)].strength;
}
int AudioFile::nearestOnset(int frame) const {
    if (!contents_ || contents_->attacks.empty()) return -1;
    const auto& list = contents_->attacks;
    const auto it =
        std::lower_bound(list.begin(), list.end(), frame,
                         [](const detail::MeasuredAudio::Attack& p, int x) { return p.frame < x; });
    if (it == list.begin()) return 0;
    const int i = static_cast<int>(it - list.begin());
    return it == list.end() || frame - (it - 1)->frame <= it->frame - frame ? i - 1 : i;
}
}  // namespace supple::script

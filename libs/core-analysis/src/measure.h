// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// What the measurements share (internal): the checks and downmix of a signal,
// statistics, and the one short-time transform.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <span>
#include <vector>

#include "supple/analysis/analysis.h"
#include "supple/dsp/dsp.h"
#include "supple/dsp/kernels.h"

namespace supple::analysis {

// Statistics leave out what is quieter than this (RMS, -70 dBFS).
inline const double kSilence = std::pow(10.0, -70.0 / 20.0);

inline constexpr std::array<double, kBandCount + 1> kBandEdges = {20,   60,   250,  500,
                                                                  2000, 4000, 6000, 20000};

// The channels match the layout, and the rate is one we measure at.
Status validate(const Signal& s);
// The mean of a stereo signal; of a surround one, weighted as BS.1770 weighs
// its channels, without the LFE.
std::vector<double> downmix(const Signal& s);

double percentile(std::vector<double> v, double p);  // NaN when empty
Stats stats(const std::vector<double>& v);
double rms(const double* x, std::size_t n);
// At most `maxPoints` of the values, evenly spaced.
std::vector<double> decimate(const std::vector<double>& v, std::size_t maxPoints);

// The least-squares line through points.
struct Line {
    double meanX = 0.0, meanY = 0.0, slope = 0.0;
};
Line fit(const std::vector<double>& xs, const std::vector<double>& ys);

// Hann transform with a quarter-window hop. Consumers keep only the
// statistics they need. Each call overwrites the preceding frame.
struct Stft {
    const std::size_t n, hop;
    const double fs;
    double norm;
    dsp::RealFft fft;
    std::vector<double> window, input, power;
    std::vector<std::complex<double>> spec;

    static std::size_t nearestPowerOfTwo(double x) {
        const double l = std::round(std::log2(std::max(16.0, x)));
        return static_cast<std::size_t>(1) << static_cast<int>(l);
    }

    explicit Stft(double rate, double seconds = 0.0427)
        : n(nearestPowerOfTwo(seconds * rate)),
          hop(n / 4),
          fs(rate),
          window(n),
          input(n),
          power(n / 2 + 1),
          spec(power.size()) {
        fft.prepare(n);
        double w2 = 0.0;
        for (std::size_t i = 0; i < n; ++i) {
            window[i] = dsp::kernel::hann(i, n);
            w2 += window[i] * window[i];
        }
        norm = 2.0 / (static_cast<double>(n) * w2);
    }

    // One final zero-padded frame if the last complete window ends early.
    std::size_t count(std::size_t samples) const {
        return samples <= n ? 1 : 1 + (samples - n + hop - 1) / hop;
    }

    void transform(std::span<const double> x, std::size_t t) {
        const std::size_t start = std::min(t * hop, x.size());
        const std::size_t avail = std::min(n, x.size() - start);
        for (std::size_t i = 0; i < n; ++i) input[i] = i < avail ? x[start + i] * window[i] : 0.0;
        fft.forward(input, spec);
    }

    std::span<const double> frame(std::span<const double> x, std::size_t t) {
        transform(x, t);
        for (std::size_t k = 0; k < power.size(); ++k) power[k] = std::norm(spec[k]) * norm;
        power.front() *= 0.5;
        power.back() *= 0.5;
        return power;
    }

    void accumulate(std::span<const double> x, std::span<double> sum) {
        for (std::size_t t = 0; t < count(x.size()); ++t) {
            const auto p = frame(x, t);
            for (std::size_t k = 0; k < p.size(); ++k) sum[k] += p[k];
        }
    }

    double freq(std::size_t k) const {
        return static_cast<double>(k) * fs / static_cast<double>(n);
    }
    // Power in [lo, hi) Hz of a spectrum, bins as intervals (fractional overlap).
    double bandPower(const std::vector<double>& p, double lo, double hi) const {
        const double df = fs / static_cast<double>(n);
        double sum = 0.0;
        for (std::size_t k = 1; k < p.size(); ++k) {
            const double a = (static_cast<double>(k) - 0.5) * df,
                         b = (static_cast<double>(k) + 0.5) * df;
            const double overlap = std::min(b, hi) - std::max(a, lo);
            if (overlap > 0.0) sum += p[k] * overlap / df;
        }
        return sum;
    }
};

LoudnessReport loudnessOf(const Signal& s);
// Adds each frame's power to `midPower` too, when it is not empty.
SpectralReport spectralOf(Stft& st, std::span<const double> x, std::span<double> midPower);
HarmonicReport harmonicOf(const std::vector<double>& x, double fs, std::pair<double, double> range,
                          int maxFrames);
EnvelopeReport envelopeOf(const std::vector<double>& x, double fs, std::optional<double> noteOff);
// `mono` is the downmix and `midPower` its accumulated spectrum. `loudness` is
// the signal's when it was measured.
StereoReport stereoOf(const Signal& s, bool monoLoss, const LoudnessReport* loudness, Stft& st,
                      std::vector<double> mono, const std::vector<double>& midPower);

}  // namespace supple::analysis

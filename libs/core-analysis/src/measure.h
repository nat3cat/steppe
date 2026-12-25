// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// What the measurements share (internal): the checks of a signal, its downmix as
// it is read, statistics, and the one short-time transform.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "supple/analysis/analysis.h"
#include "supple/dsp/dsp.h"
#include "supple/dsp/kernels.h"

namespace supple::analysis {

// Statistics leave out what is quieter than this (RMS, -70 dBFS).
inline const double kSilence = std::pow(10.0, -70.0 / 20.0);

inline constexpr std::array<double, kBandCount + 1> kBandEdges = {20,   60,   250,  500,
                                                                  2000, 4000, 6000, 20000};

std::size_t channelsOf(Layout layout);
// The channels match the layout, and the rate is one we measure at.
Status validate(double sampleRate, std::size_t channels, std::optional<Layout> layout);
Status validate(const FrameSource& s, std::optional<Layout> layout);
Status validate(const Signal& s);

Status finite(const float* const* in, std::size_t channels, std::size_t count);

// A held signal as a source.
class SignalSource final : public FrameSource {
  public:
    explicit SignalSource(const Signal& s) : s_(s) {}
    double sampleRate() const override { return s_.sampleRate; }
    std::size_t channels() const override { return s_.channels.size(); }
    std::int64_t frames() const override { return s_.frames; }
    Status read(std::int64_t first, std::size_t count, float* const* out) override {
        for (std::size_t c = 0; c < s_.channels.size(); ++c)
            std::copy_n(s_.channels[c] + first, count, out[c]);
        return {};
    }

  private:
    const Signal& s_;
};
// Refuses a sample that is no number.
class FiniteSource final : public FrameSource {
  public:
    explicit FiniteSource(FrameSource& from) : from_(from) {}
    double sampleRate() const override { return from_.sampleRate(); }
    std::size_t channels() const override { return from_.channels(); }
    std::int64_t frames() const override { return from_.frames(); }
    Status read(std::int64_t first, std::size_t count, float* const* out) override;

  private:
    FrameSource& from_;
};

// One value for each frame, worked out from its channels.
using Mix = std::function<void(const float* const* in, std::size_t count, double* out)>;
// The mean of a stereo signal; of a surround one, weighted as BS.1770 weighs
// its channels, without the LFE.
Mix downmix(Layout layout);

// A signal's mix as if it were held, though only a window of it is.
class Samples {
  public:
    Samples(FrameSource& source, Mix mix);
    std::int64_t size() const { return source_.frames(); }
    // Frames [first, first + count), which lie within size(), until the next
    // call. Null once the source has failed.
    const double* at(std::int64_t first, std::size_t count);
    const Status& status() const { return status_; }

  private:
    static constexpr std::int64_t kWindow = 65536;
    FrameSource& source_;
    Mix mix_;
    std::optional<FrameBlock> block_;
    std::vector<double> window_;
    std::int64_t first_ = 0, held_ = 0;
    Status status_;
};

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
    std::int64_t count(std::int64_t samples) const {
        const auto size = static_cast<std::int64_t>(n), step = static_cast<std::int64_t>(hop);
        return samples <= size ? 1 : 1 + (samples - size + step - 1) / step;
    }
    // Where frame t starts and how much of it there is.
    std::pair<std::int64_t, std::size_t> place(std::int64_t samples, std::int64_t t) const {
        const std::int64_t start = std::min(t * static_cast<std::int64_t>(hop), samples);
        return {start,
                static_cast<std::size_t>(std::min(static_cast<std::int64_t>(n), samples - start))};
    }

    // False once the samples cannot be read.
    bool transform(Samples& x, std::int64_t t) {
        const auto [start, avail] = place(x.size(), t);
        const double* in = x.at(start, avail);
        if (!in) return false;
        for (std::size_t i = 0; i < n; ++i) input[i] = i < avail ? in[i] * window[i] : 0.0;
        fft.forward(input, spec);
        return true;
    }

    // Empty once the samples cannot be read.
    std::span<const double> frame(Samples& x, std::int64_t t) {
        if (!transform(x, t)) return {};
        for (std::size_t k = 0; k < power.size(); ++k) power[k] = std::norm(spec[k]) * norm;
        power.front() *= 0.5;
        power.back() *= 0.5;
        return power;
    }

    void accumulate(Samples& x, std::span<double> sum) {
        for (std::int64_t t = 0; t < count(x.size()); ++t) {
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

Result<LoudnessReport> loudnessOf(FrameSource& s, Layout layout);
// These stop where the samples cannot be read, and Samples::status() says why.
// Adds each frame's power to `midPower` too, when it is not empty.
SpectralReport spectralOf(Stft& st, Samples& x, std::span<double> midPower);
HarmonicReport harmonicOf(Samples& x, double fs, std::pair<double, double> range, int maxFrames);
EnvelopeReport envelopeOf(Samples& x, double fs, std::optional<double> noteOff);
// `midPower` is the downmix's accumulated spectrum. `loudness` is the signal's
// when it was measured.
Result<StereoReport> stereoOf(FrameSource& s, bool monoLoss, const LoudnessReport* loudness,
                              Stft& st, const std::vector<double>& midPower);

}  // namespace supple::analysis

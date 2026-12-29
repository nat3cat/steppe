// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#pragma once

#include <array>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "supple/base/rt.h"

namespace supple::dsp {

struct Coefficients {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
};
// The two filters of BS.1770's K-weighting. At 48 kHz they are the published ones.
Coefficients kShelf(double sampleRate);
Coefficients kHighpass(double sampleRate);

class BiquadFilter {
  public:
    void set(Coefficients c) {
        c_ = c;
        reset();
    }
    void reset() SUPPLE_RT { s1_ = s2_ = 0; }
    double process(double x) SUPPLE_RT {
        const double y = c_.b0 * x + s1_;
        s1_ = c_.b1 * x - c_.a1 * y + s2_;
        s2_ = c_.b2 * x - c_.a2 * y;
        return y;
    }
    Coefficients coefficients() const { return c_; }

  private:
    Coefficients c_;
    double s1_ = 0, s2_ = 0;
};

// Streaming linear-phase interpolator: 32 input taps per phase, Kaiser beta 8.6,
// sinc cutoff 0.94 of input Nyquist. Group delay is 15.5 input samples. Zero padded at start.
class PolyphaseUpsampler {
  public:
    void prepare(int factor);
    void reset() SUPPLE_RT;
    int factor() const { return factor_; }
    void process(float input, std::span<double> output) SUPPLE_RT;

  private:
    int factor_ = 1;
    std::vector<double> coefficients_;
    std::array<double, 32> delay_{};
    std::size_t head_ = 0;
};

// Offline arbitrary-ratio, windowed-sinc polyphase resampling. At least 64 taps,
// scaled for downsampling ratio,
// Kaiser beta 10.5, sinc cutoff 0.90 of the lower Nyquist.
std::vector<float> resample(std::span<const float> input, double sourceRate, double targetRate);

// resample() a window at a time, for audio that is not held whole: any output
// frames, in any order, are resample()'s own, bit for bit. An output frame is a
// function of its index and the input around it alone; nothing accumulates.
class WindowedResampler {
  public:
    WindowedResampler() = default;
    // For an input of `inputFrames`. frames() is 0 where resample() gives nothing.
    WindowedResampler(std::int64_t inputFrames, double sourceRate, double targetRate);

    std::int64_t frames() const { return frames_; }
    // The input frames [first, first + count) that output [first, first + count)
    // reads, cut to the input.
    struct Window {
        std::int64_t first = 0, count = 0;
    };
    Window reads(std::int64_t first, std::int64_t count) const;
    // Output [first, first + output.size()), which lies within frames().
    // `input` holds the frames reads() names for it. Does not allocate.
    void process(std::int64_t first, std::span<const float> input, std::span<float> output) const;

    // The same for an input that doesn't go straight on: what is heard `position` input frames in,
    // of the taps() frames from firstTap(position) on.
    double position(std::int64_t frame) const { return static_cast<double>(frame) / rateRatio_; }
    int taps() const { return taps_; }
    static int tapsFor(double step);
    std::int64_t firstTap(double position) const;
    float at(double position, std::span<const float> input) const;

  private:
    // The taps for what lies between two input frames.
    const double* phaseOf(double position, std::int64_t base) const;

    std::int64_t inputFrames_ = 0, frames_ = 0;
    double rateRatio_ = 1;
    int taps_ = 0, center_ = 0;
    std::vector<double> table_;  // every phase's taps
};

class RealFft {
  public:
    void prepare(std::size_t size) { size_ = size; }
    std::size_t size() const { return size_; }
    // Any size. Both directions allocate, so not on the audio thread.
    bool forward(std::span<const double> input, std::span<std::complex<double>> output);
    // size/2 + 1 bins to size real samples, scaled by 1/size, so that
    // inverse(forward(x)) == x.
    bool inverse(std::span<const std::complex<double>> input, std::span<double> output);

  private:
    std::size_t size_ = 0;
};

class DenormalGuard {
  public:
    DenormalGuard() SUPPLE_RT;
    ~DenormalGuard() SUPPLE_RT;

  private:
    [[maybe_unused]] std::uint64_t previous_ = 0;
};

}  // namespace supple::dsp

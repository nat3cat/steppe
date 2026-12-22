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

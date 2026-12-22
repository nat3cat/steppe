// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// The smoothing and delay the engine runs on every plug-in: parameter glides,
// the bypass crossfade, and the dry path's latency. Real-time safe after
// prepare(). The DSP library is in framework/dsp.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace supple::dsp {

// One-pole exponential smoother. Natural for gains and cutoffs: it never
// overshoots and costs one multiply-add per sample. Snaps to the target once
// within its precision of it (1e-9 unless set), so a settled smoother costs
// nothing extra and never leaves an endless subnormal residue behind. Set the
// precision in proportion to the range it moves over: 1e-9 of a 200 ms
// range takes far longer to reach than 1e-9 of a gain.
class Smoother {
  public:
    void setTime(double milliseconds, double sampleRate) {
        const double samples = std::max(1.0, milliseconds * 0.001 * sampleRate);
        coefficient_ = std::exp(-1.0 / samples);
    }
    void set(double target, bool snap = false) {
        target_ = target;
        if (snap) current_ = target;
    }
    void reset(double value) { current_ = target_ = value; }
    void setPrecision(double epsilon) { epsilon_ = epsilon > 0.0 ? epsilon : 1e-9; }
    double next() {
        if (current_ != target_) {
            current_ = target_ + coefficient_ * (current_ - target_);
            if (std::fabs(current_ - target_) < epsilon_) current_ = target_;
        }
        return current_;
    }
    double value() const { return current_; }
    double target() const { return target_; }
    bool settled() const { return current_ == target_; }

  private:
    double current_ = 0.0;
    double target_ = 0.0;
    double coefficient_ = 0.0;
    double epsilon_ = 1e-9;
};

// Linear ramp of fixed duration. Use it for crossfades, where the fade must
// finish exactly rather than approach asymptotically.
class Ramp {
  public:
    void setTime(double milliseconds, double sampleRate) {
        length_ = std::max(1, static_cast<int>(std::lround(milliseconds * 0.001 * sampleRate)));
    }
    void set(double target, bool snap = false) {
        if (snap) {
            value_ = target_ = target;
            remaining_ = 0;
            return;
        }
        if (target == target_) return;
        target_ = target;
        remaining_ = length_;
        step_ = (target_ - value_) / remaining_;
    }
    double next() {
        if (remaining_ > 0) {
            value_ += step_;
            if (--remaining_ == 0) value_ = target_;
        }
        return value_;
    }
    double value() const { return value_; }
    double target() const { return target_; }
    bool settled() const { return remaining_ == 0; }

  private:
    double value_ = 0.0;
    double target_ = 0.0;
    double step_ = 0.0;
    int remaining_ = 0;
    int length_ = 1;
};

// Fixed-capacity delay line. process(x, d) writes x and returns the sample
// written d calls ago; d = 0 returns x.
class DelayLine {
  public:
    void prepare(int maxDelay) {
        size_t size = 1;
        while (size < static_cast<size_t>(std::max(0, maxDelay)) + 1) size <<= 1;
        buffer_.assign(size, 0.0);
        mask_ = size - 1;
        write_ = 0;
    }
    void clear() { std::fill(buffer_.begin(), buffer_.end(), 0.0); }
    int capacity() const { return static_cast<int>(mask_); }
    double process(double x, int delay) {
        buffer_[write_] = x;
        const double y = buffer_[(write_ - static_cast<size_t>(delay)) & mask_];
        write_ = (write_ + 1) & mask_;
        return y;
    }

  private:
    std::vector<double> buffer_{0.0};
    size_t mask_ = 0;
    size_t write_ = 0;
};

}  // namespace supple::dsp

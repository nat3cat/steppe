// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Sources: a seeded random generator, noise, and band-limited oscillators.
//
// Phase is a fraction of a cycle, [0, 1). Everything here is deterministic:
// the same seed, settings and calls give the same samples on every platform,
// which is what lets a test, a bounce and a reset() agree.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "dsp/Math.h"

namespace supple::dsp {

// PCG32 (Melissa O'Neill): small, fast, statistically sound, and the same
// sequence everywhere -- unlike std::uniform_real_distribution, whose output
// differs between standard libraries.
class Random {
  public:
    explicit Random(uint64_t seed = 0x853c49e6748fea9bull) { reseed(seed); }
    void reseed(uint64_t seed) {
        state_ = 0;
        next();
        state_ += seed;
        next();
    }

    uint32_t next() {
        const uint64_t old = state_;
        state_ = old * 6364136223846793005ull + kIncrement;
        const uint32_t shifted = static_cast<uint32_t>(((old >> 18u) ^ old) >> 27u);
        const uint32_t rotation = static_cast<uint32_t>(old >> 59u);
        return (shifted >> rotation) | (shifted << ((32u - rotation) & 31u));
    }
    // [0, 1)
    double uniform() { return next() * (1.0 / 4294967296.0); }
    // [-1, 1)
    double bipolar() { return 2.0 * uniform() - 1.0; }
    // 0 .. n - 1
    uint32_t below(uint32_t n) { return n == 0 ? 0 : static_cast<uint32_t>(uniform() * n); }
    // Mean 0, standard deviation 1 (Box-Muller; one draw per two uniforms).
    double gaussian() {
        const double u = 1.0 - uniform(), v = uniform();
        return std::sqrt(-2.0 * std::log(u)) * std::cos(2.0 * kPi * v);
    }

  private:
    static constexpr uint64_t kIncrement = 1442695040888963407ull;
    uint64_t state_ = 0;
};

// White, pink (-3 dB an octave: Paul Kellet's filter) and brown (-6 dB an
// octave) noise, each about as loud as the others, peaks near 1.
class Noise {
  public:
    explicit Noise(uint64_t seed = 1) : random_(seed) {}
    void reseed(uint64_t seed) {
        random_.reseed(seed);
        for (double& b : pink_) b = 0.0;
        brown_ = 0.0;
    }
    double white() { return random_.bipolar(); }
    double pink() {
        const double w = white();
        pink_[0] = 0.99886 * pink_[0] + w * 0.0555179;
        pink_[1] = 0.99332 * pink_[1] + w * 0.0750759;
        pink_[2] = 0.96900 * pink_[2] + w * 0.1538520;
        pink_[3] = 0.86650 * pink_[3] + w * 0.3104856;
        pink_[4] = 0.55000 * pink_[4] + w * 0.5329522;
        pink_[5] = -0.7616 * pink_[5] - w * 0.0168980;
        const double y = pink_[0] + pink_[1] + pink_[2] + pink_[3] + pink_[4] + pink_[5] + pink_[6] + w * 0.5362;
        pink_[6] = w * 0.115926;
        return y * 0.11;
    }
    double brown() {
        brown_ = 0.998 * brown_ + 0.02 * white();
        return std::clamp(brown_ * 3.5, -1.0, 1.0);
    }

  private:
    Random random_;
    double pink_[7] = {};
    double brown_ = 0.0;
};

// A phase accumulator.
struct Phasor {
    double phase = 0.0;      // [0, 1)
    double increment = 0.0;  // cycles per sample

    void setFrequency(double hz, double sampleRate) { increment = hz / sampleRate; }
    // The phase for this sample, then advances.
    double tick() {
        const double p = phase;
        phase += increment;
        phase -= std::floor(phase);
        return p;
    }
};

// The polyBLEP residual: what turns a naive step of 2 (+1 to -1, a saw's
// reset) at phase 0 into a band-limited one, over the sample either side of
// it (Valimaki and Huovilainen). t is the phase, dt the increment.
inline double polyBlep(double t, double dt) {
    if (t < dt) {
        t /= dt;
        return t + t - t * t - 1.0;
    }
    if (t > 1.0 - dt) {
        t = (t - 1.0) / dt;
        return t * t + t + t + 1.0;
    }
    return 0.0;
}
// The same for a corner, a step in slope (Esqueda, Valimaki and Bilbao): the
// integral of the above, for a change of slope of 2 per sample.
inline double polyBlamp(double t, double dt) {
    if (t < dt) {
        t = t / dt - 1.0;
        return -t * t * t / 3.0;
    }
    if (t > 1.0 - dt) {
        t = (t - 1.0) / dt + 1.0;
        return t * t * t / 3.0;
    }
    return 0.0;
}

// The classic shapes, with their discontinuities smoothed by polyBLEP: far
// less aliasing than the naive shapes for the cost of a few operations. Up
// to about a quarter of the sample rate.
class Oscillator {
  public:
    enum class Shape { Sine, Saw, Square, Triangle };

    void setShape(Shape s) { shape_ = s; }
    void setFrequency(double hz, double sampleRate) {
        phasor_.setFrequency(std::clamp(hz, 0.0, 0.5 * sampleRate), sampleRate);
    }
    // The square's high part, as a fraction of the cycle: 0.5 is square.
    void setPulseWidth(double width) { width_ = std::clamp(width, 0.01, 0.99); }
    void setPhase(double phase) { phasor_.phase = phase - std::floor(phase); }
    double phase() const { return phasor_.phase; }

    double tick() {
        const double dt = phasor_.increment, t = phasor_.tick();
        switch (shape_) {
            case Shape::Sine: return std::sin(2.0 * kPi * t);
            case Shape::Saw: return 2.0 * t - 1.0 - polyBlep(t, dt);
            case Shape::Square: {
                double y = t < width_ ? 1.0 : -1.0;
                y += polyBlep(t, dt);
                double down = t + 1.0 - width_;
                down -= std::floor(down);
                return y - polyBlep(down, dt);
            }
            case Shape::Triangle: {
                double y = 1.0 - 4.0 * std::fabs(t - 0.5);
                double half = t + 0.5;
                half -= std::floor(half);
                // The slope turns by 8 a cycle at each corner, 8 dt a
                // sample: up at 0, down at 1/2.
                y += 4.0 * dt * (polyBlamp(t, dt) - polyBlamp(half, dt));
                return y;
            }
        }
        return 0.0;
    }

  private:
    Phasor phasor_;
    Shape shape_ = Shape::Saw;
    double width_ = 0.5;
};

}  // namespace supple::dsp

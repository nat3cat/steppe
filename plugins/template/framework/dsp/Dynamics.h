// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// The parts of a compressor, limiter or gate: a level (EnvelopeFollower) and
// the static curve (GainComputer).
//
//   level = follower.tick(state, sidechain);                // linear
//   gain  = dbToGain(computer.gainDb(gainToDb(level)));     // <= 1
//   out   = in * gain;
#pragma once

#include <algorithm>
#include <cmath>

#include "dsp/Math.h"

namespace supple::dsp {

// The coefficient that brings a one-pole within 1/e of its target in `ms`.
inline double timeCoefficient(double ms, double sampleRate) {
    const double samples = ms * 0.001 * sampleRate;
    return samples <= 0.0 ? 0.0 : std::exp(-1.0 / samples);
}

// The rectified signal through a one-pole that rises at the attack time and
// falls at the release time: the usual compressor detector.
class EnvelopeFollower {
  public:
    struct State {
        double envelope = 0.0;
    };
    void setTimes(double attackMs, double releaseMs, double sampleRate) {
        attack_ = timeCoefficient(attackMs, sampleRate);
        release_ = timeCoefficient(releaseMs, sampleRate);
    }
    double tick(State& s, double x) const {
        const double level = std::fabs(x);
        const double c = level > s.envelope ? attack_ : release_;
        s.envelope = level + c * (s.envelope - level);
        return s.envelope;
    }

  private:
    double attack_ = 0.0, release_ = 0.0;
};

// The static curve of a downward compressor: how many dB to turn a level
// down by. Below the knee nothing; above it, `ratio` dB in for each dB out;
// across the knee, a quadratic joining the two. An infinite ratio is a
// limiter.
struct GainComputer {
    double thresholdDb = -20.0;
    double ratio = 4.0;  // >= 1; std::numeric_limits<double>::infinity() for a limiter
    double kneeDb = 6.0;

    // The gain in dB, <= 0, for a detected level in dB.
    double gainDb(double levelDb) const {
        const double slope = 1.0 / std::max(ratio, 1.0) - 1.0;  // <= 0
        const double over = levelDb - thresholdDb;
        if (kneeDb > 0.0 && std::fabs(over) <= 0.5 * kneeDb) {
            const double into = over + 0.5 * kneeDb;
            return slope * into * into / (2.0 * kneeDb);
        }
        return over > 0.0 ? slope * over : 0.0;
    }
};

}  // namespace supple::dsp

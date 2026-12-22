// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The metronome's and the count-in's clicks, on the device's outputs 1/2. The
// main thread sets them; the callback plays them.
#pragma once

#include <atomic>
#include <cstdint>

#include "supple/base/rt.h"

namespace supple::engine::detail {
struct Plan;

class Metronome {
  public:
    // Main thread.
    void set(bool on, double gainDb);

    // The callback:
    // The beats of `k` frames of `p` from timeline frame `pos`, added to
    // out[0] and out[1] from `offset`.
    void play(const Plan& p, bool anticipative, float* const* out, std::uint32_t offset,
              std::int64_t pos, std::uint32_t k) SUPPLE_RT;
    // `k` frames of a count from its frame `pos`: a click each `beat` frames,
    // accented each `bar` of them.
    void count(float* const* out, std::uint32_t k, std::int64_t pos, std::int64_t beat, int bar,
               double rate) SUPPLE_RT;
    void silence() SUPPLE_RT { age_ = -1; }  // cuts the sounding click

  private:
    void start(bool accent, double rate) SUPPLE_RT;
    float sample() SUPPLE_RT;  // the sounding click's next (0 when none)
    void playOnRate(const Plan& p, bool anticipative, bool on, float* const* out,
                    std::uint32_t offset, std::int64_t pos, std::uint32_t k) SUPPLE_RT;

    std::atomic<bool> on_{false};
    std::atomic<float> gain_{0.5f};

    // The callback's: the click sounding now.
    std::int64_t age_ = -1, length_ = 0;
    double phase_ = 0, step_ = 0;
    float amp_ = 0, env_ = 0, decay_ = 0;
};

}  // namespace supple::engine::detail

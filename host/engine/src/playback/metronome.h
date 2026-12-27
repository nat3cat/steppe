// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The metronome's and the count-in's clicks. The main thread sets them; the
// callback plays them, on both sides of the side output.
#pragma once

#include <atomic>
#include <cstdint>
#include <limits>

#include "playback/loop_fold.h"
#include "playback/side_output.h"
#include "supple/base/rt.h"
#include "supple/engine/transport.h"

namespace supple::engine::detail {
struct Plan;

class Metronome {
  public:
    // Main thread.
    void set(bool on, double gainDb);

    // The callback:
    // The beats heard in `k` frames of `p`, which the transport plays from `pos` on, added to
    // `out`. The song is heard the plan's latency behind the transport, and its beats with it.
    // `wrapped`: the loop in which the transport went back last.
    void play(const Plan& p, const LoopRange& wrapped, bool anticipative, const SideOutput& out,
              std::int64_t pos, std::uint32_t k) SUPPLE_RT;
    // `k` frames of a count from its frame `pos`: a click each `beat` frames, accented each `bar`
    // of them. `late` frames later, as the song that follows it is: play() adds the last ones.
    void count(const SideOutput& out, std::uint32_t k, std::int64_t pos, std::int64_t beat, int bar,
               double rate, std::int64_t late) SUPPLE_RT;
    // The transport starts afresh where it plays next. `cut`: the sounding click ends, too.
    void restart(bool cut) SUPPLE_RT {
        next_ = kNowhere;
        count_ = {};
        if (cut) age_ = -1;
    }

  private:
    static constexpr std::int64_t kNowhere = std::numeric_limits<std::int64_t>::min();
    void start(bool accent, double rate) SUPPLE_RT;
    float sample() SUPPLE_RT;                // the sounding click's next (0 when none)
    void countFrame(double rate) SUPPLE_RT;  // the count goes on by a frame, if it is still heard
    void playPass(const Plan& p, bool on, const SideOutput& out, std::int64_t pos,
                  std::uint32_t k) SUPPLE_RT;
    void playOnRate(const Plan& p, bool anticipative, bool on, const SideOutput& out,
                    std::int64_t pos, std::uint32_t k) SUPPLE_RT;

    std::atomic<bool> on_{false};
    std::atomic<float> gain_{0.5f};

    // The callback's: where the transport goes on, where it started, and its loop's passes since.
    std::int64_t next_ = kNowhere, began_ = 0;
    LoopFold passes_;
    // The count before it, as far as it is heard: its frame, its end, its beat and its bar.
    struct Count {
        std::int64_t at = 0, end = 0, beat = 1;
        int bar = 1;
    } count_;
    // The click sounding now.
    std::int64_t age_ = -1, length_ = 0;
    double phase_ = 0, step_ = 0;
    float amp_ = 0, env_ = 0, decay_ = 0;
};

}  // namespace supple::engine::detail

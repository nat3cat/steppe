// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Plays one audition over the main master's outputs (ADR-0094, realtime.md):
// audio in memory, or a file read from the disk, added after the project's
// output, outside the plan. Renders, recordings and meters never see it.
//
// A file whose audio has not come in time goes silent over 5 ms, holds its place
// and comes back over 5 ms: nothing of it is left out.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>

#include "playback/side_output.h"
#include "supple/base/rt.h"
#include "supple/engine/audition.h"

namespace supple::engine::detail {

class AuditionOutput {
  public:
    // --- Main thread ---
    // Plays `voice` in place of what plays; null, or with nothing to play, stops
    // it. Returns the serial it plays under, 0 for a stop.
    std::uint64_t play(std::shared_ptr<const AuditionVoice> voice);
    // Frees the voices the callback has moved past.
    void reclaim();
    AuditionState state() const;
    // No callback runs any more: what played is dropped.
    void clear();

    // --- The callback ---
    // Adds `frames` to `out` (only moves on when not `audible`).
    // True when the main thread is to be told: the voice reached its end, or audio
    // that could not be read, or reclaim() has something to free.
    bool mix(const SideOutput& out, std::uint32_t frames, double rate, bool audible) SUPPLE_RT;

  private:
    // Published by the main thread, which frees those below the smallest serial
    // the callback still reads (keep_).
    struct Request {
        std::shared_ptr<const AuditionVoice> voice;  // null: a stop
        std::uint64_t serial = 0;
    };
    // The main thread's.
    std::deque<std::unique_ptr<Request>> owned_;
    std::uint64_t serial_ = 0;

    // Between them.
    std::atomic<const Request*> next_{nullptr};
    std::atomic<std::uint64_t> keep_{0}, playing_{0}, taken_{0};
    std::atomic<std::int64_t> position_{0};

    // The callback's.
    struct Voice {
        const AuditionVoice* audio = nullptr;
        std::size_t position = 0;
        std::uint64_t serial = 0;
        std::uint32_t quiet = 0;  // frames of a fade below full level

        // Frames left to play: a loop has no end. (A voice is never empty, so a
        // loop's position is always in it.)
        std::size_t remaining() const SUPPLE_RT;
        // Has the disk threads read what comes next, and says whether the next
        // `frames` are there.
        bool prepare(std::uint32_t frames, double rate) const SUPPLE_RT;
        // Whether some of them never will be: they could not be read.
        bool broken(std::uint32_t frames) const SUPPLE_RT;
        // Plays up to `frames`: `on`, at full level or on the way back to it, else
        // on the way to silence, in `fade` frames, where it stays.
        void play(const SideOutput& out, std::uint32_t frames, bool on, std::uint32_t fade,
                  bool audible) SUPPLE_RT;
        // Adds `n` frames, at most remaining(), with `gain(i)`; a loop may wrap
        // several times.
        template <class Gain>
        void add(const SideOutput& out, std::uint32_t n, Gain gain) SUPPLE_RT;
        void skip(std::uint32_t n) SUPPLE_RT;
    };
    const Request* seen_ = nullptr;
    Voice voice_, fading_;
};

}  // namespace supple::engine::detail

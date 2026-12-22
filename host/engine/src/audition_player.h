// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Plays one file audition over the device's outputs 1/2 (ADR-0094, engine.md
// "File audition"): decoded audio at the device's rate, added after the
// project's output, outside the plan. Renders, recordings and meters never see
// it.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>

#include "supple/base/rt.h"
#include "supple/engine/audition.h"

namespace supple::engine::detail {

class AuditionPlayer {
  public:
    // --- Main thread ---
    // Plays `voice` from its start in place of what plays; null or empty stops
    // it. Returns the serial it plays under, 0 for a stop.
    std::uint64_t play(std::shared_ptr<const AuditionVoice> voice);
    // Frees the voices the callback has moved past.
    void reclaim();
    AuditionState state() const;
    // No callback runs any more: what played is dropped.
    void clear();

    // --- The callback ---
    // Adds `frames` to out[0] and out[1] (only moves on when not `audible`).
    // True when a voice reached its end: the main thread is to be told.
    bool mix(float* const* out, std::uint32_t frames, double rate, bool audible) SUPPLE_RT;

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

        // Frames left to play: a loop has no end. (A voice is never empty, so a
        // loop's position is always in it.)
        std::size_t remaining() const SUPPLE_RT;
        // Adds `n` frames, at most remaining(), with `gain(i)`; a loop may wrap
        // several times.
        template <class Gain>
        void add(float* const* out, std::uint32_t n, Gain gain) SUPPLE_RT;
        void skip(std::uint32_t n) SUPPLE_RT;
    };
    const Request* seen_ = nullptr;
    Voice voice_, fading_;
    std::uint32_t fadeLeft_ = 0, fadeFrames_ = 0;
};

}  // namespace supple::engine::detail

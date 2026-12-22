// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Where a launch switches (ADR-0097, launcher.md): the first quantize
// boundary that every executor playing the track can still reach, on the
// stream of the epoch that runs, or of one a play or a seek is about to begin.
// Main thread.
#pragma once

#include <cstdint>
#include <optional>
#include <span>

#include "launcher/launch_queue.h"
#include "playback/playback_view.h"
#include "supple/base/result.h"
#include "supple/engine/launch.h"
#include "supple/model/objects.h"

namespace supple::engine::detail {

class LaunchPlacer {
  public:
    LaunchPlacer(const PlaybackView& playback, const LaunchQueue& queue)
        : playback_(playback), queue_(queue) {}

    // A stream frame of the epoch and the song position there, from which any
    // later frame's song position follows (without a playrate; the loop folds).
    struct Clock {
        std::uint64_t epoch = 0;
        std::int64_t stream = 0, pos = 0, rendered = 0;
        bool playing = false;
        LoopRange loop;
    };
    // Absent only until it is known where a relocation goes to: a loop change
    // resumes where the callback leaves off. An epoch none of which was heard
    // yet has its first frame.
    std::optional<Clock> clock() const;

    // The main thread is about to begin `epoch` at song sample `pos`, playing
    // on (a seek) or starting to (a play): until end(), launches are placed in
    // it, from its first frame.
    void begin(std::uint64_t epoch, std::int64_t pos, bool playing) {
        beginning_ = Beginning{epoch, pos, playing};
    }
    void end() { beginning_.reset(); }
    bool relocating() const { return beginning_ && beginning_->playing; }
    // The epoch launches are placed in.
    std::uint64_t epoch() const { return beginning_ ? beginning_->epoch : playback_.epoch(); }

    // The requests' common switch. Without a `clock`, from the current one.
    Result<LaunchPlaced> place(std::span<const LaunchRequest> requests,
                               model::LaunchQuantize quantize, const Clock* clock = nullptr) const;
    // Under a playrate, while playing: the first stream frame at or after
    // `floor` whose song position, on a copy of the running rate timeline,
    // reaches the boundary.
    Result<LaunchPlaced> placeOnRate(const Plan& plan, std::uint64_t epoch, std::int64_t floor,
                                     model::LaunchQuantize quantize) const;
    // Under a playrate: the device frame of `epoch`'s stream 0. Absent when the
    // epoch was not heard yet and no seek began it.
    std::optional<std::int64_t> deviceOrigin(std::uint64_t epoch) const;
    // Without a playrate: the song at `stream` of `epoch`, a frame already
    // passed or still ahead. Absent when that epoch's clock is not known.
    std::optional<LaunchPlaced> songAt(std::uint64_t epoch, std::int64_t stream) const;
    // Whether every executor with a target of `r` in `plan` will read a slot
    // published by now before it passes its frame.
    bool reachable(const Plan& plan, const LaunchRequest& r, std::uint64_t epoch,
                   std::int64_t target) const;

  private:
    struct Beginning {
        std::uint64_t epoch = 0;
        std::int64_t pos = 0;
        bool playing = false;
    };
    // The first frame `n`, a target of `r`, can still switch at.
    std::int64_t floorOf(const Plan& plan, const Node& n, const LaunchRequest& r,
                         const Clock& clock) const;
    // The song's running count at stream 0 of `clock`'s epoch, without a
    // playrate (it moves with the stream there).
    std::int64_t songBase(const Clock& clock) const;
    // Where a copy of the running rate timeline starts, and the device frame of
    // stream 0. Absent while a rate change has not reached the executors: the
    // trajectory to the boundary is not known.
    struct RateStart {
        const Plan* running = nullptr;
        PlayrateTimeline::Snapshot seed;
        std::int64_t toDevice = 0;
    };
    std::optional<RateStart> rateStart(const Plan& plan, std::uint64_t epoch) const;
    // The plan a seek prepared to begin `epoch`, `plan` or one it follows.
    const Plan* seekPlan(const Plan& plan, std::uint64_t epoch) const;

    const PlaybackView& playback_;
    const LaunchQueue& queue_;
    std::optional<Beginning> beginning_;
};

}  // namespace supple::engine::detail

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What a new tempo does to the clips that are launched (launcher.md). Both the executors, for
// what they play, and the main thread, for its log, move an anchor by it.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "supple/base/rt.h"
#include "supple/model/ids.h"
#include "supple/time/timeline.h"

namespace supple::engine::detail {

// How far something launched has followed the song.
struct LaunchTempo {
    std::uint64_t epoch = 0;
    std::size_t retimes = 0;  // how many of the LaunchRetimes there are it has moved with
    // How many beats later in the song than its launch had it, since tempos that left the song at
    // its seconds. Whatever is launched meanwhile joins what plays, as far beside the song's bars.
    double shift = 0;
};

// The tempo of `map` came in `epoch`.
struct LaunchRetime {
    std::uint64_t epoch = 0;
    bool begins = true;  // the epoch began with it
    std::shared_ptr<const time::TimeMap> map;
    double rate = 0;
    // The audio clips that were not stretched with it, by id: they play on, as far from the song's
    // position as they were. All others stay on the beat of their anchor.
    std::vector<model::Id> unstretched;
    // With the song on the beat it was on (Engine::loadOnBeats), how many samples its position
    // went. The main thread knows it when it publishes the seek, and no executor reads it before
    // it has seen that.
    std::int64_t moved = 0;
    // The tempo before, where the song was left at its seconds.
    std::shared_ptr<const time::TimeMap> before;
    // Where the song was then: as the main thread expects it, and as the first executor to take
    // the tempo finds it.
    std::int64_t expected = 0;
    static constexpr std::int64_t kNotTaken = INT64_MIN;
    mutable std::atomic<std::int64_t> takenAt{kNotTaken};

    bool taken() const { return takenAt.load(std::memory_order_acquire) != kNotTaken; }
    std::int64_t at() const SUPPLE_RT {
        const std::int64_t taken = takenAt.load(std::memory_order_acquire);
        return taken == kNotTaken ? expected : taken;
    }
    void take(std::int64_t sample) const SUPPLE_RT {
        std::int64_t none = kNotTaken;
        takenAt.compare_exchange_strong(none, sample, std::memory_order_acq_rel);
    }
    std::int64_t sampleOf(double beat) const SUPPLE_RT {
        return time::samplesAt(map->secondsAt(beat), rate);
    }
    double beatOf(std::int64_t sample) const SUPPLE_RT {
        return map->beatAt(static_cast<double>(sample) / rate);
    }
    // How many beats later the song is, where it was left at its seconds.
    double shift() const SUPPLE_RT {
        const std::int64_t sample = at();
        return beatOf(sample) - before->beatAt(static_cast<double>(sample) / rate);
    }
    // Whether `clip` plays on at its own speed.
    bool playsOn(model::Id clip) const SUPPLE_RT {
        return std::binary_search(unstretched.begin(), unstretched.end(), clip);
    }
    void move(model::Id clip, std::int64_t& anchorSample, double& anchorBeat,
              LaunchTempo& in) const SUPPLE_RT {
        if (playsOn(clip)) {
            anchorSample += moved;
            anchorBeat = beatOf(anchorSample);
            return;
        }
        if (before) {
            const double by = shift();
            anchorBeat += by;
            in.shift += by;
        }
        anchorSample = sampleOf(anchorBeat);
    }
};
using LaunchRetimes = std::span<const std::shared_ptr<const LaunchRetime>>;

// Moves the anchor of `clip` with the tempos among `retimes` that came up to `epoch`. Where the
// song itself jumped, to an epoch that no tempo came with, it goes back to the beat of its launch.
void followTempos(LaunchRetimes retimes, std::uint64_t epoch, model::Id clip,
                  std::int64_t& anchorSample, double& anchorBeat, LaunchTempo& in) SUPPLE_RT;
// The same for a launch that is about to switch at its sample, where a tempo that left the song at
// its seconds came after it was placed: it does so all the same.
void placeInTempo(LaunchRetimes retimes, std::int64_t anchorSample, double& anchorBeat,
                  LaunchTempo& in) SUPPLE_RT;

}  // namespace supple::engine::detail

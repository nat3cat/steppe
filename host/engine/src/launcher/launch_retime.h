// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What a new tempo does to the clips that are launched (launcher.md). Both the executors, for
// what they play, and the main thread, for its log, move an anchor by it.
#pragma once

#include <algorithm>
#include <cstdint>
#include <memory>
#include <vector>

#include "supple/base/rt.h"
#include "supple/model/ids.h"
#include "supple/time/timeline.h"

namespace supple::engine::detail {

// The tempo of `map` came in `epoch`, with the song on the beat it was on (Engine::loadOnBeats).
struct LaunchRetime {
    std::uint64_t epoch = 0;
    std::shared_ptr<const time::TimeMap> map;
    double rate = 0;
    // The audio clips that were not stretched with it, by id: they play on, as far from the song's
    // position as they were. All others stay on the beat of their anchor.
    std::vector<model::Id> unstretched;
    // How many samples the song's position went to stay on its beat. The main thread knows it when
    // it publishes the seek, and no executor reads it before it has seen that.
    std::int64_t moved = 0;

    std::int64_t sampleOf(double beat) const SUPPLE_RT {
        return time::samplesAt(map->secondsAt(beat), rate);
    }
    // Whether `clip` plays on at its own speed.
    bool playsOn(model::Id clip) const SUPPLE_RT {
        return std::binary_search(unstretched.begin(), unstretched.end(), clip);
    }
    void move(model::Id clip, std::int64_t& anchorSample, double& anchorBeat) const SUPPLE_RT {
        if (playsOn(clip)) {
            anchorSample += moved;
            anchorBeat = map->beatAt(double(anchorSample) / rate);
        } else {
            anchorSample = sampleOf(anchorBeat);
        }
    }
};

}  // namespace supple::engine::detail

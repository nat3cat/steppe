// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "launcher/launch_retime.h"

namespace supple::engine::detail {

void followTempos(LaunchRetimes retimes, std::uint64_t epoch, model::Id clip,
                  std::int64_t& anchorSample, double& anchorBeat, LaunchTempo& in) SUPPLE_RT {
    // `with`: how many of the epochs from there to `to` came with a tempo.
    const auto goOn = [&](std::uint64_t to, std::uint64_t with) SUPPLE_RT {
        if (to <= in.epoch) return;
        if (in.shift != 0 && to - in.epoch > with) {
            anchorBeat -= in.shift;
            anchorSample = retimes[in.retimes - 1]->sampleOf(anchorBeat);
            in.shift = 0;
        }
        in.epoch = to;
    };
    for (; in.retimes < retimes.size() && retimes[in.retimes]->epoch <= epoch; ++in.retimes) {
        const LaunchRetime& retime = *retimes[in.retimes];
        goOn(retime.epoch, retime.begins ? 1 : 0);
        retime.move(clip, anchorSample, anchorBeat, in);
    }
    goOn(epoch, 0);
}

void placeInTempo(LaunchRetimes retimes, std::int64_t anchorSample, double& anchorBeat,
                  LaunchTempo& in) SUPPLE_RT {
    for (; in.retimes < retimes.size() && retimes[in.retimes]->epoch == in.epoch; ++in.retimes) {
        const LaunchRetime& retime = *retimes[in.retimes];
        if (!retime.before) continue;
        // (Its own beat, where that is still there: a sample's is only near it.)
        double beat = anchorBeat + retime.shift();
        if (retime.sampleOf(beat) != anchorSample) beat = retime.beatOf(anchorSample);
        in.shift += beat - anchorBeat;
        anchorBeat = beat;
    }
}

}  // namespace supple::engine::detail

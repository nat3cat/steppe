// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The controllers a committed performance needs beside those its items play (launcher.md,
// "Committing it"). An item brings what its own take set before it and lets go of what its take
// would have (midi/item_controls.h). What other clips, stops and wraps left is not in its take, and
// is written there as events.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "launcher/performance_layout.h"
#include "midi/item_controls.h"
#include "playback/plan_notes.h"
#include "supple/engine/app.h"

namespace supple::engine {

// Puts what is away from rest there, as a loop's wrap, a stop and a return to the arrangement do.
void rest(detail::HeardControls& held);

// A track's controllers along its performance: what its instrument held as it was played, and what
// it holds on the timeline by what is laid there.
class ControlTrail {
  public:
    // Both, at one place of it.
    struct Place {
        detail::HeardControls played, laid;
        std::size_t left = 0;  // how much of what is left of the arrangement `laid` has heard
    };

    // Before anything is laid on the track or taken off it.
    ControlTrail(EngineApp& app, const PerformanceTrack& in);
    // The arrangement was cleared where the launcher played.
    void cleared();

    Place now;
    // The arrangement is played over running frames [from, to).
    void arrangement(std::int64_t from, std::int64_t to);
    // On the timeline, what is left of the arrangement has played up to running frame `f`, there
    // as well.
    void reach(Place& place, std::int64_t f) const;
    // What the timeline lacks to hold what was played.
    static std::vector<midi::Control> lacking(Place& place) {
        return detail::changed(place.laid.held(), place.played.held());
    }
    // As lacking(), where the track goes back to its arrangement at running frame `f`: that goes on
    // from its own controllers there, on the timeline as while playing.
    std::vector<midi::Control> returning(Place& place, std::int64_t f) const;

  private:
    std::vector<detail::TimedEvent> events() const;
    // The whole arrangement's over song samples [from, to).
    void play(detail::HeardControls& held, std::int64_t from, std::int64_t to) const;

    EngineApp& app_;
    const PerformanceTrack& in_;
    std::vector<detail::TimedEvent> whole_, left_;  // the arrangement's, and of what is left of it
};

// Whether a take's own plug-ins hold an instrument, which plays its notes instead of the track's.
bool hasInstrument(EngineApp& app, const model::Session& s, const model::Take& take);

}  // namespace supple::engine

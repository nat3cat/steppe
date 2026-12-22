// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Scenes laid on the timeline (docs/specs/gui-arrange.md#clip-launcher): how, where and for how
// long.
#pragma once

#include <cstdint>

#include "supple/model/session.h"
#include "supple/time/timeline.h"

namespace supple::views {

// How a scene is laid on the timeline: the scene menu's two
// checks, which a scene dropped on the lanes and Lay out scenes… use too.
// One state per project view, saved in the UI sidecar.
struct SceneLaying {
    // follow: chords, the song's key and chords under each item; unset, the
    // command is not told, so each clip keeps its own Follow.
    bool followSong = false;
    // write_context: the clips' own key and chords onto the context track
    // under each section that has none.
    bool writeContext = false;
    bool operator==(const SceneLaying&) const = default;
};

// The beat a clip laid from beat `start` ends at: a MIDI clip's length is in
// beats, an audio clip's in seconds.
double laidEnd(const model::Session& session, const model::Clip& clip, double start);
// The whole bars a scene laid on the timeline from `bar` (1-based) lasts:
// its longest clip's length rounded up to whole bars there, at least one
// (scene.insert's bars).
std::int64_t sceneBars(const model::Session& session, model::Id scene, int bar);
// The first bar line at or after a beat, as a 1-based bar.
int barAtOrAfter(const time::TimeMap& map, double beat);
// The bar after the arrangement: the first bar line at or after the end of
// its last item or section (bar 1 when it is empty).
int barAfterArrangement(const model::Session& session);

}  // namespace supple::views

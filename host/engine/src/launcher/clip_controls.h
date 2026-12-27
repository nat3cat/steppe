// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The controllers of a MIDI clip (docs/specs/midi.md, "The edges of an item").
#pragma once

#include <vector>

#include "midi/item_controls.h"
#include "supple/model/session.h"

namespace supple::engine::detail {

// One of a period's, at a beat of it.
struct ClipControl {
    double beat = 0;
    midi::Control control;
    Moves moves = Moves::Own;
    // Only the clip's first period plays it: a later one finds it set by the one before.
    bool firstPeriod = false;
    // Of a clip that repeats a part of its content, the pass it comes in (model::ClipWindow).
    int pass = 0;
};

// What `take`, whose notes are `seq`, moves in a period of `clip`, in playing order: as the items
// have it that the clip is laid as, one for each period or for each pass of a part it repeats.
std::vector<ClipControl> clipControls(const model::Session& s, const model::Clip& clip,
                                      const model::Take& take, const midi::Sequence& seq);

}  // namespace supple::engine::detail

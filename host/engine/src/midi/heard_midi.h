// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <optional>
#include <vector>

#include "midi/item_controls.h"
#include "supple/model/session.h"

namespace supple::engine::detail {
// When notes come from soundingNoteList, collect just the placed controllers.
// A limit of N stops before allocating N+1. Count excluded system-exclusive
// messages without copying their payloads.
struct HeardControlsOnly {
    std::size_t limit;
    int ignoredSysex = 0;
};

// What `take` plays in `it` (as the engine schedules it: the source window,
// looped passes, notes and controllers held into the item's start), every note
// ending by the item's end, written into `out` (at out.ppq) `shift` beats
// later. Item beats: a take's playrate is applied. mergeMidi and item.export
// use it. `played`: gets the controllers in place of `out`, for a caller that
// joins several items' (joinEdges).
void heardMidi(const model::Session& s, const model::Item& it, const model::Take& take,
               const midi::Sequence& seq, double shift, midi::Sequence& out,
               HeardControlsOnly* controlsOnly = nullptr,
               std::vector<PlayedControl>* played = nullptr);
// Joins the controllers of several items (heardMidi's `played`) and adds them to `out`.
void writeControls(std::vector<PlayedControl> played, midi::Sequence& out);

// item.consolidate's MIDI step, in `txn`: several MIDI items on one track
// become one item from the first start to the last end, with what each item's
// heard take plays (gaps empty, overlaps layered); one item's MIDI takes layer
// into one take. The earliest item keeps its id, settings, take name and take
// FX; the others are removed. Gains that differ are written into the velocities.
// `from`: the beat the result starts at when that is before the first item's; then
// one item with one take will do, and its notes are written out from there.
Status mergeMidi(const model::Session& s, model::EditTxn& txn, const std::vector<model::Id>& ids,
                 std::optional<double> from = {});
}  // namespace supple::engine::detail

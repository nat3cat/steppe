// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The crossfades that a gesture makes where audio items come to overlap, and takes back where they
// part again. Nothing in the project marks one: it is a fade that is exactly as long as the overlap
// it lies in. Any other was set by hand and stays.
#pragma once

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "item_gestures_internal.h"

namespace supple::views {

// A finished score has its own attack and release, and needs no fade there.
struct ScoreEdges {
    bool attack = false, release = false;
};
// Those of what `item` plays between two times of it, in its take's clock before the gesture.
ScoreEdges scoreEdges(const model::Session& s, const model::Item& item, double from, double to);

// An item overlaps `other` for `seconds`: its end does, or else its start. Whose fade there is
// that long.
struct Crossfade {
    model::Id other;
    bool out = false;
    double seconds = 0;
    bool own = false, others = false;
};

struct Fades {
    std::optional<double> in, out;
};

// Where a gesture puts an item, or a copy of one.
struct Placed {
    std::string ref;   // the item in the gesture's steps
    model::Id source;  // the item it was, or was copied from
    bool copy = false;
    model::Id track;
    double start = 0, end = 0;  // beats
    ScoreEdges edges;
    bool fades = true;              // MIDI has none
    std::vector<Crossfade> before;  // of `source`
    Fades own;                      // those of its fades that are no crossfade's
};
// `item` of `from`, moved to a beat of `to`: the same project, or what it became since the copy.
Placed placedAt(const model::Session& from, const model::Session& to, model::Id item,
                std::string ref, bool copy, model::Id track, double beat);
// `item` with its edges moved, which plays `first` to `last` of what it did, in seconds.
Placed trimmed(const model::Session& s, model::Id item, double start, double end, double first,
               double last);

// The fades that a gesture sets, by `ref`, or by id for items that stay. Over each overlap that a
// placed item now has with one that stays, both fade, except for what was set by hand: a fade in an
// overlap that was there before keeps its length, or as much of it as the overlap still has room
// for, and one that is longer than the overlap stays whole. Where the items of a crossfade no
// longer overlap, an edge fades as long as another crossfade it still has there, or not at all. An
// item inside another is left alone, and so is one that is locked.
std::map<std::string, Fades> crossfades(const model::Session& s, const std::vector<Placed>& placed);
// Those of the items beside `removed`, which lose the crossfade with it.
std::map<std::string, Fades> takenBack(const model::Session& s, const std::set<model::Id>& removed);
void setFades(const std::map<std::string, Fades>& fades, std::vector<EditStep>& steps);

}  // namespace supple::views

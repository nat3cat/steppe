// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The fades of an item of a committed performance. An item has one at its start and one at its end,
// and what was heard may have more: its own and a switch's, or one that began before the item does.
#pragma once

#include <vector>

#include "supple/model/session.h"

namespace supple::engine {

// From silence at `from` to all of it at `to`, or back (`out`), in samples of the timeline.
// Beyond them it is what it was there.
struct LaidFade {
    double from = 0, to = 0;
    model::Fade shape;  // (its length is that of the two)
    bool out = false;
    double at(double sample) const;
};

// The fades `item` has, `rate` samples a second.
std::vector<LaidFade> fadesOf(const model::Session& s, const model::Item& item, double rate);

// Gives an audio item `fades`, all of them multiplied, in place of its own: at its start and its
// end as those of the item, and else in the volume envelope of the take it plays. False where that
// envelope can't take them, because it holds automation items or is turned off: the item then has
// only the ones at its edges, the last of `fades` before others.
bool layFades(model::EditTxn& t, model::Id item, const std::vector<LaidFade>& fades, double rate);

}  // namespace supple::engine

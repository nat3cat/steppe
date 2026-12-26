// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Which takes go through one stretcher, so that their files keep the phase they were
// recorded in (docs/specs/playrate.md#stretched-together).
#pragma once

#include <map>
#include <optional>
#include <set>
#include <string_view>
#include <vector>

#include "supple/model/session.h"
#include "supple/model/take_owner.h"

namespace supple::model {

// Borrows a session. Its items may be fewer than it has takes for, but those of every
// take that is asked about, and of every take they are stretched with, must be there.
class StretchedTogether {
  public:
    explicit StretchedTogether(const Session& session);
    // The takes that `take` may be stretched with, itself among them, in id order: its
    // warp peers, or else those that play files of its recording in the same way, at
    // one speed and pitch and, if they are warped, through a map of the same shape.
    // Where the items are doesn't matter. Only itself if it isn't stretched.
    std::vector<Id> with(Id take) const;
    // Every take that has a say in how `takes` sound, they included.
    std::set<Id> with(const std::set<Id>& takes) const;

  private:
    bool alike(Id a, Id b) const;

    const Session& session_;
    std::map<std::string_view, std::vector<Id>> recordings_;  // the takes of files with company
    std::optional<TakeOwners> owners_;                        // if there are any
};

}  // namespace supple::model

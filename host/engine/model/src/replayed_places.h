// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The steps of a branch that an older build made, run again by this one: before 2.30 `modulate`
// made racks that were not aligned, and a plug-in that moved to another track kept its pins. And
// commands that find a module's place put it elsewhere whenever modules have other sizes.
#pragma once

#include "replayed_warps.h"

namespace supple::model {

// Gives what the step made or moved the alignment, the pins and the place it has on the branch. A
// place counts only while the rack is here as it was there: else the module could cover another.
Status keepPlaces(const ReplayedStep& at, Replayed& step);

}  // namespace supple::model

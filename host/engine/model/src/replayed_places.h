// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The steps of a branch that an older build made, run again by this one: before 2.30 `modulate`
// made racks that were not aligned, and a plug-in that moved to another track kept its pins. And
// what a command finds for itself is another when the module types are: a module's place, by their
// sizes, and a cable's amount, by the range of its knob.
#pragma once

#include "replayed_warps.h"

namespace supple::model {

// Gives what the step made or moved the alignment, the amount, the pins and the place it has on the
// branch. A place counts only while the rack is here as it was there: else the module could cover
// another.
Status keepPlaces(const ReplayedStep& at, Replayed& step);

}  // namespace supple::model

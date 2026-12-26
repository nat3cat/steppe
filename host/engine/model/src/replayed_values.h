// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The steps of a branch that a build before 2.33 made, run again by this one: that build did not
// play the gain of MIDI on the track's instrument, and did not say which of a plug-in's values
// its state has as an envelope moved them (valuesAsNow).
#pragma once

#include "replayed_warps.h"

namespace supple::model {

// Gives MIDI, and what holds it, the gains it has on the branch, whose states are read as an older
// file's (migration.cpp), and a plug-in that took the branch's state the values that count there.
Status keepValues(const ReplayedStep& at, Replayed& step);

}  // namespace supple::model

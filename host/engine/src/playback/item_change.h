// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A new plan in which the audio at the playhead is another one.
#pragma once

#include <cstdint>

#include "playback/executors.h"
#include "playback/plan.h"
#include "supple/base/rt.h"

namespace supple::engine::detail {

// Where the song plays on through `pos` from one plan to the next and an item, a take or a launched
// clip that sounds there is gone, new or another, the step in what the items add to their track is
// taken off over a few ms (Node::itemSteps). One that plays the same goes on untouched, whatever
// it is called now: split, comped, or added again. After carryMix, for the same nodes.
void smoothItemChanges(Plan& from, Plan& to, NodeClass toClass, NodeClass fromClass,
                       std::int64_t pos) SUPPLE_RT;

}  // namespace supple::engine::detail

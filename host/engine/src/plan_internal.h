// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the plan's sources (plan*.cpp) share.
#pragma once

#include <cstdint>
#include <functional>
#include <vector>

#include "plan.h"
#include "supple/base/rt.h"

namespace supple::engine::detail {

// Note and control events of the MIDI items on `track`, in samples from the
// render start (before PDC shifting).
// `include`: which of the track's items to take (empty: all).
std::vector<TimedEvent> trackEvents(const Session& s, Id track, double startSeconds, double rate,
                                    const std::function<bool(Id item)>& include = {});

// Assign fresh ids, pair note-offs and deliver per-note changes to the
// assigned voices. The source ids stay parallel to the expanded block.
void prepareNoteIds(Stage& st) SUPPLE_RT;

// Clears what a stage carries from block to block outside its plug-in.
void clearStageDelays(Stage& st) SUPPLE_RT;

// Take chains (gap log #22) after a seek (`wrap` false: fresh at the next
// entry) or a loop wrap (held notes end; delay lines and tails kept; a chain
// running ahead ended them at its own, earlier wrap: unityTakeEvents).
void locateTake(Node& n, TakeChain& tc, std::int64_t pos, bool wrap, bool keepPlaying) SUPPLE_RT;

}  // namespace supple::engine::detail

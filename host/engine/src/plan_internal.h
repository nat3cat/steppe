// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the plan's sources (plan*.cpp) share.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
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

// Binds each modulation route to its target's CLAP parameter on its stage's
// instance, to the envelope lane that plays it or to a mixer target
// (ADR-0096); one that has none is inert, with a plan warning
// (modulation.target). `schemas`: the semantic schemas already asked for.
void bindModulation(Plan& p, std::map<host::Instance*, json::Value>& schemas);

// Clears what a stage carries from block to block outside its plug-in.
void clearStageDelays(Stage& st) SUPPLE_RT;

// Take chains after a seek (`wrap` false: fresh at the next entry) or a loop
// wrap (held notes end; delay lines and tails kept; a chain running ahead
// ended them at its own, earlier wrap: unityTakeEvents).
void locateTake(Node& n, TakeChain& tc, std::int64_t pos, bool wrap, bool keepPlaying) SUPPLE_RT;

}  // namespace supple::engine::detail

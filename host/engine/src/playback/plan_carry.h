// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What an executor carries from the plan it leaves into the one it adopts.
#pragma once

#include <cstdint>

#include "playback/executors.h"
#include "playback/plan.h"

namespace supple::engine::detail {

// Rebind a held strike across an edit. The sources in each group share
// a written address, including their key before harmony was applied.
const NoteSource* rebindStrike(const Stage& old, const Stage& next, std::int32_t id) SUPPLE_RT;

// An executor that leaves `from` takes `to` over: what its nodes of `fromClass` have come to goes
// on in those of `to` in `toClass` that are the same (matchPlans), with the audio that reads on
// (decideReads), and what changes on the way there is smoothed. The renderer carries what it ran
// into the live region too, where the callback can go on with it (Handover). `pos`: where the song
// plays on from one plan to the other; INT64_MIN: it stands. `loop`: the one that the executor
// applies to its timeline from its first window, or null when it cannot say (carryRateSources).
void carryPlan(Plan& from, Plan& to, NodeClass toClass, NodeClass fromClass,
               std::int64_t pos = INT64_MIN, const LoopRange* loop = nullptr) SUPPLE_RT;
// The compile indexes a plan last, on the main thread (Plan::nodeIndex and what follows it):
// matchPlans and findNode read it.
void indexForCarry(Plan& p);

}  // namespace supple::engine::detail

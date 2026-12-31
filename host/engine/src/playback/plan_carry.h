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

// What `from`'s nodes of `fromClass`, which the executor ran, have come to goes on in those nodes
// of `to` in `toClass` that are the same (matchPlans), and what changes on the way there is
// smoothed. The renderer carries what it ran into the live region too, where the callback can go on
// with it (Handover).
void carryMix(Plan& from, Plan& to, NodeClass toClass, NodeClass fromClass) SUPPLE_RT;
void carryMix(Plan& from, Plan& to, NodeClass cls) SUPPLE_RT;
// After it, with `from` left at frame `device`: what the streams of notes and controllers that play
// on have told those that hear them, who hear then what an edit has changed of it
// (StreamPast::mend).
void carryPast(Plan& from, Plan& to, NodeClass toClass, std::int64_t device) SUPPLE_RT;
// The compile indexes a plan last, on the main thread (Plan::nodeIndex and
// edgesBySource): matchPlans and findNode read it.
void indexForCarry(Plan& p);

}  // namespace supple::engine::detail

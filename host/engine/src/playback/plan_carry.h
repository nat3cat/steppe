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

// A plan swap (engine.md): the
// Console state, fader ramps, stage wet levels and matching dry/channel
// delay histories carry into the new
// one's matching nodes (by track) and stages (by instance), so a changed
// value ramps from where the old plan left it. `cls` as for passOn.
void carryMix(Plan& from, Plan& to, NodeClass cls) SUPPLE_RT;
// The same from `from`'s nodes of `fromClass` into `to`'s of `toClass`: the
// renderer hands a node moving into the live region over with its state
// (toClass Live, fromClass Rendered), where the callback continues it.
void carryMix(Plan& from, Plan& to, NodeClass toClass, NodeClass fromClass) SUPPLE_RT;
// After it, with `from` left at frame `device`: what the streams of notes and controllers that play
// on have told those that hear them, who hear then what an edit has changed of it
// (StreamPast::mend).
void carryPast(Plan& from, Plan& to, NodeClass toClass, std::int64_t device) SUPPLE_RT;
// The compile indexes a plan last, on the main thread (Plan::nodeIndex and
// edgesBySource): matchPlans and findNode read it.
void indexForCarry(Plan& p);

}  // namespace supple::engine::detail

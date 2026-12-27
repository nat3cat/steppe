// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What an executor carries from the plan it leaves into the one it adopts.
#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>

#include "playback/executors.h"
#include "playback/plan.h"

namespace supple::engine::detail {

// Rebind a held strike across an edit. The sources in each group share
// a written address, including their key before harmony was applied.
const NoteSource* rebindStrike(const Stage& old, const Stage& next, std::int32_t id) SUPPLE_RT;

// A plan swap (ADR-0068): device notes still sounding on a track carry over
// to the new plan's node, which releases them, and only them, if it no longer
// hears the same MIDI input (so monitoring off never leaves a note hanging,
// and timeline notes play on). `liveOnly`: only into live nodes (the
// anticipative callback). A node leaving the live region belongs to the
// renderer, and its instance was reset on the way out; one entering it
// arrives with the renderer's state instead (the renderer's adoptSwap), which
// holds no device notes.
void carryLiveNotes(Plan& from, Plan& to, bool liveOnly) SUPPLE_RT;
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
void carryPast(Plan& from, Plan& to, NodeClass toClass, NodeClass fromClass,
               std::int64_t device) SUPPLE_RT;
// The carries' lookups. The compile indexes a plan last
// (indexForCarry, main thread); on the audio thread the lookups only read
// it: binary searches, no allocation, whichever earlier plan is `from`.
void indexForCarry(Plan& p);
// `node`'s counterpart in `from` that carries into it: the same id, of
// `fromClass` (All: either).
Node* carriedNode(Plan& from, const Node& node, NodeClass fromClass) SUPPLE_RT;
// `old`'s in-edges from the node with id `source`, in `old.in` order.
std::span<const std::uint32_t> inEdgesFrom(const Plan& from, const Node& old, Id source) SUPPLE_RT;
inline constexpr std::size_t kNoEdge = std::numeric_limits<std::size_t>::max();
// The in-edge of `old` (in `from`) that `edge`, an in-edge of `n`, continues:
// the first in `old.in` order with the same source, route, tap and kind, a
// key route into the same FX, a send to a rack into the same In (carryMix).
// kNoEdge: none.
std::size_t matchInEdge(const Edge& edge, const Node& n, const Plan& from,
                        const Node& old) SUPPLE_RT;

}  // namespace supple::engine::detail

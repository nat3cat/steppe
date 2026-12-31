// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A new plan in which a sound takes another way: tracks, sends, keys, effects and masters that come
// and go. What the executor last played along the old way is known, and the step from it to the new
// one is taken off over a few ms where the ways part (FadingStep, RestartTail). An edit that leaves
// a signal as it was leaves it alone, to the bit. All of it belongs to carryMix, except for what is
// decided before (enterTakeChain).
#pragma once

#include "playback/executors.h"
#include "playback/plan.h"
#include "supple/base/rt.h"

namespace supple::engine::detail {

// The edges into `n`, a node of `to`: what waits in their delays, and their steps.
void carryInEdges(Plan& to, Node& n, Plan& from, NodeClass toClass, NodeClass fromClass) SUPPLE_RT;
// What each Out of a rack plays, by what plays into it now and before.
void carryRackOuts(Plan& to, Node& n, const Plan& from) SUPPLE_RT;
// What `edge` brings has been playing, and is heard at its end for the first time. `takes`: in an
// adoption, what was on its way from there to somewhere else is on its way here now (matchPlans),
// and carryInEdges has not taken it along, since another executor ran the node.
void beginEdge(Plan& to, Edge& edge, bool takes) SUPPLE_RT;
// What `edge` brings begins afresh at its source. `playsOn`: the song goes on there, and what is on
// its way arrives before; otherwise that is gone. `fades`: what it brought last does, for which no
// cut has seen to it.
void breakEdge(Plan& p, Edge& edge, bool playsOn, bool fades) SUPPLE_RT;
// Each place in a node's chain and its input chain, by what plays into it now and before.
void carryChainSteps(Plan& to, Node& n, const Plan& from) SUPPLE_RT;
// Decides for each plug-in of a take that plays on whether it goes on where it was, and how it
// comes to what it hears in `tc` (Stage::enters, Stage::lacks). It goes on wherever that is right,
// whatever becomes of the others: a frame heard twice is heard in its tail. It has to go back where
// one behind it needs what it has played already, and keeps its state then. `moved`: the item plays
// something else there. It belongs to decideReads, and goes by how far they have come in the old
// plan.
void enterTakeChain(TakeChain& tc, bool moved) SUPPLE_RT;
// The steps that this leaves on the way through it.
void carryTakeChain(TakeChain& tc, double rate) SUPPLE_RT;
// The masters at the device's channels, for the executor that writes them.
void carryOutputs(Plan& to, const Plan& from, NodeClass toClass, NodeClass fromClass) SUPPLE_RT;

}  // namespace supple::engine::detail

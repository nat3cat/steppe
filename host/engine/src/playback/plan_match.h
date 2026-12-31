// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What of a plan is what of the one before it. An executor that takes a plan over finds it once,
// before it carries anything, and every step reads it from the part itself: Node::was, Edge::was,
// Stage::was, TakeChain::was, ModEdge::was and Node::MixMod::was. They point into the plan that the
// executor leaves, so they mean something during the adoption alone, and only below a node that has
// one.
#pragma once

#include "playback/executors.h"
#include "playback/plan.h"
#include "supple/base/rt.h"

namespace supple::engine::detail {

// Matches the nodes of `to` in `toClass`, which the executor runs from now on, with those of `from`
// in `fromClass`, which it has run. It walks both plans' sorted indices side by side
// (indexForCarry), so its time grows with their nodes, takes, plug-ins, routes and modulations and
// not with the product of any. Only a strip's own few are looked for one by one: a plug-in in its
// chain, a modulated level among the strip's, and a pair of channels among those of its send. It
// allocates nothing. What it reads of every node, edge and stage stands together at the head of
// each, since most of its time goes into fetching them. (A plan that the callback skipped on the
// way there needs no word: what it takes next is the plan of the jump that made it skip, and
// nothing of the renderer's is offered with that one.)
void matchPlans(Plan& from, Plan& to, NodeClass toClass, NodeClass fromClass) SUPPLE_RT;

// Whether a stage's plug-in goes on and is heard as before: on the same channels, and as late.
bool heardAlike(const Stage& st) SUPPLE_RT;

}  // namespace supple::engine::detail

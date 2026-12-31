// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Whether what a node reads goes on where another plan takes over: an item, one with a chain of its
// own, a launched clip, a print, and the converter behind each of them (ADR-0164). It is decided
// here, once for each adoption and before anything is carried, into Node::reads. Whoever carries
// something reads it there and looks no further.
#pragma once

#include <cstdint>

#include "playback/executors.h"
#include "playback/plan.h"
#include "supple/base/rt.h"

namespace supple::engine::detail {

// For the nodes of `toClass` in `to`, from those of `fromClass` in `from`. `pos`: where the song
// plays on from one plan to the other; INT64_MIN: it stands.
void decideReads(Plan& from, Plan& to, NodeClass toClass, NodeClass fromClass,
                 std::int64_t pos) SUPPLE_RT;

// After carryMix: the steps that were decided are taken off over a few ms (Node::itemSteps,
// Node::printSteps).
void smoothItemChanges(Plan& to, NodeClass cls) SUPPLE_RT;

}  // namespace supple::engine::detail

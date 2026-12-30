// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A plan's audio items and take chains in one block (plan_takes.cpp).
#pragma once

#include <cstdint>

#include "playback/executors.h"
#include "playback/plan.h"
#include "supple/base/rt.h"

namespace supple::engine::detail {

// The level of `take` in an item or clip of `gainDb` with those fades.
ItemLevel levelOf(double gainDb, const model::Take& take, const model::Fade& fadeIn,
                  const model::Fade& fadeOut, double rate);

// Added into `into`: the pair at the take's level, any channels past it as they are in the file.
void playClip(Plan& p, Clip& c, const ChainAudio& into, std::int64_t pos, std::uint32_t n,
              std::int64_t shift, bool live) SUPPLE_RT;
// Of the block [pos, pos + n), the frames before one where an item's take chain is left that is
// entered again within the block, as at the end of a loop's pass: a block ends there, so that the
// chain begins afresh (processTake) whatever the block's size.
std::uint32_t untilLeft(const Plan& p, const Node& node, std::int64_t pos,
                        std::uint32_t n) SUPPLE_RT;
// Which chains of `cls` that begin amid their item, or that a new plan has moved, catch up in the
// callback's block at `pos` (Stage::lacks), as `left` more frames allow: first those that would be
// silent longest, in the plan's order where as long. The others go without (TakeChain::refused).
void shareCatchUp(Plan& p, NodeClass cls, std::int64_t pos, std::int64_t& left) SUPPLE_RT;
bool processTake(Plan& p, Node& node, TakeChain& tc, std::int64_t pos, std::uint32_t n,
                 const host::Transport& transport, const void* self) SUPPLE_RT;

}  // namespace supple::engine::detail

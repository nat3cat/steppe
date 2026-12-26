// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A plan's audio items and take chains in one block (plan_takes.cpp).
#pragma once

#include <cstdint>
#include <limits>

#include "playback/plan.h"
#include "supple/base/rt.h"

namespace supple::engine::detail {

// The level of `take` in an item or clip of `gainDb` with those fades.
ItemLevel levelOf(double gainDb, const model::Take& take, const model::Fade& fadeIn,
                  const model::Fade& fadeOut, double rate);

// Added into `into`: the pair at the take's level, any channels past it as they are in the file.
void playClip(Plan& p, Clip& c, const ChainAudio& into, std::int64_t pos, std::uint32_t n,
              std::int64_t shift, bool live,
              std::int64_t wrapAt = std::numeric_limits<std::int64_t>::max(),
              std::int64_t wrapBy = 0) SUPPLE_RT;
bool processTake(Plan& p, Node& node, TakeChain& tc, std::int64_t pos, std::uint32_t n,
                 const host::Transport& transport, const void* self,
                 const LoopRange* loop) SUPPLE_RT;

}  // namespace supple::engine::detail

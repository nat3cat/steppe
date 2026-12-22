// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A plan's audio items and take chains in one block (plan_takes.cpp).
#pragma once

#include <cstdint>
#include <limits>

#include "plan.h"
#include "supple/base/rt.h"

namespace supple::engine::detail {

void playClip(Plan& p, Clip& c, Stereo& into, std::int64_t pos, std::uint32_t n, std::int64_t shift,
              bool live, std::int64_t wrapAt = std::numeric_limits<std::int64_t>::max(),
              std::int64_t wrapBy = 0) SUPPLE_RT;
bool processTake(Plan& p, Node& node, TakeChain& tc, std::int64_t pos, std::uint32_t n,
                 const host::Transport& transport, const void* self,
                 const LoopRange* loop) SUPPLE_RT;

}  // namespace supple::engine::detail

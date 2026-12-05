// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the real-time engine's sources (realtime*.cpp) share.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "meters.h"
#include "plan.h"
#include "supple/base/rt.h"

namespace supple::engine {

// Metering (P5.3c): the executor pushes what it just measured. `renderer`
// selects the ring — the renderer thread's or the audio callback's — and this
// is called from the executor thread only, never from a worker task.
void pushMeters(MeterBank& bank, const detail::Plan& plan, const std::vector<std::size_t>& nodes,
                std::uint64_t epoch, std::int64_t stream, std::uint32_t frames,
                bool renderer) SUPPLE_RT;

}  // namespace supple::engine

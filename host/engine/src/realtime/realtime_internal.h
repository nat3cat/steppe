// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the real-time engine's sources (realtime*.cpp) share.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "playback/meters.h"
#include "playback/plan.h"
#include "supple/base/rt.h"

namespace supple::engine {

// Metering: the executor pushes what it just measured. `renderer`
// selects the ring — the renderer thread's or the audio callback's — and this
// is called from the executor thread only, never from a worker task.
void pushMeters(MeterBank& bank, const detail::Plan& plan, const std::vector<std::size_t>& nodes,
                std::uint64_t epoch, std::int64_t stream, std::uint32_t frames,
                bool renderer) SUPPLE_RT;

namespace detail {
// Tests: sees each plan load() compiled before the engine takes it, with the
// means to compile the session again, and may refuse it. Null in the product.
using Recompile = std::function<Result<std::unique_ptr<Plan>>()>;
extern Status (*planCheckForTests)(std::unique_ptr<Plan>& plan, const Recompile& compile,
                                   const InstancePool& pool);
}  // namespace detail

}  // namespace supple::engine

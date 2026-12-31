// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the executors do between two blocks of a plan, for tests that run plans themselves.
#pragma once

#include "playback/continuity.h"
#include "playback/plan_carry.h"
#include "playback/reads_on.h"

namespace supple::engine::detail {

// The song goes on from `pos`, as an offline render begins there. (The plug-ins are not reset.)
inline void seekPlan(Plan& p, std::int64_t pos, NodeClass cls = NodeClass::All) {
    cross(p, cls, {.kind = Boundary::Kind::Cut}, pos, nullptr);
}

// `next` takes over from `old`, which played up to `pos`.
inline void swapPlan(Plan& old, Plan& next, std::int64_t pos, NodeClass cls = NodeClass::All) {
    decideReads(old, next, cls, cls, pos);
    carryMix(old, next, cls);
    cross(next, cls, {.kind = Boundary::Kind::Plan}, pos, &old);
}

}  // namespace supple::engine::detail

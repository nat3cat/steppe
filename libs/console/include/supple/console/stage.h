// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
//
// What every console stage takes, whichever curve it has (console9.h,
// everyconsole.h): how it scales around the curve, and its dither streams.
#pragma once
#include <cstdint>
#include "supple/base/rt.h"

namespace supple::console {
// Native is Airwindows' own scaling, for the reference null tests. Unity is
// the host's: every encode and every decode has a small-signal slope of exactly
// one, so any encode -> decode pair, matched or not, is level-matched (ADR-0019).
enum class Staging : uint8_t { Native, Unity };

struct Seeds {
    uint32_t left = 16386, right = 16387;
    bool operator==(const Seeds&) const = default;
};
// Caller supplies a stable salt identifying strip/stage/send, independent of scheduling.
Seeds seedsFor(uint64_t projectSeed, uint64_t salt) SUPPLE_RT;
}  // namespace supple::console

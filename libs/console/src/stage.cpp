// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/console/stage.h"
#include "dither.h"
#include "supple/base/rng.h"

namespace supple::console {
Seeds seedsFor(uint64_t projectSeed, uint64_t salt) SUPPLE_RT {
    uint64_t state = projectSeed ^ splitmix64(salt);
    return clamped({uint32_t(splitmix64(state)), uint32_t(splitmix64(state))});
}
}  // namespace supple::console

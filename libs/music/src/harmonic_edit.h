// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <supple/lua/source.h>
#include <supple/music/trace.h>
#include "plan.h"

namespace supple::music::detail {

struct StageToken {
    lua::source::Token at;
    std::string after;
};

// Resolving the requested sound and locating its spelling are separate.
// A valid sound still has to pass the comparison against the recompiled score.
Result<Harmonics> changeLevels(const Harmonics&, std::span<const HarmonicLevel>);
// An empty vector means a well-formed list with no changes. No value means no list.
std::optional<std::vector<StageToken>> harmonicTokens(std::string_view source,
                                                      const lua::source::Token& call,
                                                      const Harmonics& original,
                                                      const Harmonics& changed);
}  // namespace supple::music::detail

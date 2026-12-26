// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The grid the quantize operations take.
#pragma once

#include <optional>

#include "commands/command_helpers.h"
#include "supple/schema/schema.h"
#include "supple/time/bar_grid.h"

namespace supple::engine {

// Where the lines of a grid are counted from: each bar's start, or beat 0 of the song alone.
enum class GridFrom { Bar, Song };

inline auto gridFromArg() {
    return schema::enumeration<GridFrom>({{GridFrom::Bar, "bar"}, {GridFrom::Song, "song"}});
}

// A call that doesn't say counts from the bars. A recorded step that doesn't say was made
// by a build that counted from the song's start, and has to make the same edit again.
inline void resolveGridFrom(std::optional<GridFrom>& from, cmd::Context& ctx) {
    if (!from) from = app(ctx).history().replaying() ? GridFrom::Song : GridFrom::Bar;
}

}  // namespace supple::engine

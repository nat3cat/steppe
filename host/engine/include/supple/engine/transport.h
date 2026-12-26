// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The transport as the engine reports it.
#pragma once

#include <cstdint>

namespace supple::engine {

// The transport's loop (ADR-0014), in plan samples.
struct LoopRange {
    std::int64_t start = 0, end = 0;
    bool on = false;
    bool active() const { return on && end > start; }
    bool operator==(const LoopRange&) const = default;
    // Frames of [pos, pos + n) before the loop end (n when it is not crossed;
    // a block starting at or past the end never wraps).
    std::uint32_t until(std::int64_t pos, std::uint32_t n) const {
        return active() && pos < end && pos + n > end ? static_cast<std::uint32_t>(end - pos) : n;
    }
    // After frames [from, to): where playback continues.
    std::int64_t next(std::int64_t from, std::int64_t to) const {
        return active() && from < end && to == end ? start : to;
    }
    // Whether playing from `from` meets its end before `to`.
    bool endsWithin(std::int64_t from, std::int64_t to) const {
        return active() && from < end && end < to;
    }
};

struct TransportState {
    bool playing = false;
    bool countingIn = false;  // playing, but the count-in still holds the position
    std::int64_t sample = 0;  // render position
    double seconds = 0.0;
    LoopRange loop;
};

}  // namespace supple::engine

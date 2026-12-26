// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the clip player's files share (clip_player*.cpp).
#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>

#include "playback/plan_clips.h"

namespace supple::engine::detail {

struct Node;
struct Plan;

// Which pass of `pl`'s period song frame `q` from the anchor falls in.
inline std::int64_t passOf(const ClipPlayer& pl, std::int64_t q) SUPPLE_RT {
    return q >= 0 ? q / pl.periodFrames : -((-q - 1) / pl.periodFrames) - 1;
}

// The channels the reader of a clip's take chain has: the file's, two of a mono one.
inline std::size_t chainChannels(const ClipPlayer& pl) {
    return std::max<std::size_t>(2, pl.audio.data ? pl.audio.data->channels() : 0);
}

// The input side of output frame `i`: `lead` ahead in the timeline, folded
// over the transport loop the output has yet to wrap (true when it did).
inline bool foldInput(const LoopRange* loop, std::int64_t pos, std::int64_t lead, std::uint32_t i,
                      std::int64_t& t) SUPPLE_RT {
    t = pos + i + lead;
    if (!loop || !loop->active() || pos + i >= loop->end || t < loop->end) return false;
    t = loop->start + (t - loop->start) % (loop->end - loop->start);
    return true;
}

// Whether the clip coming in starts on its own fade-in, which stands in for
// the switch's.
bool incomingStandsIn(const Node& n) SUPPLE_RT;
// The song sample where `player`, anchored at `anchor`, going out at a
// switch on song sample `start`, ends.
std::int64_t outgoingEnd(const Node& n, int player, std::int64_t anchor,
                         std::int64_t start) SUPPLE_RT;

// How many frames of quanta a stretched reading runs to reach the block that
// reads it; from further behind it starts again there.
inline constexpr std::int64_t kStretchCatchUp = 32 * kRateQuantum;

void stretchSeekCycle(PlayerReader& r, const ClipPlayer& pl, std::int64_t anchor, bool unanchored,
                      std::int64_t launchCycle, const PlayrateTimeline& timeline, std::int64_t q,
                      Miss miss) SUPPLE_RT;
void stretchSeek(PlayerReader& r, const ClipPlayer& pl, std::int64_t anchor, bool unanchored,
                 const PlayrateTimeline& timeline, std::int64_t q, std::int64_t switchAt,
                 Miss miss) SUPPLE_RT;
bool stretchPrime(PlayerReader& r, const PlayrateTimeline& timeline, std::uint32_t budget,
                  Miss miss) SUPPLE_RT;
std::int64_t warmSwitchDevice(const Plan& p, const Node& n) SUPPLE_RT;
// `r` starts the reading that stretchSeekCycle with these arguments would, from
// the converter one of `spares` holds primed for exactly that. False where none
// does: `r` is left as it was.
bool takeSpare(const LaunchSpares& spares, PlayerReader& r, const ClipPlayer& pl,
               std::int64_t anchor, bool unanchored, std::int64_t launchCycle,
               const PlayrateTimeline& timeline, std::int64_t q) SUPPLE_RT;

// What the player of MIDI clip `clip` plays over its period, in its order.
std::vector<ClipEvent> clipEvents(const model::Session& s, model::Id clip);

// Counted for tests once they ask (stretchPrimes and its like).
extern std::atomic<bool> gMeasureLaunch;
extern std::atomic<std::uint64_t> gLaunchSparesTaken;

}  // namespace supple::engine::detail

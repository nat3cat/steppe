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

// The song position a clip chain's input reads, `lead` ahead of its node, which plays what is at
// `output` (LoopFold's samples). True where it is in a later pass of the loop than that.
inline bool foldInput(const LoopFold& fold, std::int64_t output, std::int64_t lead,
                      std::int64_t& song) SUPPLE_RT {
    song = fold.song(output + lead);
    return song - lead != fold.song(output);
}

// Whether the clip coming in starts on its own fade-in, which stands in for
// the switch's.
bool incomingStandsIn(const Node& n) SUPPLE_RT;
// How a player goes out at a switch: up to the song sample `end`, fading over the last `fade`
// before it. Without a fade it plays its period to the end.
struct Outgoing {
    std::int64_t end = 0, fade = 0;
    // Its share of the output at the song position `clock`.
    double weight(double clock) const SUPPLE_RT {
        if (fade <= 0) return clock < double(end) ? 1.0 : 0.0;
        return 1.0 - std::clamp((clock - double(end - fade)) / double(fade), 0.0, 1.0);
    }
};
// `player`, anchored at `anchor`, at a switch on song sample `start`. `unanchored`: it plays before
// its anchor too.
Outgoing outgoing(const Node& n, int player, std::int64_t anchor, bool unanchored,
                  std::int64_t start) SUPPLE_RT;
// The player that the last switch left (LaunchState::Fade::Player).
Outgoing leaving(const Node& n) SUPPLE_RT;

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

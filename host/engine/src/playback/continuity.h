// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Whether what a node sounds goes on where something comes between two frames: a plan, a start or a
// cut (ADR-0164). It is decided here, and every executor carries it out through cross().
#pragma once

#include <cstdint>
#include <span>

#include "playback/executors.h"
#include "playback/plan.h"
#include "supple/base/rt.h"

namespace supple::engine::detail {

// What becomes of a node.
enum class Goes : std::uint8_t {
    On,       // the song plays on, in another plan or by another executor: all it holds stays
    RingsOn,  // the song jumps, and what sounds in it plays through that (Node::ringsOn)
    Afresh,   // it holds nothing any more, as an offline render begins
};

// What a cut (a new epoch) does to the nodes that someone is heard through (Node::heard). Every
// other one begins afresh.
enum class Cut : std::uint8_t {
    RingOn,  // they play through it
    Afresh,  // they begin afresh too, without a step
    Hard,    // as an offline render begins: smoothTransport is off, or it is recorded
};

// What comes between two frames, for one executor.
struct Boundary {
    enum class Kind : std::uint8_t { Plan, Start, Cut };
    Kind kind = Kind::Plan;
    Cut cut = Cut::Hard;
    // A plan: the executor knows where the song is. One that waits for its place owes its nodes a
    // cut.
    bool placed = true;
    // A plan: what the other executor ran of it is taken over on the frame that it stands at
    // (Handover).
    bool handedOver = false;
};

// `elsewhere`: another executor ran the node in the plan until here, so that what it holds is of
// that one's place in the song, or gone.
constexpr Goes becomes(const Boundary& at, bool elsewhere, bool live, bool heard,
                       bool ringsOn) noexcept {
    switch (at.kind) {
        case Boundary::Kind::Start:  // monitored strips play on
            return live ? Goes::On : Goes::Afresh;
        case Boundary::Kind::Cut:
            return at.cut == Cut::RingOn && ringsOn ? Goes::RingsOn : Goes::Afresh;
        case Boundary::Kind::Plan:
            break;
    }
    if (elsewhere) return at.handedOver ? Goes::On : Goes::Afresh;
    // (One that somebody is heard through only from here on has nothing of theirs to go on with
    // over the cut that is owed.)
    return at.placed || !heard || ringsOn ? Goes::On : Goes::Afresh;
}

// The nodes of `cls` in `p`, which their executor plays from `pos` on, cross a boundary: each is
// located there, and keeps or forgets what it holds. `before`: the plan it ran until here, already
// carried over (carryPlan); null: it ran none. `resets`: set where the plug-in at that place of
// `share`, the executor's own, is to be reset.
void cross(Plan& p, NodeClass cls, const Boundary& at, std::int64_t pos, Plan* before,
           std::span<host::Instance* const> share = {}, std::span<bool> resets = {}) SUPPLE_RT;

// The song's notes end with the next block in the strips of `cls` that ring on over a cut.
void endSong(Plan& p, NodeClass cls) SUPPLE_RT;

}  // namespace supple::engine::detail

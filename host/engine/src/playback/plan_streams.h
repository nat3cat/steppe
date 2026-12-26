// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What a plan plays from the disk, and asking for it before it is played
// (docs/specs/disk-audio.md).
//
// What an executor reads is a function of the song position, the transport's
// loop and the launches, so it can be named ahead of time: what the next block
// may read has to be there (streamsReady), and what the seconds after it will
// read is asked for with the time it is needed by.
#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "disk/disk_reader.h"
#include "playback/executors.h"
#include "supple/base/rt.h"
#include "supple/engine/transport.h"

namespace supple::engine::detail {

struct Clip;
struct Plan;
struct Node;

struct PlanStreams {
    std::shared_ptr<DiskReader> reader;  // null: everything it plays is in memory
    // Every stream, once, and where they play: the items, the nodes whose
    // launched clips may (one that only fades out too), and the frozen tracks.
    std::vector<std::shared_ptr<DiskStream>> all;
    struct Item {
        std::size_t node;
        const Clip* clip;
    };
    std::vector<Item> items;
    std::vector<std::size_t> launched, prints;
    // The start of every launched clip: a launch comes without warning.
    DiskPins entries;
    // How far around a block its nodes read, in song samples: ahead by their take
    // chains' and launches' leads, and with a playrate behind by the latencies,
    // and to both sides by what a converter reads around its position (`reach`).
    std::int64_t before = 0, after = 0, reach = 0;
    // Where each executor last asked for the seconds ahead (Live apart).
    struct Ahead {
        std::int64_t pos = INT64_MAX, at = 0;
    };
    std::array<Ahead, 2> ahead;
};

// Main thread, once the plan is otherwise complete and before it is published.
void prepareStreams(Plan& p);

// Whether the nodes of `cls` can play the block [pos, pos + n) without a gap. It
// asks for what is missing, and for what they will play in the next seconds;
// `loop` as processBlock takes it. The executor of those nodes calls it before
// each block, and does not play one until it says so. Never for a plan that awaits
// its media.
bool streamsReady(Plan& p, std::int64_t pos, std::uint32_t n, NodeClass cls,
                  const LoopRange* loop) SUPPLE_RT;
// What the nodes of `cls` play next has changed (the loop): the next streamsReady
// asks for the seconds ahead at once.
void askAgain(Plan& p, NodeClass cls) SUPPLE_RT;
// Main thread: waits until every node could play from `pos` on, `most` at the
// longest. Only before the plan is published.
void awaitStreams(Plan& p, std::int64_t pos, std::uint32_t n, const LoopRange* loop,
                  std::chrono::milliseconds most);
// Main thread: waits until the clip `player` of `node` can start at once.
void awaitEntry(const Plan& p, const Node& node, int player, std::chrono::milliseconds most);

// A stream that could not be read, or null.
const DiskStream* failedStream(const Plan& p) SUPPLE_RT;

}  // namespace supple::engine::detail

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the plug-ins report from the audio path (parameter changes; ADR-0060),
// on its way to the main thread, with counts of what was dropped.
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "playback/executors.h"
#include "supple/base/rt.h"
#include "supple/base/spsc.h"
#include "supple/engine/realtime.h"

namespace supple::engine {
struct EngineTestAccess;
}

namespace supple::engine::detail {
struct Plan;

class PluginOutputQueue {
  public:
    PluginOutputQueue();

    // --- Executors ---
    // The block an executor has just processed: where it was, and the patch
    // sequence read before it.
    struct Block {
        std::uint64_t epoch = 0;
        std::int64_t pos = 0, stream = 0;
        std::uint64_t patchSequence = 0;
        bool playing = true;  // else the song stands at `pos` for the whole block
        // The frame of its stream that the latest turn of a loop led to, and how
        // far back in the song that was. 0: none.
        std::int64_t turnedAt = 0, turnedBack = 0;
    };
    // Queues what the nodes `side` runs in `p` reported in it, and counts what
    // they dropped. True when there is something for the main thread. `split`:
    // the other executor runs the other nodes.
    bool publish(Plan& p, Side side, bool split, const Block& at) SUPPLE_RT;

    // --- Main thread ---
    PluginOutputs take();
    // An instance no plan runs reported it (host::Instance::takeIdleOutputs),
    // or dropped `count`.
    void addIdle(const PluginOutput& output);
    void dropIdle(model::Id fx, std::uint64_t count);
    std::uint64_t dropped() const { return dropped_.load() + idleDropped_; }
    // Modulation events that waited past their grid point for room in a block:
    // all of them, and since the last asked.
    std::uint64_t modulationDeferred() const { return modDeferred_.load(); }
    std::uint64_t takeModulationDeferred();

  private:
    friend struct ::supple::engine::EngineTestAccess;
    static constexpr std::size_t kEvents = 4096, kFx = 512;
    using Ring = SpscRing<PluginOutput, kEvents>;

    // Any thread: `fx` lost an output, named for the next take().
    void nameDropped(model::Id fx) SUPPLE_RT;

    PerSide<std::unique_ptr<Ring>> rings_;
    std::atomic<std::uint64_t> dropped_{0}, voicesDropped_{0}, modDeferred_{0};
    // (kind + 1) << 32 | n each; more than fit set allFx_.
    std::array<std::atomic<std::uint64_t>, kFx> droppedFx_{};
    std::atomic<std::uint32_t> droppedFxCount_{0};
    std::atomic<bool> allFx_{false};

    // The main thread's.
    std::vector<PluginOutput> idle_;  // at most kEvents
    std::uint64_t idleDropped_ = 0, deferredSeen_ = 0;
};

// Wakes the main thread once the callback has played to a frame.
class PlayedAlarm {
  public:
    // Main thread: replaces the last one. INT64_MAX: none. The caller then
    // checks whether that frame was passed already: either the callback sees
    // this, or that check sees what it played.
    void set(std::uint64_t epoch, std::int64_t stream);
    // The callback, having published that it played `epoch` up to `stream`:
    // whether it reached the frame, once.
    bool reached(std::uint64_t epoch, std::int64_t stream) SUPPLE_RT;

  private:
    friend struct ::supple::engine::EngineTestAccess;
    std::atomic<std::uint64_t> serial_{0}, epoch_{0};
    std::atomic<std::int64_t> stream_{INT64_MAX};
    std::uint64_t seen_ = 0;  // the callback's
};

}  // namespace supple::engine::detail

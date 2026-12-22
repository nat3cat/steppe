// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A plan's notes in one block (plan_events.cpp).
#pragma once

#include <array>
#include <cstdint>
#include <span>

#include "playback/plan.h"
#include "supple/base/rt.h"

namespace supple::engine::detail {

// The timeline notes a stage's input holds as its block is put together, by
// their compiled ids: those from before the block, then the block's. A wrap
// ends them. Kept in the stage's pendingVoices, which prepareNoteIds refills.
class InputNotes {
  public:
    explicit InputNotes(Stage& stage) SUPPLE_RT;
    // `e` into the block; past its room it is dropped and counted.
    void add(const host::Event& e) SUPPLE_RT;
    // `e`, which is in the block already.
    void follow(const host::Event& e) SUPPLE_RT;
    // Ends every held note at frame `at`.
    void endAll(std::uint32_t at) SUPPLE_RT;

  private:
    bool push(const host::Event& e) SUPPLE_RT;

    Stage& stage_;
};

// Updates what `st` holds from the block it processed; `held` and `liveHeld`
// (the device's) are counted by channel and key.
void trackVoices(Stage& st, std::array<std::uint8_t, 16 * 128>* held,
                 std::array<std::uint8_t, 16 * 128>* liveHeld = nullptr) SUPPLE_RT;
// Ends the notes `st` holds at the block's start.
void releaseVoices(Stage& st, bool includeLive, bool onlyPending = false, std::int64_t pos = 0,
                   bool endDevice = false) SUPPLE_RT;

// The plan sample heard at device frame `device`, for something `shift` later.
double mappedAt(const Plan& p, bool live, std::int64_t device, std::int64_t shift) SUPPLE_RT;
// The first of the block's `frames` at or past the plan sample `event`.
std::uint32_t eventOffset(const Plan& p, bool live, std::int64_t pos, std::uint32_t frames,
                          std::int64_t shift, std::int64_t event) SUPPLE_RT;
void rateEvents(Plan& p, bool live, std::span<const TimedEvent> events, Stage& stage,
                std::int64_t pos, std::uint32_t frames, std::int64_t shift, bool& fresh) SUPPLE_RT;
void unityTakeEvents(const Plan& p, bool live, TakeChain& tc, Stage& stage, std::int64_t shift,
                     std::int64_t pos, std::uint32_t n, const LoopRange* loop) SUPPLE_RT;

}  // namespace supple::engine::detail

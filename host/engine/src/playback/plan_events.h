// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A plan's notes in one block (plan_events.cpp).
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>

#include "playback/plan.h"
#include "supple/base/rt.h"

namespace supple::engine::detail {

struct NotesFeed;

// The timeline notes a stage's input holds as its block is put together, by
// their compiled ids: those from before the block, then the block's. A wrap
// ends them. Kept in the stage's pendingVoices, which prepareNoteIds refills.
class InputNotes {
  public:
    // `chasing`: the stream's, which hears what the block gets.
    InputNotes(Stage& stage, ChaseState& chasing) SUPPLE_RT;
    // `e` into the block; past its room it is dropped and counted. A pressure goes to the key that
    // its note has.
    void add(host::Event e) SUPPLE_RT;
    // `e`, which is in the block already.
    void follow(const host::Event& e) SUPPLE_RT;
    // Ends every held note at frame `at`.
    void endAll(std::uint32_t at) SUPPLE_RT;

  private:
    bool push(const host::Event& e) SUPPLE_RT;

    Stage& stage_;
    ChaseState& chasing_;
};

// A stream of the timeline's: its events, what a start finds in their past, and its starts.
struct TimelineStream {
    std::span<const TimedEvent> events;
    const ChaseIndex& chase;
    ChaseState& chasing;

    std::size_t cursorAt(double sample) const SUPPLE_RT {
        return static_cast<std::size_t>(
            std::lower_bound(events.begin(), events.end(), sample,
                             [](const TimedEvent& e, double x) { return double(e.sample) < x; }) -
            events.begin());
    }
    // It starts at frame `at` of the block: what its events before `cursor`
    // still hold there, each through `send`, where the song stands at sample
    // `heard` (a note that has ended by then is over).
    template <class Send>
    void start(std::size_t cursor, double heard, std::uint32_t at, Send&& send) const SUPPLE_RT {
        std::uint32_t order = kFirstChased;
        const auto put = [&](host::Event e) SUPPLE_RT {
            e.time = at;
            markChased(e, ++order);
            chasing.yield(e);
            send(e);
        };
        const auto back = [&](host::Event e) SUPPLE_RT {
            e.time = at;
            markChased(e, kBeforeStart);
            send(e);
        };
        const auto putAt = [&](std::size_t i) SUPPLE_RT { put(events[i].event); };
        chasing.begin(at);
        chasing.rest(chase, cursor, back);
        chasing.controllers(chase, cursor, putAt);
        chasing.notes(
            chase, cursor,
            [&](std::size_t end) SUPPLE_RT { return double(events[end].sample) <= heard; }, putAt);
    }
};
template <class Of>
TimelineStream streamOf(Of& of) SUPPLE_RT {
    return {of.events, of.chase, of.chasing};
}

// What `node`'s own notes and controllers, the arrangement's or its clip's, hold as its frame
// `device` begins, into `past`: an onset under its compiled id.
void ownPast(const Plan& p, const Node& node, std::int64_t device, StreamPast& past) SUPPLE_RT;
// The same of what the instrument of `node`'s take chain `tc` hears, and of what a Notes module of
// the rack `node` plays of the track it follows.
void takePast(const Plan& p, const Node& node, const TakeChain& tc, std::int64_t device,
              StreamPast& past) SUPPLE_RT;
void feedPast(const Plan& p, const Node& node, const NotesFeed& feed, std::int64_t device,
              StreamPast& past) SUPPLE_RT;

// Updates what `st` holds from the block it processed; `held` and `liveHeld`
// (the device's) are counted by channel and key.
void trackVoices(Stage& st, std::array<std::uint8_t, 16 * 128>* held,
                 std::array<std::uint8_t, 16 * 128>* liveHeld = nullptr) SUPPLE_RT;
// Ends the notes `st` holds at the block's start.
void releaseVoices(Stage& st, bool includeLive, bool onlyPending = false, std::int64_t pos = 0,
                   bool endDevice = false) SUPPLE_RT;

// The plan sample heard at device frame `device`, for something `shift` later.
double mappedAt(const Plan& p, bool live, std::int64_t device, std::int64_t shift) SUPPLE_RT;
void rateEvents(Plan& p, bool live, const TimelineStream& stream, Stage& stage, std::int64_t pos,
                std::uint32_t frames, std::int64_t shift) SUPPLE_RT;
void unityTakeEvents(const Plan& p, bool live, TakeChain& tc, Stage& stage, std::int64_t shift,
                     std::int64_t pos, std::uint32_t n, bool again) SUPPLE_RT;

}  // namespace supple::engine::detail

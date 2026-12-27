// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Starting in the middle of a stream of notes and controllers (docs/specs/midi.md, "Starting in the
// middle"): what its past still holds at a place in it, found without playing the past again.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include "midi/player_controls.h"
#include "midi/resting_controllers.h"
#include "supple/base/rt.h"
#include "supple/host/process.h"
#include "supple/model/ids.h"

namespace supple::engine::detail {

// Whose a controller in a track's stream is, in the field only a note's event is read for: the
// player's or the song's. Where some of its takes have an instrument of their own, the song's come
// twice: what the track's plug-ins hear, of the other takes alone, and what its sends hear, of all.
// A pedal that one take leaves to the next holds on in the second and comes up in the first.
inline constexpr std::int32_t kPlayersController = -1, kSendsController = -2, kSongsController = -3,
                              kChainsController = -4;
inline constexpr std::size_t kControllerPlaces = 3 * 16;  // by who hears it and by channel

// Over a stream's events in their playing order, by index: a track's on the timeline, a clip's over
// its period. Built with them on the main thread. A start asks it for the past's events that still
// count, and sends those again: each distinct controller's last one, and the onsets of the notes
// that haven't ended.
class ChaseIndex {
  public:
    bool empty() const SUPPLE_RT { return keys_.empty() && onsets_.empty(); }
    // The most events one start takes from it.
    std::size_t most() const SUPPLE_RT { return most_; }

    // The controllers events [0, cursor) leave in force, in playing order: the last value of each,
    // and what it was sent under (a program's bank, a data entry's parameter number). `found` is
    // the caller's, with room for most(). How many places were looked at.
    std::size_t controllers(std::size_t cursor, std::vector<std::uint32_t>& found) const SUPPLE_RT;
    // The onsets before `cursor` whose note ends at or after it, in playing order, with each key's
    // last pressure since and the sostenuto pedal among them: both concern the notes held when they
    // come. `over(end)`: whether a note ending with that event is over at the start's first frame.
    template <class Over>
    std::size_t notes(std::size_t cursor, std::vector<std::uint32_t>& found,
                      Over&& over) const SUPPLE_RT {
        const std::size_t looked = held(cursor, found);
        std::size_t kept = 0;
        for (const std::uint32_t note : found)
            if (ends_[note] == kNone || !over(std::size_t{ends_[note]})) found[kept++] = note;
        found.resize(kept);
        return looked + withTouch(cursor, found);
    }
    // For a stream that repeats: the sostenuto pedals that a pass before leaves down, unless this
    // pass has moved them by `cursor`. They go before its notes, of which they catch none.
    void sostenutoLeft(std::size_t cursor, std::vector<std::uint32_t>& found) const SUPPLE_RT;
    // Whether one of events [0, cursor) sets the controller of `place` (Resting).
    bool sets(std::size_t place, std::size_t cursor) const SUPPLE_RT;

  private:
    friend class ChaseIndexBuilder;
    static constexpr std::uint32_t kNone = UINT32_MAX;
    // One controller's events: steps_[first, first + count), and for one sent under others the
    // two indices of each (kNone: not sent) from needs_[needs] on.
    struct Key {
        std::uint32_t code = 0, first = 0, count = 0, needs = kNone;
    };
    const Key* find(std::uint32_t code) const SUPPLE_RT;
    // Its last event before `cursor`, as a place in steps_, or kNone.
    std::uint32_t last(const Key& key, std::size_t cursor) const SUPPLE_RT;
    // The last event before `cursor` of a key's pressure or a pedal, unless a
    // reset of its channel's controllers has come since; or kNone. `looked`
    // counts the places.
    std::uint32_t touch(std::uint32_t where, std::uint32_t code, std::size_t cursor,
                        std::size_t& looked) const SUPPLE_RT;
    std::size_t held(std::size_t cursor, std::vector<std::uint32_t>& found) const SUPPLE_RT;
    std::size_t withTouch(std::size_t cursor, std::vector<std::uint32_t>& found) const SUPPLE_RT;

    std::size_t most_ = 0;
    // By code: the controllers, and from pressures_ on the key pressures.
    std::vector<Key> keys_;
    std::size_t pressures_ = 0;
    std::vector<std::uint32_t> steps_, needs_;
    std::vector<std::uint32_t> onsets_, ends_;  // each note's first and last event, by onset
    std::vector<std::uint16_t> address_;        // its channel * 128 + key
    std::vector<std::uint32_t> latest_;         // a heap over them: the latest end below each node
};

// Fills a ChaseIndex from a stream's events in their playing order. On the main thread.
class ChaseIndexBuilder {
  public:
    void add(const host::Event& e);
    ChaseIndex finish();

  private:
    friend class ControllersInForce;
    static constexpr std::uint32_t kNone = ChaseIndex::kNone;
    struct Value {
        std::uint32_t code, at, need, alsoNeed;
    };
    struct Open {
        std::int32_t id;
        std::uint32_t note;
        std::int16_t channel;
    };
    // What a channel's data entry sets: the parameter number its last events select, of one of two
    // kinds, the non-registered (CC 98 and 99) and the registered (100 and 101).
    struct Selection {
        enum class Kind : std::int8_t { None, Null, NonRegistered, Registered };
        Kind kind = Kind::None;
        std::array<std::uint32_t, 4> at{kNone, kNone, kNone, kNone};
        std::array<std::uint8_t, 4> number{};
    };
    struct Channel {
        Selection selected;
        std::array<std::uint32_t, 2> bank{kNone, kNone};
        bool sostenuto = false;  // its pedal is down
    };
    void addControl(std::uint32_t at, std::uint32_t where, const std::uint8_t* midi);

    ChaseIndex index_;
    std::uint32_t count_ = 0;
    std::size_t mostHeld_ = 0;
    std::vector<Value> values_;
    std::vector<Open> open_;
    std::array<Channel, kControllerPlaces> channels_{};
};

// The same for one place that moves on with the stream: which of the controllers so far are in
// force, with what they were sent under, by index and in playing order. No key's pressure.
class ControllersInForce {
  public:
    void add(const host::Event& e);
    std::vector<std::uint32_t> list() const;

  private:
    ChaseIndexBuilder events_;
    std::unordered_map<std::uint32_t, ChaseIndexBuilder::Value> last_;  // by code
};

template <class Events>
ChaseIndex chaseIndexOf(const Events& events) {
    ChaseIndexBuilder builder;
    for (const auto& e : events) builder.add(e.event);
    return builder.finish();
}

// The controllers a wrap or a return puts back to rest where nothing sets them: a pedal held as the
// loop ends would otherwise stay down for good.
struct Resting {
    static constexpr std::size_t kKinds = RestingControllers::kCount,
                                 kPlaces = kControllerPlaces * kKinds;
    // The place `e` moves, or kPlaces.
    static std::size_t place(const host::Event& e) SUPPLE_RT;
    static host::Event event(std::size_t place) SUPPLE_RT;
};

// A chased event's place among those of its start, from 1, in the field only a parameter's event is
// read for: a stream keeps the start's events together and in their own order, after what ends at
// their frame and before what plays there (MidiOrder), and a send passes that on.
inline void markChased(host::Event& e, std::uint32_t order) SUPPLE_RT { e.paramId = order; }

// With the mark of a controller that the song only gives back: it goes to where whoever hears it
// has it, or to rest.
inline constexpr std::uint32_t kGoesBack = 1u << 30;
// The first place is for what goes before a start's own events: the controllers that a cut or a
// start puts back (PlayerControls, ChaseState::rest), which the song may move again there.
inline constexpr std::uint32_t kFirstChased = 1, kBeforeStart = kFirstChased | kGoesBack;

inline constexpr std::uint32_t kStreamHolds = 1u << 31;
inline std::uint32_t chasedMark(const host::Event& e) SUPPLE_RT {
    using Kind = host::Event::Kind;
    return e.kind == Kind::Midi || e.kind == Kind::NoteOn ? e.paramId & ~kStreamHolds : 0;
}
inline bool putsBack(const host::Event& e) SUPPLE_RT {
    return e.kind == host::Event::Kind::Midi && (chasedMark(e) & kGoesBack) != 0;
}
// What the song has left at rest in front of a start is nobody's: `e`, chased, goes to where
// `player` has it, if that is somewhere else.
inline void leaveToPlayer(host::Event& e, const PlayerControls& player) SUPPLE_RT {
    if (e.kind != host::Event::Kind::Midi || !chasedMark(e) || putsBack(e) || !player.away(e.midi))
        return;
    player.hold(e.midi);
    markChased(e, chasedMark(e) | kGoesBack | (e.paramId & kStreamHolds));
}

// One stream's starts, kept with it.
struct ChaseState {
    // Its next block that plays starts somewhere: a seek, a wrap, a return from the launcher, the
    // first block after a stop.
    bool due = true;
    // It has started at this block's first frame, or doesn't play: nothing of
    // it began before the block.
    bool began = true;
    // What hears it is new and the stream plays on: what lies ahead of the song
    // is no gap to catch up with (rateEvents).
    bool joins = false;
    // The controllers it has left away from rest.
    using Moved = std::array<std::uint16_t, Resting::kPlaces / Resting::kKinds>;
    Moved moved{};
    std::vector<std::uint32_t> found;  // reserved
    // Someone plays its instrument too: what goes back to rest goes to where they have it. Set with
    // each block, since it lies beside this in the node.
    const PlayerControls* player = nullptr;

    static void hear(Moved& moved, const host::Event& e) SUPPLE_RT;
    void hear(const host::Event& e) SUPPLE_RT { hear(moved, e); }
    // Its instrument was reset, and starts at rest.
    void restart() SUPPLE_RT {
        due = true;
        moved.fill(0);
    }
    // `e`, chased, as it is where someone plays its instrument too.
    void yield(host::Event& e) const SUPPLE_RT {
        if (player) leaveToPlayer(e, *player);
    }
    // It starts at frame `at` of the block.
    void begin(std::uint32_t at) SUPPLE_RT {
        due = joins = false;
        began = began || at == 0;
    }
    // What all hear has moved counts for the track's plug-ins and for its sends
    // (kChainsController), and the other way round.
    void tellApart() SUPPLE_RT {
        for (std::size_t c = 0; c < 16; ++c) {
            const auto all = std::exchange(moved[c], std::uint16_t{0});
            for (const std::size_t of : {c + 16, c + 32})
                moved[of] = static_cast<std::uint16_t>(moved[of] | all);
        }
    }
    void tellAlike() SUPPLE_RT {
        for (std::size_t c = 0; c < 16; ++c)
            for (const std::size_t of : {c + 16, c + 32})
                moved[c] = static_cast<std::uint16_t>(moved[c] |
                                                      std::exchange(moved[of], std::uint16_t{0}));
    }
    void carry(const ChaseState& old) SUPPLE_RT {
        due = old.due;
        joins = old.joins;
        moved = old.moved;
    }
    // Puts back to rest what it has moved and events [0, cursor) don't set, through `send(event)`.
    template <class Send>
    void rest(const ChaseIndex& index, std::size_t cursor, Send&& send) SUPPLE_RT {
        rest([&](std::size_t place) SUPPLE_RT { return index.sets(place, cursor); }, send);
    }
    // The same for each place that stays(place) isn't true of.
    template <class Stays, class Send>
    void rest(Stays&& stays, Send&& send) SUPPLE_RT {
        for (std::size_t at = 0; at < Resting::kPlaces; ++at)
            if ((moved[at / Resting::kKinds] >> (at % Resting::kKinds) & 1) && !stays(at)) {
                host::Event e = Resting::event(at);
                if (player) player->hold(e.midi);
                send(e);
            }
    }
    // ChaseIndex's, each through `send(event index)`.
    template <class Send>
    void controllers(const ChaseIndex& index, std::size_t cursor, Send&& send) SUPPLE_RT {
        index.controllers(cursor, found);
        for (const std::uint32_t i : found) send(std::size_t{i});
    }
    // sostenutoLeft's.
    template <class Send>
    void sostenutoLeft(const ChaseIndex& index, std::size_t cursor, Send&& send) SUPPLE_RT {
        index.sostenutoLeft(cursor, found);
        for (const std::uint32_t i : found) send(std::size_t{i});
    }
    template <class Over, class Send>
    void notes(const ChaseIndex& index, std::size_t cursor, Over&& over, Send&& send) SUPPLE_RT {
        index.notes(cursor, found, over);
        for (const std::uint32_t i : found) send(std::size_t{i});
    }
};

// A strip's own controllers in a block, the song's and its player's, as they are followed frame by
// frame beside the sends into it: one that falls silent finds there what stands at its frame, and
// not where the block's end leaves it.
struct OwnControllers {
    ChaseState::Moved moved{};      // the song's away from rest, so far
    std::size_t next = 0, end = 0;  // what comes, among the block's events

    // The block's own begin behind its first `events`.
    void begin(const ChaseState& chasing, std::size_t events) SUPPLE_RT {
        moved = chasing.moved;
        next = events;
    }
};

// What a stream's past holds at one place, for one that begins to hear it there while it plays on,
// and for all that hear it where an edit has changed that past.
struct StreamPast {
    struct Held {
        host::Event event;
        model::Id route{};        // the send it came by; none: the stream's own
        std::int32_t slot = -1;   // of a note's onset: where the stream holds it
        std::uint32_t order = 0;  // the controllers, then the notes with what concerns them
    };
    std::vector<Held> held;  // reserved
    ChaseState chasing;      // room to look things up
    // What the plan before held where it was left, until its listeners know the difference.
    std::vector<Held> told;
    bool edited = false;

    void reserve(std::size_t room) {
        held.reserve(2 * room);  // tellApart
        chasing.found.reserve(room);
    }
    void add(const host::Event& e, bool amongNotes) SUPPLE_RT {
        if (held.size() == held.capacity()) return;
        const auto order = static_cast<std::uint32_t>(held.size());
        held.push_back({e, {}, -1, order | (amongNotes ? 1u << 31 : 0u)});
    }
    void sort() SUPPLE_RT {
        std::sort(held.begin(), held.end(),
                  [](const Held& a, const Held& b) { return a.order < b.order; });
    }
    bool holds(std::int32_t slot) const SUPPLE_RT {
        return std::any_of(held.begin(), held.end(), [&](const Held& h) { return h.slot == slot; });
    }
    // Whether it holds the stream's own note of the compiled id `note`.
    bool plays(std::int32_t note) const SUPPLE_RT {
        return std::any_of(held.begin(), held.end(), [&](const Held& h) {
            return h.event.kind == host::Event::Kind::NoteOn && h.event.noteId == note &&
                   h.route == model::Id{};
        });
    }
    // The stream of `was`, whose state is `state` there, plays on in another plan: gather(past)
    // finds what it holds as that is left.
    template <class Gather>
    void carry(StreamPast& was, const ChaseState& state, Gather&& gather) SUPPLE_RT {
        if (state.due) return;  // it starts, whatever it held
        if (!was.edited) {
            was.held.clear();
            gather(was);
        }
        std::swap(told, was.edited ? was.told : was.held);
        edited = true;
    }
    // Then, before anything of the stream is sent: the controllers that stand elsewhere now, as a
    // start would tell them, and only those. A sound is loaded anew by a program that is sent
    // twice.
    template <class Gather, class Send>
    void mend(ChaseState& stream, Gather&& gather, Send&& send) SUPPLE_RT {
        if (!std::exchange(edited, false) || stream.due) return;
        held.clear();
        gather(*this);
        // An edit may give a take an instrument of its own, or take the only one away.
        const bool alike = !isApart(held);
        if (!alike || isApart(told)) {
            tellApart(held);
            tellApart(told);
            stream.tellApart();
        }
        keepControllers(held);
        keepControllers(told);
        // What neither has set stays: a clip leaves the controllers of the one before as they are.
        stream.rest([&](std::size_t place)
                        SUPPLE_RT { return sets(held, place) || !sets(told, place); },
                    [&](host::Event e) SUPPLE_RT {
                        markChased(e, kBeforeStart);
                        send(e);
                    });
        keepChanges();
        std::uint32_t order = kFirstChased;
        const auto tell = [&](host::Event e) SUPPLE_RT {
            e.time = 0;
            markChased(e, ++order);
            stream.yield(e);
            send(e);
        };
        for (const Held& h : held) {
            if (!RestingControllers::resetsAll(h.event.midi)) {
                tell(h.event);
                continue;
            }
            // Of a reset only the parameter it leaves unselected is still to be told.
            for (const std::uint8_t half : {std::uint8_t(101), std::uint8_t(100)}) {
                host::Event none = h.event;
                none.midi[1] = half;
                none.midi[2] = 127;
                tell(none);
            }
        }
        if (alike) stream.tellAlike();
    }

  private:
    // Whether the plug-ins of `list`'s stream and its sends are told of controllers apart
    // (kChainsController), and that done for those that both hear.
    static bool isApart(const std::vector<Held>& list) SUPPLE_RT;
    static void tellApart(std::vector<Held>& list) SUPPLE_RT;
    // Leaves of `list` the controllers in force, each kind of a channel together.
    static void keepControllers(std::vector<Held>& list) SUPPLE_RT;
    // Leaves of those in `held` the ones that `told` has otherwise.
    void keepChanges() SUPPLE_RT;
    static bool sets(const std::vector<Held>& list, std::size_t place) SUPPLE_RT;
};

// A chased event that the stream has held all along: it is for the plug-ins that join it here
// (Stage::joins), not for those that have heard it.
inline void markHeld(host::Event& e) SUPPLE_RT { e.paramId |= kStreamHolds; }
inline bool streamHolds(const host::Event& e) SUPPLE_RT {
    using Kind = host::Event::Kind;
    return (e.kind == Kind::Midi || e.kind == Kind::NoteOn) && (e.paramId & kStreamHolds) != 0;
}

}  // namespace supple::engine::detail

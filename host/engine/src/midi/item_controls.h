// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The controllers that items play (docs/specs/midi.md, "The edges of an item"), for the engine and
// for the commands that write down what an item plays.
#pragma once

#include <algorithm>
#include <bitset>
#include <cmath>
#include <cstdint>
#include <vector>

#include "playback/chase.h"
#include "supple/midi/midi.h"
#include "supple/model/source_mapping.h"

namespace supple::engine::detail {

// Which controllers some events move.
class MovedControls {
  public:
    void add(const midi::Control& c) { moved_.set(place(c)); }
    bool has(const midi::Control& c) const { return moved_.test(place(c)); }
    // Whether they move this one, by itself or by a reset of all of its channel's.
    bool moves(const midi::Control& c) const {
        return has(c) || has({0, midi::ControlKind::CC, c.channel, 121, 0});
    }
    bool any() const { return moved_.any(); }

  private:
    static std::size_t place(const midi::Control& c) {
        return (static_cast<std::size_t>(c.kind) * 16 + (c.channel & 15u)) * 128 +
               (c.kind == midi::ControlKind::CC ? c.number & 127u : 0u);
    }
    std::bitset<std::size_t{5} * 16 * 128> moved_;
};

// The controllers a stream has moved so far, as one has them who heard it all.
class HeardControls {
  public:
    void hear(const midi::Control& c) { heard_.push_back(c); }
    // The last event of each, with what it was sent under (a program's bank, a data entry's
    // parameter), in playing order. A key's pressure isn't among them: it belongs to a note.
    std::vector<midi::Control> held();

  private:
    std::vector<midi::Control> heard_, counted_;  // those since held() was asked, and before
    ControllersInForce inForce_;                  // of those counted
};

// Those of `held` that MIDI names a rest for and that are away from it, there.
std::vector<midi::Control> letGo(const std::vector<midi::Control>& held);

// What is to be sent where a stream left `from` for `to` to be in force there, both as held() has
// them: with what it was sent under, on ticks from 0 on, since a sequence keeps those of one tick
// in an order of its own. One at rest and one that was never moved are the same.
std::vector<midi::Control> changed(const std::vector<midi::Control>& from,
                                   const std::vector<midi::Control>& to);

inline bool sameController(const midi::Control& a, const midi::Control& b) {
    return a.kind == b.kind && a.channel == b.channel && a.number == b.number;
}
inline bool resetsControllers(const midi::Control& c) {
    return c.kind == midi::ControlKind::CC && c.number == 121;
}

// Whether an item that repeats its source begins in a later pass: it has heard those before.
inline bool beginsInLaterPass(const model::SourceBeatMapping& mapping, bool looping) {
    return looping && mapping.offset >= mapping.sourceLength && mapping.sourceOffset(true) > 0;
}

// What an item that repeats `seq` lets go of as the source ends. One that was recorded with a pedal
// down does so at its end, of which a loop plays nothing.
struct LoopEnds {
    // Where a pass ends and the next begins, but for what that one moves right there.
    std::vector<midi::Control> ofPass;
    // Where the item ends: also what the next pass would have begun with letting go of.
    MovedControls ofItem;
};
LoopEnds loopEnds(const midi::Sequence& seq);

// What an item brings to the notes that are held where it begins, after they were struck again
// there: the last pressure on their keys, and a sostenuto pedal that caught some of them.
std::vector<midi::Control> onHeldNotes(const midi::Sequence& seq,
                                       const model::SourceBeatMapping& mapping, bool looping);

// Why an item plays a controller: it goes back to rest at the item's end or at a pass's, the
// source moved it before the item begins, the source moves it in the item, or it is one of
// onHeldNotes. In the order they have at one place.
enum class Moves : std::uint8_t { End, Held, Own, OnNotes };
enum class Placed { Within, Past, Enough };  // Enough: no more are wanted

// Calls place(beat, control, Moves) for the controllers of an item of `beats` beats, by the item's
// beats: at 0 what its source has moved before the item begins and onHeldNotes, then what it moves
// in it, whose place `place` tells, then at the item's end those that go back to rest there: what
// the source would still have moved, had the item gone on. What the source itself leaves away from
// rest stays there, since it may be meant for what follows. Where a pass of a loop ends, what the
// source lets go of at its end or behind it goes back to rest, unless the next pass moves it there.
template <class Place>
void placeControls(const midi::Sequence& seq, const model::SourceBeatMapping& mapping, bool looping,
                   double beats, Place&& place) {
    if (seq.controls.empty() || seq.ppq <= 0) return;
    const auto each = [&](int pass, auto&& f) {
        for (const midi::Control& c : seq.controls) {
            if (looping && c.tick >= seq.length) continue;
            f(mapping.itemBeat(static_cast<double>(c.tick) / seq.ppq, pass, looping), c);
        }
    };
    HeardControls before;
    const auto hearBefore = [&](double beat, const midi::Control& c) {
        if (beat < 0) before.hear(c);
    };
    // Where a later pass begins within the item, it begins as the source does.
    const LoopEnds ends = looping ? loopEnds(seq) : LoopEnds{};
    if (beginsInLaterPass(mapping, looping)) {
        each(-1, hearBefore);
        for (const midi::Control& c : ends.ofPass) before.hear(c);
    }
    each(0, hearBefore);
    const std::vector<midi::Control> onNotes = onHeldNotes(seq, mapping, looping);
    HeardControls played;
    for (const midi::Control& c : before.held()) {
        const bool later = std::any_of(onNotes.begin(), onNotes.end(), [&](const midi::Control& x) {
            return sameController(x, c);
        });
        if (!later && place(0.0, c, Moves::Held) != Placed::Within) return;
        played.hear(c);
    }
    for (const midi::Control& c : onNotes)
        if (place(0.0, c, Moves::OnNotes) != Placed::Within) return;
    MovedControls later = ends.ofItem;
    // The last pass that begins within the item.
    const double passes =
        looping ? std::ceil((beats - mapping.itemBeat(0, 0, true)) / mapping.period() - 1e-9) : 1;
    const int last = std::max(0, static_cast<int>(passes) - 1);
    for (int pass = 0; pass <= last; ++pass) {
        bool enough = false;
        each(pass, [&](double beat, const midi::Control& c) {
            if (beat < 0 || enough) return;
            const Placed placed = place(beat, c, Moves::Own);
            enough = placed == Placed::Enough;
            if (placed == Placed::Past) later.add(c);
            // (The last two passes have moved all there is.)
            if (placed == Placed::Within && pass + 1 >= last) played.hear(c);
        });
        if (enough) return;
        if (pass == last) break;
        for (const midi::Control& c : ends.ofPass) {
            if (place(mapping.itemBeat(0, pass + 1, true), c, Moves::End) == Placed::Enough) return;
            played.hear(c);
        }
    }
    if (!later.any()) return;
    for (const midi::Control& c : letGo(played.held()))
        if (later.moves(c)) place(beats, c, Moves::End);
}

// A controller played on a track, by one of its items.
struct PlayedControl {
    std::int64_t at;
    midi::Control control;
    std::uint64_t item;
    Moves moves = Moves::Own;
    bool withOnset = false;  // TimedEvent's
    double beat = 0;         // of a clip's, where in its period
    std::int16_t key = -1;   // a pressure's, as it is written: `control` has the key that sounds
};
// Puts them in order, and leaves out what the edges of items that meet needn't do: letting go of
// what another item has moved since or moves just there, and setting what is set already. So the
// pieces of an item that was split play as it did.
void joinEdges(std::vector<PlayedControl>& played);

}  // namespace supple::engine::detail

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Notes in a plan: compiled events, what each held note is known by, and the
// voices of a track's MIDI stream and bus.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <span>
#include <tuple>
#include <utility>
#include <vector>

#include "midi/midi_order.h"
#include "supple/base/rt.h"
#include "supple/host/process.h"
#include "supple/midi/midi.h"
#include "supple/model/ids.h"

namespace supple::engine::detail {

// A clip's or item's controller, pressure, program or bend as a MIDI event. The event's own `key`
// is the one that a key's pressure is written for (pressHeld).
host::Event controlEvent(const midi::Control& c);
// And back: the bytes of a channel's message that isn't a note's, on tick 0.
midi::Control controlOf(const std::uint8_t (&bytes)[3]);

// Held input notes (not release tails). Preserve the full CLAP address: a
// NoteEnd with id -1 uses the tuple, and each -1 field is a wildcard.
// NoteOrigin::item's mark for a launched clip's note (its clip's id beside it).
inline constexpr std::uint64_t kClipOrigin = std::uint64_t{1} << 63;
struct NoteOrigin {
    std::uint64_t item = 0, take = 0, source = 0;
    std::int64_t tick = 0;
    std::int32_t pass = 0;
    // A following take's note (ADR-0098): its key is the mapped one, so a
    // plan swap carries it, and its note-off pairs with it, by its written
    // key, as a launched clip's (kClipOrigin). Not part of the address.
    bool followed = false;
    // The source note's written key. A keyless note is addressed by it in
    // place of the key it sounds at, which its context may change: the notes
    // of a chord share the rest of their address.
    std::int16_t written = 0;
    auto address() const { return std::tuple{item, take, source, tick, pass}; }
    bool keyless() const { return (item & kClipOrigin) != 0 || followed; }
    // The key a note source is addressed by: the written one for a keyless note.
    std::int16_t addressKey(std::int16_t key) const { return keyless() ? written : key; }
};
struct NoteSource {
    NoteOrigin origin{};
    std::int64_t start = 0, end = 0;
    std::int16_t port = 0, channel = 0, key = 0;
    std::uint32_t ordinal = 0;
    std::int32_t id = -1;
    bool unison = false;
    // Within a run of equal addresses the index itself is in note
    // order. Its touchOrder fields give the order with gate ignored.
    std::uint8_t touchOrder = 0;
    static constexpr std::size_t kUnisonLimit = 64;
    const midi::Note* written = nullptr;  // owned by Plan::sourceNotes, invisible to the plug-in
    static bool touchLess(const NoteSource& a, const NoteSource& b) {
        if (!a.written || !b.written) return !a.written && b.written;
        const auto& x = *a.written;
        const auto& y = *b.written;
        return std::tie(x.velocity, x.offVelocity, x.turns) <
               std::tie(y.velocity, y.offVelocity, y.turns);
    }
    auto addressWithoutOrdinal() const {
        return std::tuple_cat(origin.address(), std::tuple{port, channel, origin.addressKey(key)});
    }
    auto address() const { return std::tuple_cat(addressWithoutOrdinal(), std::tuple{ordinal}); }
};

inline bool isKeyPressure(const host::Event& e) SUPPLE_RT {
    return e.kind == host::Event::Kind::Midi && (e.midi[0] & 0xf0) == 0xa0;
}
// A held note keeps its key when the harmony is edited under it (ADR-0098), while its pressures are
// compiled for the key that it would have now. Gives `e`, one of the song's own, the key that the
// note of its written key has, unless such a note sounds where it goes already.
// `each(held)`: held(compiled id, channel, key) for all of the song's notes that are held.
template <class Each>
void pressHeld(std::span<const NoteSource> notes, host::Event& e, Each&& each) SUPPLE_RT {
    if (!isKeyPressure(e)) return;
    int key = -1;
    each([&](std::int32_t id, int channel, int sounds) SUPPLE_RT {
        if (id < 0 || static_cast<std::size_t>(id) >= notes.size() || channel != (e.midi[0] & 15))
            return;
        const NoteSource& note = notes[static_cast<std::size_t>(id)];
        if (note.origin.addressKey(note.key) == e.key && key != e.midi[1]) key = sounds;
    });
    if (key >= 0) e.midi[1] = static_cast<std::uint8_t>(key);
}

struct HeldVoice {
    std::int32_t noteId = -1;
    std::int16_t port = 0, channel = 0, key = 0;
    bool live = false;
    NoteOrigin origin{};
    bool release = false;
    std::int32_t sourceId = -1;  // compiled id, distinct from the running voice id
};
inline bool matchesVoice(const HeldVoice& voice, std::int16_t port, std::int16_t channel,
                         std::int16_t key, std::int32_t noteId) SUPPLE_RT {
    return (port == -1 || voice.port == port) && (channel == -1 || voice.channel == channel) &&
           (key == -1 || voice.key == key) && (noteId == -1 || voice.noteId == noteId);
}

// Routed notes reach an instrument with compiled ids kRoutedNoteBase + their
// voice slot in the track's MIDI stream (Node::midiHeld), clear of item note
// ids; adoption remaps the slot (carryRackMidi). Their voices are marked with
// kRackNoteOrigin.
inline constexpr std::uint64_t kRackNoteOrigin = UINT64_MAX;
inline constexpr std::int32_t kRoutedNoteBase = 1 << 30;
// Node::midiInstrument for an event the note target does not play (a take
// with its own instrument plays it).
inline constexpr std::int32_t kNotTargetNote = INT32_MIN;

// The FX chain as a MIDI bus (ADR-0068). The bus carries notes by bus id:
// a pre-FX slot (Node::midiHeld), or a note-output stage's busBase + one of
// its kBusVoices voice slots. A stage hears a bus note under the id
// kBusNoteBase + its bus id, its voice marked with kBusNoteOrigin;
// adoption remaps the bus id (carryRackMidi).
inline constexpr std::uint64_t kBusNoteOrigin = UINT64_MAX - 1;
inline constexpr std::int32_t kBusNoteBase = kRoutedNoteBase + (1 << 29);
// Whether someone holds the note down on the track's MIDI device.
inline bool ofDevice(const HeldVoice& voice) SUPPLE_RT {
    return voice.live && voice.origin.item != kRackNoteOrigin &&
           voice.origin.item != kBusNoteOrigin;
}
inline constexpr std::size_t kBusVoices = 256;  // held notes per note-output plug-in
// A note-output plug-in's output sink: the bridge arena's room, so every
// isolation accepts and refuses the same pushes.
inline constexpr std::size_t kBusOutputEvents = 1024;
// The most bus events a note-output stage adds in one block: each output
// event (a note on ending a held note first), and releases of every voice.
inline constexpr std::size_t kBusStageEvents = 2 * kBusOutputEvents + 2 * kBusVoices;
// One held note of a note-output plug-in, by the plug-in's own address.
struct BusVoice {
    bool high = false;
    std::int16_t port = 0, channel = 0, key = 0;
    std::int32_t noteId = -1;
    double velocity = 0;
};
// A bus event and where it came from: part -1 is the pre-FX stream, else the
// ordinal of the note-output stage that sent it. `stages`: the chain hears
// it (not a take's own note or controller).
struct BusEvent {
    host::Event event;
    std::int16_t part = -1;
    bool stages = true;
    bool timeline = false;       // origin captured before a pre-FX slot can be reused
    std::int32_t compiled = -1;  // a pre-FX strike, never a plug-in's output
};
// The post-FX stream's held notes, by bus id (sends restart and carry them).
struct PostVoice {
    bool high = false;
    std::int16_t channel = 0, key = 0;
    std::uint8_t velocity = 96;
};

// One held note of a track's MIDI stream. The input is what it came in as:
// an item note's compiled id, a live key or a routed voice
// (Node::midiInput). An orphan lost its input at adoption (an edited note, a
// changed or removed send): it ends at the next block's start.
struct MidiSlot {
    enum class Kind : std::uint8_t { Timeline, Live, Routed };
    bool high = false, orphan = false;
    Kind kind = Kind::Timeline;
    std::int16_t channel = 0, key = 0;
    std::uint8_t velocity = 96;
    std::uint8_t pressure = 0;  // the key's, since it was struck
    std::int32_t input = -1;
    model::Id route{};  // routed: the route and address its recording is under
    std::int32_t address = -1;
};
struct MidiRoutedInput {
    model::Id route{};
    std::int32_t address = -1;
};

// An instrument's per-strike offsets, already in host parameter units.
// Only compiled note ids index these rows. Live and routed notes play plain.
struct NoteTurns {
    struct Span {
        std::uint32_t first = 0;
        std::uint8_t count = 0;
    };
    struct Amount {
        std::uint32_t param;
        double value;
    };
    std::vector<Span> notes;
    std::vector<Amount> values;
    // A bus id describes a slot. Remember the original onsets separately
    // because that slot can be reused many times within the same block.
    std::vector<std::int32_t> bus;
    std::uint64_t dropped = 0;  // whole strikes refused by the block event limit
    std::span<const Amount> at(std::int32_t source) const SUPPLE_RT {
        const auto i = static_cast<std::size_t>(source);
        if (i >= notes.size()) return {};
        return std::span(values).subspan(notes[i].first, notes[i].count);
    }
};

struct TimedEvent {
    std::int64_t sample;
    host::Event event;
    NoteOrigin origin{};
    std::uint32_t sourceRow = 0;  // one-based original note, or zero for a non-strike
    bool turned = false;
    bool withOnset = false;  // a key's pressure where its note is struck: it comes after that
};

// Ids for the notes of a stream that a rack's Notes module hears. The module outlives the plans and
// knows a held note by its id alone, so a note has the same one in each, whatever an edit changes
// around it. A key's pressure gets that of its note.
class NoteNames {
  public:
    // The stream's events in their order.
    void name(host::Event& e, const NoteOrigin& origin);

  private:
    std::map<std::int32_t, std::int32_t> names_;        // by the compiled id
    std::map<std::pair<int, int>, std::int32_t> last_;  // by channel and written key
    std::set<std::int32_t> taken_;
};

inline void sortEventsByTime(std::vector<host::Event>& events,
                             std::vector<host::Event>* scratch = nullptr) SUPPLE_RT {
    stableTimeSortWithScratch(events, scratch,
                              [](const host::Event& e) noexcept SUPPLE_RT { return e.time; });
}

}  // namespace supple::engine::detail

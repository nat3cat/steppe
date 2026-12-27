// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// One block through a plug-in: its audio, the events in and out, and the transport.
#pragma once

#include <clap/clap.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace supple::host {

// ParamMod: CLAP param_mod, `value` the modulation amount added to the
// parameter in its CLAP value units (a VST3 plug-in ignores it).
// noteId -1 is global. A nonnegative noteId addresses a single voice.
// The other note fields are ignored, including the default key 60.
// NoteExpression: CLAP note_expression for the voices its note address
// (port, channel, key, noteId; -1 wildcards) names: `paramId` carries the
// CLAP expression id (CLAP_NOTE_EXPRESSION_VOLUME .. _PRESSURE) and `value`
// its value in CLAP's units (tuning in semitones, pressure 0..1). A MIDI-only
// CLAP note port and a VST3 plug-in take none.
struct Event {
    enum class Kind : std::uint8_t {
        NoteOn,
        NoteOff,
        NoteChoke,
        Param,
        Midi,
        ParamMod,
        NoteExpression
    };
    Kind kind = Kind::NoteOn;
    std::uint32_t time = 0;  // sample offset within the block
    // notes
    std::int16_t port = 0, channel = 0, key = 60;
    std::int32_t noteId = -1;
    double velocity = 1.0;  // 0..1
    // params
    std::uint32_t paramId = 0;
    double value = 0.0;  // CLAP value or VST3 normalized value
    // MIDI 1.0
    std::uint8_t midi[3] = {0, 0, 0};
};

struct Transport {
    bool playing = true;
    double tempo = 120.0;  // BPM
    double beat = 0.0;     // song position in quarter-note beats at block start
    double barStartBeat = 0.0;
    std::int32_t bar = 0;  // 0-based bar index
    std::uint16_t numerator = 4, denominator = 4;
    double seconds = 0.0;     // song position in seconds at block start
    bool loopActive = false;  // the transport loop (CLAP_TRANSPORT_IS_LOOP_ACTIVE)
    double loopStartBeat = 0.0, loopEndBeat = 0.0, loopStartSeconds = 0.0, loopEndSeconds = 0.0;
};

// An audio port past the main one: a multi-out instrument's "Kick" or
// "Out 3-4" (ADR-0020).
struct AudioPortInfo {
    std::string name;
    std::uint32_t channels = 0;
};

struct ProcessBlock {
    const float* const* inputs = nullptr;  // main input channels (may be null for instruments)
    std::uint32_t inputChannels = 0;
    float* const* outputs = nullptr;  // main output channels
    std::uint32_t outputChannels = 0;
    // The key: the plug-in's sidechain input; null = silence.
    const float* const* sidechain = nullptr;
    std::uint32_t sidechainChannels = 0;
    // The outputs past the main port: every auxiliary output port's channels
    // in declaration order. Null, or fewer channels than the plug-in has: the
    // rest go to scratch.
    float* const* auxOutputs = nullptr;
    std::uint32_t auxOutputChannels = 0;
    std::uint32_t frames = 0;
    std::span<const Event> events;         // sorted by time
    const Transport* transport = nullptr;  // null: no transport info
    std::int64_t steadyTime = -1;          // the place in the song in samples, or -1
    // Of a host that leaves a plug-in out while it has nothing to do (Instance::restsFor()), and
    // only of one, since it takes a look at every sample:
    bool askRest = false;
    // It is told something here that is no event: the song starts, jumps or takes another tempo. Or
    // it asked to be called.
    bool stirred = false;
    std::uint64_t leftOut = 0;  // for how many frames before this block it was not called
};

// Events the plugin emits in process() or params.flush(). Flags retain CLAP's
// event flags; DontRecord forbids automation recording and IsLive identifies
// a live user event. NoteEnd uses the input-note (port, channel, key, noteId)
// address, including -1 wildcards. ParamValue retains its target address too.
// VST3 parameter outputs are normalized, have zero flags and no note address.
//
// Note and MIDI output (ADR-0068; process() only, never params.flush):
// NoteOn, NoteOff and NoteChoke carry the plug-in's output note address
// (port: its output note port or event bus; channel 0..15 and key 0..127, or
// -1 wildcards on an off or a choke) and noteId; on and off carry the velocity
// 0..1 in `value`. Midi carries one MIDI 1.0 short message in `midi` (status
// first, unused data bytes zero) on `port`: CC, pressure, pitch bend, program
// change, a note given as MIDI, system common and real-time. Their times are
// within the block (0..frames-1). midiOutput() tells these four kinds apart.
struct OutputEvent {
    enum class Kind : std::uint8_t {
        ParamValue,
        GestureBegin,
        GestureEnd,
        NoteEnd,
        NoteOn,
        NoteOff,
        NoteChoke,
        Midi
    };
    static constexpr std::uint32_t IsLive = CLAP_EVENT_IS_LIVE, DontRecord = CLAP_EVENT_DONT_RECORD;
    Kind kind = Kind::ParamValue;
    std::uint8_t midi[3] = {0, 0, 0};  // Kind::Midi
    std::uint32_t time = 0;
    std::uint32_t paramId = CLAP_INVALID_ID;
    double value = 0;  // a parameter value, or a note's velocity
    std::int32_t noteId = -1;
    std::uint32_t flags = 0;
    std::int16_t port = -1, channel = -1, key = -1;
    bool midiOutput() const { return kind >= Kind::NoteOn; }
};

// Caller-owned, preallocated sink for output events (the audio thread never
// allocates): events beyond storage.size() are dropped and counted. Each
// process() call sorts the events it appended by time, stably (same-time
// events keep the order the plug-in emitted them in). `unsupported` counts
// note/MIDI output with no OutputEvent form: SysEx, MIDI 2.0 messages and
// note expressions without a MIDI 1.0 equivalent, malformed notes and MIDI.
// `lost`: the block's output never arrived and never will (a bridged block
// that missed its live deadline or was skipped behind one, or a failed
// bridge): process() returned silence and no events, whatever the plug-in
// made of it (ADR-0081).
struct OutputEvents {
    std::span<OutputEvent> storage;
    std::size_t count = 0;
    std::size_t dropped = 0;
    std::size_t unsupported = 0;
    bool lost = false;
    void clear() {
        count = dropped = unsupported = 0;
        lost = false;
    }
};

}  // namespace supple::host

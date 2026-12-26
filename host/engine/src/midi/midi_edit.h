// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// midi.edit's operations on the notes and controllers of one take.
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "commands/grid_args.h"
#include "midi/midi_context.h"
#include "midi/midi_target.h"
#include "midi/midi_words.h"
#include "supple/harmony/harmony.h"
#include "supple/midi/midi.h"

namespace supple::engine::detail {

enum class OpKind : std::uint8_t {
    Add,
    Remove,
    Move,
    Resize,
    Velocity,
    Turn,
    Word,  // replaced by SetTurns before it is applied
    SetTurns,
    Quantize,
    CcSet,
    CcClear,
    PolySet,
    PolyClear,
    TransposeDegrees,
    SnapToScale,
    FitToChord
};

struct CcPoint {
    double beat = 0;
    std::int64_t value = 0;
};

struct MidiOp {
    OpKind op = OpKind::Add;
    std::optional<std::vector<std::int64_t>> notes;  // indices in midi.notes order
    // add
    std::optional<std::int64_t> pitch, velocity, channel;
    std::optional<double> start, length;
    std::optional<std::vector<TurnSetting>> turns;
    // turn: the complete descriptor makes the edit independent of the
    // current plug-in, including during history replay and paste.
    std::optional<midi::Knob> knob;
    std::optional<double> amount, delta;
    std::optional<bool> clear;
    std::optional<std::string> word, fx;
    std::optional<bool> keepOthers;
    std::optional<std::vector<TurnSetting>> settings;
    // move
    std::optional<double> beats;
    std::optional<std::int64_t> semitones;
    // resize: the end by length_delta, or the start by start_delta (the end stays)
    std::optional<double> lengthDelta, startDelta;
    // velocity: set (velocity) or delta
    std::optional<std::int64_t> velocityDelta;
    // quantize
    std::optional<double> grid, strength;
    std::optional<GridFrom> gridFrom;
    std::optional<bool> ends;
    // cc.set / cc.clear and poly_pressure.set / poly_pressure.clear
    std::optional<std::int64_t> number;
    std::optional<std::vector<CcPoint>> points;
    std::optional<double> from, to;
    // transpose_degrees / snap_to_scale / fit_to_chord
    std::optional<std::int64_t> degrees;
    std::optional<harmony::SnapMode> mode;
    std::optional<std::string> key, chord;  // explicit; else read from the context track
};

class NoteEditor {
  public:
    struct Note {
        midi::Note note;
        bool alive = true, touched = false;
    };

    // Refuses a source whose notes lie outside the range an edit can write.
    static Result<NoteEditor> open(const model::Session& s, const MidiTarget& target);

    // Every operation counts the notes as they were before the first. `path` places
    // its errors; after one, the editor is not used again.
    Status apply(const MidiOp& op, const std::string& path);

    // The source's notes, in its order, then the added ones.
    const std::vector<Note>& notes() const { return notes_; }

    struct Edited {
        midi::Sequence sequence;
        std::vector<std::size_t> touched;  // where the notes it changed are in it
        std::size_t merged = 0;            // notes that became identical to another
    };
    Edited finish() &&;

  private:
    NoteEditor(const model::Session& s, const MidiTarget& target);

    Status checkArguments() const;
    Status checkBeats() const;
    Error refuse(const char* code, const std::string& what, const std::string& field,
                 const std::string& hint) const;
    Status checkNote(const midi::Note& note, const char* field) const;
    // The notes the operation names; with `allWhenAbsent`, all when it names none.
    Result<std::vector<Note*>> selection(bool allWhenAbsent = false);
    // Reads as `turns` or `settings`: one amount for each knob.
    Result<std::vector<midi::Turn>> readTurns(const std::vector<TurnSetting>& in,
                                              const char* field) const;
    Status setTurn(midi::Note& note, const midi::Turn& turn, bool delta,
                   const std::string& field) const;

    Status add();
    Status remove();
    Status move();
    Status resize();
    Status velocity();
    Status turn();
    Status setTurns();
    Status quantize();
    Status quantizeNote(midi::Note& note) const;
    Status repitch();
    Status checkRepitch() const;
    // A key's pressure goes with its note where an operation moves that. Before anything else
    // that reads or writes pressures.
    void carryPressures();
    Status setLane();
    Status clearLane();
    Status checkPressure() const;

    // The key or the chord the note is in, as the operations before left it: a clip's
    // and a following take's own context, else the project's where the note sounds.
    Result<NoteContext> contextOf(const midi::Note& note, bool key, bool chord) const;

    // Beats checked by checkBeats(), so these stay far inside 64 bits.
    std::int64_t ticksIn(double beats) const { return std::llround(target_.frame.ticksIn(beats)); }
    std::int64_t tickAt(double beat) const { return std::llround(target_.frame.tickAt(beat)); }

    const model::Session& s_;
    MidiTarget target_;
    midi::Sequence sequence_;  // its controllers are edited in place
    std::vector<Note> notes_;
    // Where each note was when the pressures in sequence_ were last moved with it.
    struct Place {
        std::int64_t start, end;
        std::uint8_t pitch;
    };
    static Place placeOf(const midi::Note& n) { return {n.start, n.start + n.length, n.pitch}; }
    std::vector<Place> places_;
    bool moved_ = false;  // some note has moved since then
    std::size_t original_;
    std::int64_t minLength_;
    const MidiOp* op_ = nullptr;  // the operation being applied
    std::string path_;
};

}  // namespace supple::engine::detail

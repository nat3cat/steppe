// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "midi/midi_edit.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <map>
#include <set>
#include <tuple>

#include "commands/command_helpers.h"
#include "supple/model/struck_keys.h"

namespace supple::engine::detail {
namespace {
// The ticks an edit takes and writes. Sums of a few of them fit in 64 bits.
constexpr std::int64_t kTickLimit = std::int64_t{1} << 56;

bool inRange(double ticks) {
    return std::isfinite(ticks) && std::abs(ticks) <= static_cast<double>(kTickLimit);
}
bool inRange(const midi::Note& n) {
    return n.start >= 0 && n.start <= kTickLimit && n.length >= 0 && n.length <= kTickLimit;
}
}  // namespace

NoteEditor::NoteEditor(const model::Session& s, const MidiTarget& target)
    : s_(s),
      target_(target),
      sequence_(target.midi->sequence),
      original_(sequence_.notes.size()),
      minLength_(std::max<std::int64_t>(1, sequence_.ppq / 64)) {
    notes_.reserve(original_);
    for (const midi::Note& n : sequence_.notes) {
        notes_.push_back({n});
        places_.push_back(placeOf(n));
    }
}

Result<NoteEditor> NoteEditor::open(const model::Session& s, const MidiTarget& target) {
    for (const midi::Note& n : target.midi->sequence.notes)
        if (!inRange(n))
            return Error("midi.range", "source notes exceed the MIDI tick range", "/item",
                         "shorten the MIDI source");
    return NoteEditor(s, target);
}

Error NoteEditor::refuse(const char* code, const std::string& what, const std::string& field,
                         const std::string& hint) const {
    return Error(code, what, field.empty() ? path_ : path_ + "/" + field, hint);
}

Status NoteEditor::apply(const MidiOp& op, const std::string& path) {
    op_ = &op;
    path_ = path;
    SUPPLE_TRY(checkBeats());
    SUPPLE_TRY(checkArguments());
    switch (op.op) {
        case OpKind::Add:
            return add();
        case OpKind::Remove:
            return remove();
        case OpKind::Move:
            return move();
        case OpKind::Resize:
            return resize();
        case OpKind::Velocity:
            return velocity();
        case OpKind::Turn:
            return turn();
        case OpKind::Word:
            return refuse("midi.word", "unresolved word", "", "check the instrument");
        case OpKind::SetTurns:
            return setTurns();
        case OpKind::Quantize:
            return quantize();
        case OpKind::TransposeDegrees:
        case OpKind::SnapToScale:
        case OpKind::FitToChord:
            return repitch();
        case OpKind::CcSet:
        case OpKind::PolySet:
            return setLane();
        case OpKind::CcClear:
        case OpKind::PolyClear:
            return clearLane();
    }
    return {};
}

NoteEditor::Edited NoteEditor::finish() && {
    carryPressures();
    Edited out;
    midi::Sequence& seq = out.sequence = std::move(sequence_);
    seq.notes.clear();
    std::vector<midi::Note> touched;
    for (const Note& n : notes_) {
        if (!n.alive) continue;
        seq.notes.push_back(n.note);
        if (n.touched) touched.push_back(n.note);
        seq.length = std::max(seq.length, n.note.start + n.note.length);
    }
    const auto count = seq.notes.size();
    seq.canonicalize();
    out.merged = count - seq.notes.size();
    std::set<std::size_t> places;
    for (const midi::Note& n : touched) {
        const auto it = std::lower_bound(seq.notes.begin(), seq.notes.end(), n, midi::NoteLess{});
        if (it != seq.notes.end() && *it == n)
            places.insert(static_cast<std::size_t>(it - seq.notes.begin()));
    }
    out.touched.assign(places.begin(), places.end());
    return out;
}

// --- arguments -----------------------------------------------------------------------

Status NoteEditor::checkBeats() const {
    const MidiFrame& f = target_.frame;
    const auto out = [&](const char* field) {
        return refuse("midi.range", "number exceeds the finite MIDI tick range", field,
                      "use a smaller finite number");
    };
    for (const auto& [field, beat] :
         {std::pair{"start", op_->start}, {"from", op_->from}, {"to", op_->to}})
        if (beat && !inRange(f.tickAt(*beat))) return out(field);
    for (const auto& [field, beats] : {std::pair{"length", op_->length},
                                       {"beats", op_->beats},
                                       {"start_delta", op_->startDelta},
                                       {"length_delta", op_->lengthDelta},
                                       {"grid", op_->grid},
                                       {"strength", op_->strength}})
        if (beats && !inRange(f.ticksIn(*beats))) return out(field);
    if (op_->points)
        for (const CcPoint& point : *op_->points)
            if (!inRange(f.tickAt(point.beat))) return out("points");
    return {};
}

Status NoteEditor::checkArguments() const {
    const MidiOp& op = *op_;
    if (op.grid && *op.grid < 1e-9)
        return refuse("midi.range", "grid is too small", "grid", "use at least 1e-9 beats");
    if ((op.semitones && std::abs(*op.semitones) > 127) ||
        (op.velocityDelta && std::abs(*op.velocityDelta) > 127))
        return refuse("midi.range", "pitch/velocity delta exceeds -127..127", "",
                      "use a delta within the MIDI range");
    if (op.word || op.fx || op.keepOthers)
        return refuse("midi.word", "word, fx and keep_others belong to op word", "",
                      "use a separate word operation");
    if (op.settings && op.op != OpKind::SetTurns)
        return refuse("midi.turn", "settings belongs to set_turns", "settings",
                      "use a separate set_turns operation");
    if (op.turns && op.op != OpKind::Add)
        return refuse("midi.turn", "turns belongs to add", "turns",
                      "use op turn to change a knob on existing notes");
    if (op.op != OpKind::Turn && (op.knob || op.amount || op.delta || op.clear))
        return refuse("midi.turn", "these knob arguments belong to op turn", "",
                      "use a separate turn operation, or turns on add");
    return {};
}

Status NoteEditor::checkNote(const midi::Note& note, const char* field) const {
    if (inRange(note)) return {};
    return refuse("midi.range", "resulting note exceeds the MIDI tick range", field,
                  "shorten the note length or reduce its start position or delta");
}

Result<std::vector<NoteEditor::Note*>> NoteEditor::selection(bool allWhenAbsent) {
    std::vector<Note*> out;
    if (!op_->notes) {
        if (!allWhenAbsent)
            return refuse("midi.no_notes", "say which notes", "notes", "indices from midi.notes");
        for (std::size_t i = 0; i < original_; ++i)
            if (notes_[i].alive) out.push_back(&notes_[i]);
        return out;
    }
    std::set<std::int64_t> seen;
    for (const std::int64_t i : *op_->notes) {
        if (i < 0 || static_cast<std::size_t>(i) >= original_)
            return refuse("midi.note_index", "no note " + std::to_string(i), "notes",
                          "indices are positions in midi.notes' list, 0 to " +
                              std::to_string(original_ == 0 ? 0 : original_ - 1));
        Note& note = notes_[static_cast<std::size_t>(i)];
        if (note.alive && seen.insert(i).second) out.push_back(&note);
    }
    return out;
}

// --- notes ---------------------------------------------------------------------------

Status NoteEditor::add() {
    const MidiOp& op = *op_;
    if (!op.pitch || !op.start || !op.length)
        return refuse("midi.add_args", "add needs pitch, start and length", "",
                      R"({"op":"add","pitch":60,"start":0,"length":1})");
    midi::Note n;
    n.pitch = static_cast<std::uint8_t>(*op.pitch);
    n.start = tickAt(*op.start);
    n.length = std::max(minLength_, ticksIn(*op.length));
    n.velocity = static_cast<std::uint8_t>(op.velocity.value_or(96));
    n.channel = static_cast<std::uint8_t>(op.channel.value_or(1) - 1);
    if (n.start < 0)
        return refuse(
            "midi.before_source", "the note starts before the item's MIDI", "start",
            "start at " + std::to_string(roundBeats(target_.frame.beatOf(0))) + " or later");
    if (op.turns) {
        auto turns = readTurns(*op.turns, "turns");
        if (!turns) return std::move(turns).error();
        for (const midi::Turn& t : *turns) SUPPLE_TRY(setTurn(n, t, false, "turns"));
    }
    places_.push_back(placeOf(n));
    notes_.push_back({std::move(n), true, true});
    return {};
}

Status NoteEditor::remove() {
    auto selected = selection();
    if (!selected) return std::move(selected).error();
    for (Note* n : *selected) n->alive = false;
    return {};
}

Status NoteEditor::move() {
    auto selected = selection();
    if (!selected) return std::move(selected).error();
    const std::int64_t ticks = ticksIn(op_->beats.value_or(0));
    const std::int64_t semitones = op_->semitones.value_or(0);
    for (Note* n : *selected) {
        midi::Note& note = n->note;
        if (note.start + ticks < 0)
            return refuse("midi.before_source", "a note would start before the item's MIDI",
                          "beats", "use a smaller negative beats delta or move the note later");
        if (note.pitch + semitones < 0 || note.pitch + semitones > 127)
            return refuse("midi.pitch_range", "a note would leave the MIDI range 0-127",
                          "semitones", "reduce semitones so every selected pitch remains 0..127");
        note.start += ticks;
        note.pitch = static_cast<std::uint8_t>(note.pitch + semitones);
        SUPPLE_TRY(checkNote(note, "beats"));
        n->touched = moved_ = true;
    }
    return {};
}

Status NoteEditor::resize() {
    auto selected = selection();
    if (!selected) return std::move(selected).error();
    carryPressures();
    for (Note* n : *selected) {
        midi::Note& note = n->note;
        if (op_->startDelta) {
            const std::int64_t end = note.start + note.length;
            note.start = std::clamp<std::int64_t>(note.start + ticksIn(*op_->startDelta), 0,
                                                  std::max<std::int64_t>(0, end - minLength_));
            note.length = end - note.start;
        }
        if (op_->lengthDelta)
            note.length = std::max(minLength_, note.length + ticksIn(*op_->lengthDelta));
        if (op_->length) note.length = std::max(minLength_, ticksIn(*op_->length));
        SUPPLE_TRY(checkNote(note, "length"));
        n->touched = true;
        // An edge moves, not what the finger did.
        places_[static_cast<std::size_t>(n - notes_.data())] = placeOf(note);
    }
    return {};
}

Status NoteEditor::velocity() {
    auto selected = selection();
    if (!selected) return std::move(selected).error();
    for (Note* n : *selected) {
        const std::int64_t v =
            op_->velocity.value_or(n->note.velocity) + op_->velocityDelta.value_or(0);
        n->note.velocity = static_cast<std::uint8_t>(std::clamp<std::int64_t>(v, 1, 127));
        n->touched = true;
    }
    return {};
}

Status NoteEditor::quantize() {
    if (!op_->grid)
        return refuse("midi.grid", "quantize needs a grid in beats", "grid",
                      "0.25 for sixteenths, 0.5 for eighths, 1/3 for triplet quarters");
    auto selected = selection(true);
    if (!selected) return std::move(selected).error();
    for (Note* n : *selected) {
        SUPPLE_TRY(quantizeNote(n->note));
        n->touched = moved_ = true;
    }
    return {};
}

Status NoteEditor::quantizeNote(midi::Note& note) const {
    const MidiFrame& f = target_.frame;
    const double grid = *op_->grid;
    const double strength = std::clamp(op_->strength.value_or(1.0), 0.0, 1.0);
    // The project's grid: project beats snap, not item beats, at the note's place in
    // the roll (a looped item's roll wraps start_offset: the frame's shift).
    const bool fromSong = op_->gridFrom.value_or(GridFrom::Song) == GridFrom::Song;
    const time::BarGrid bars(*s_.timeMap, grid);
    const auto snapped = [&](std::int64_t tick) {
        const double beat = f.beatOf(tick);
        const double project = f.itemPosition + beat + f.shift;
        const double line =
            fromSong ? std::round(project / grid) * grid : bars.nearestLine(project);
        return tickAt(beat + (line - project) * strength);
    };
    const std::int64_t start = std::max<std::int64_t>(0, snapped(note.start));
    if (op_->ends.value_or(false)) note.length = snapped(note.start + note.length) - start;
    if (note.length < minLength_) note.length = std::max(minLength_, ticksIn(grid));
    note.start = start;
    return checkNote(note, "grid");
}

// --- knob turns ----------------------------------------------------------------------

Result<std::vector<midi::Turn>> NoteEditor::readTurns(const std::vector<TurnSetting>& in,
                                                      const char* field) const {
    std::set<std::string> seen;
    std::vector<midi::Turn> turns;
    for (const TurnSetting& t : in) {
        if (!seen.insert(t.knob.key).second)
            return refuse("midi.turn", std::string("duplicate knob in ") + field, field,
                          "give one amount for each knob");
        turns.push_back({std::make_shared<const midi::Knob>(t.knob), t.amount});
    }
    return turns;
}

// Notes keep a knob's identity even on tracks where it cannot play. An edit must
// never silently reconnect a same-key knob with a new meaning.
Status NoteEditor::setTurn(midi::Note& note, const midi::Turn& turn, bool delta,
                           const std::string& field) const {
    auto& turns = note.turns;
    const midi::Knob& knob = *turn.knob;
    const auto it =
        std::lower_bound(turns.begin(), turns.end(), knob.key,
                         [](const auto& t, const auto& key) { return t.knob->key < key; });
    const bool exists = it != turns.end() && it->knob->key == knob.key;
    if (exists && *it->knob != knob)
        return refuse("midi.turn", "a note already turns a different knob with this key", field,
                      "clear the old turn first using its knob from midi.notes");
    const double range = knob.maximum - knob.minimum;
    double amount = turn.amount;
    if (!std::isfinite(amount) || (!delta && std::abs(amount) > range))
        return refuse("midi.turn", "the amount exceeds the knob's full range", field,
                      "give a signed offset up to max minus min, or zero to clear it");
    if (delta) {
        const double prior = exists ? it->amount : 0.;
        const double sum = prior + amount;
        // Decimal nudges back to centre (.1 + .2 - .3) should clear the turn. Scale the
        // tolerance to the operands, preserving small offsets.
        const auto roundoff = 4 * std::numeric_limits<double>::epsilon() *
                              std::max(std::abs(prior), std::abs(amount));
        amount = std::abs(sum) <= roundoff ? 0 : std::clamp(sum, -range, range);
    }
    if (amount == 0) {
        if (exists) turns.erase(it);
    } else if (exists) {
        it->amount = amount;
    } else {
        if (turns.size() >= midi::kMaxTurns)
            return refuse("midi.turn", "a note can turn at most eight knobs", field,
                          "clear an existing turn before adding one");
        turns.insert(it, midi::Turn{turn.knob, amount});
    }
    return {};
}

Status NoteEditor::turn() {
    const MidiOp& op = *op_;
    const bool clear = op.clear.value_or(false);
    if (int(clear) + int(op.amount.has_value()) + int(op.delta.has_value()) != 1 ||
        (!clear && !op.knob))
        return refuse("midi.turn", "supply a knob and one of amount, delta or clear", "",
                      "copy the knob from midi.notes with knobs=true, or use clear=true alone for "
                      "all knobs");
    auto selected = selection();
    if (!selected) return std::move(selected).error();
    midi::Turn turn;
    if (op.knob) turn.knob = std::make_shared<const midi::Knob>(*op.knob);
    turn.amount = op.amount.value_or(op.delta.value_or(0.));
    for (Note* n : *selected) {
        if (turn.knob)
            SUPPLE_TRY(setTurn(n->note, turn, op.delta.has_value(), ""));
        else
            n->note.turns.clear();
        n->touched = true;
    }
    return {};
}

Status NoteEditor::setTurns() {
    if (!op_->settings)
        return refuse("midi.turn", "set_turns needs settings", "settings",
                      "supply [{knob,amount}] or use op word");
    auto selected = selection();
    if (!selected) return std::move(selected).error();
    auto settings = readTurns(*op_->settings, "settings");
    if (!settings) return std::move(settings).error();
    // Clear the previous word's unused knobs before filling the eight available
    // places, even if every place was occupied.
    std::ranges::stable_partition(*settings, [](const auto& t) { return t.amount == 0; });
    for (Note* n : *selected) {
        for (const midi::Turn& t : *settings) SUPPLE_TRY(setTurn(n->note, t, false, ""));
        n->touched = true;
    }
    return {};
}

// --- pitch by key and chord ----------------------------------------------------------

Status NoteEditor::checkRepitch() const {
    const MidiOp& op = *op_;
    const bool transpose = op.op == OpKind::TransposeDegrees, fit = op.op == OpKind::FitToChord;
    if (transpose && !op.degrees)
        return refuse("midi.degrees", "transpose_degrees needs degrees", "degrees",
                      R"({"op":"transpose_degrees","notes":[0,1],"degrees":2})");
    if (!fit && op.chord)
        return refuse("midi.args", "chord is not used by this op", "chord",
                      "only fit_to_chord takes a chord");
    if (fit && (op.key || op.mode || op.degrees))
        return refuse("midi.args", "fit_to_chord takes only notes? and chord?", "",
                      "remove key, mode and degrees");
    if (!transpose && op.degrees)
        return refuse("midi.args", "degrees is only for transpose_degrees", "degrees",
                      "remove degrees");
    if (op.mode && op.op != OpKind::SnapToScale)
        return refuse("midi.args", "mode is only for snap_to_scale", "mode", "remove mode");
    return {};
}

Result<NoteContext> NoteEditor::contextOf(const midi::Note& note, bool key, bool chord) const {
    const std::string at = path_ + "/notes";
    if (target_.frame.clip) {
        const model::Clip& clip = *s_.clips.find(target_.item);
        return clipNoteContext(s_, clip, *s_.takes.find(target_.take),
                               static_cast<int>(target_.frame.ppq), note.start, key, chord, at);
    }
    if (followingTake(s_, target_.item))
        return takeNoteContext(s_, target_.item, note.start, key, chord, at);
    return noteContext(s_, target_.source, note.start,
                       target_.frame.itemPosition + target_.frame.beatOf(note.start), key, chord,
                       at);
}

Status NoteEditor::repitch() {
    SUPPLE_TRY(checkRepitch());
    const bool transpose = op_->op == OpKind::TransposeDegrees, fit = op_->op == OpKind::FitToChord;
    NoteContext given;
    if (op_->key) {
        auto key = parseKeyText(*op_->key, path_ + "/key");
        if (!key) return std::move(key).error();
        given.key = *key;
    }
    if (op_->chord) {
        auto chord = harmony::parseChord(*op_->chord);
        if (!chord) {
            Error error = std::move(chord).error();
            error.path = path_ + "/chord";
            return error;
        }
        given.chord = *chord;
    }
    auto selected = selection(!transpose);
    if (!selected) return std::move(selected).error();
    const auto snap = op_->mode.value_or(harmony::SnapMode::Nearest);
    for (Note* n : *selected) {
        NoteContext in = given;
        if (fit ? !given.chord : !given.key) {
            auto read = contextOf(n->note, !fit, fit);
            if (!read) return std::move(read).error();
            in = *read;
        }
        const int was = n->note.pitch;
        const std::optional<int> pitch =
            transpose ? harmony::transposeDegrees(was, *in.key, static_cast<int>(*op_->degrees))
                      : harmony::snapToPitchClasses(was,
                                                    fit ? harmony::chordPitchClasses(*in.chord)
                                                        : harmony::keyPitchClasses(*in.key),
                                                    fit ? harmony::SnapMode::Nearest : snap);
        if (!pitch)
            return refuse("midi.pitch_range",
                          "a note would leave the MIDI range 0-127 or has no such pitch in that "
                          "direction",
                          "notes",
                          transpose ? "use fewer degrees, or leave the highest and lowest notes "
                                      "out of notes"
                                    : "leave the note out of notes, or snap in another mode");
        if (*pitch == was) continue;
        n->note.pitch = static_cast<std::uint8_t>(*pitch);
        n->touched = moved_ = true;
    }
    return {};
}

// --- controllers ---------------------------------------------------------------------

void NoteEditor::carryPressures() {
    if (!moved_) return;
    moved_ = false;
    auto& controls = sequence_.controls;
    model::StruckKeys struck(controls);
    if (struck) {
        for (std::size_t i = 0; i < notes_.size(); ++i)
            struck.add(notes_[i].note.channel, places_[i].pitch,
                       static_cast<double>(places_[i].start), i);
        std::vector<midi::Control> carried;
        std::set<std::tuple<std::int64_t, int, int>> taken;
        std::erase_if(controls, [&](const midi::Control& c) {
            if (c.kind != midi::ControlKind::PolyPressure) return false;
            const auto i = struck.at(c.channel, c.number, static_cast<double>(c.tick));
            if (!i || !notes_[*i].alive || c.tick > places_[*i].end) return false;
            const midi::Note& note = notes_[*i].note;
            const std::int64_t tick = c.tick + note.start - places_[*i].start;
            if (tick == c.tick && note.pitch == c.number) return false;
            carried.push_back({tick, c.kind, c.channel, note.pitch, c.value});
            taken.emplace(tick, c.channel, note.pitch);
            return true;
        });
        std::erase_if(controls, [&](const midi::Control& c) {
            return c.kind == midi::ControlKind::PolyPressure &&
                   taken.contains({c.tick, c.channel, c.number});
        });
        controls.insert(controls.end(), carried.begin(), carried.end());
    }
    for (std::size_t i = 0; i < notes_.size(); ++i) places_[i] = placeOf(notes_[i].note);
}

namespace {
// The controllers an operation addresses. cc.clear without a channel spans all
// of them; finger pressure is always one key on one channel.
struct Lane {
    midi::ControlKind kind;
    std::uint8_t number, channel;
    bool everyChannel;
    bool holds(const midi::Control& c) const {
        return c.kind == kind && c.number == number && (everyChannel || c.channel == channel);
    }
};
Lane laneOf(const MidiOp& op) {
    const bool pressure = op.op == OpKind::PolySet || op.op == OpKind::PolyClear;
    return {pressure ? midi::ControlKind::PolyPressure : midi::ControlKind::CC,
            static_cast<std::uint8_t>(pressure ? *op.pitch : *op.number),
            static_cast<std::uint8_t>(op.channel.value_or(1) - 1),
            op.op == OpKind::CcClear && !op.channel};
}
}  // namespace

Status NoteEditor::setLane() {
    carryPressures();
    const MidiOp& op = *op_;
    if (op.op == OpKind::PolySet) {
        SUPPLE_TRY(checkPressure());
        if (!op.points)
            return refuse(
                "midi.pressure_args", "poly_pressure.set needs points", "points",
                R"({"op":"poly_pressure.set","pitch":62,"points":[{"beat":1,"value":90}]})");
    } else if (!op.number || !op.points) {
        return refuse("midi.cc_args", "cc.set needs number and points", "",
                      R"({"op":"cc.set","number":1,"points":[{"beat":0,"value":64}]})");
    }
    // A hand-drawn curve can have thousands of points. Round before resolving
    // collisions, then visit the old lane only once.
    std::map<std::int64_t, std::int32_t> points;
    for (const CcPoint& p : *op.points) {
        const std::int64_t tick = tickAt(p.beat);
        if (tick < 0)
            return refuse("midi.before_source", "a point is before the item's MIDI", "",
                          "move the point to or after the take start_offset");
        points[tick] = static_cast<std::int32_t>(p.value);
    }
    const Lane lane = laneOf(op);
    std::erase_if(sequence_.controls,
                  [&](const midi::Control& c) { return lane.holds(c) && points.contains(c.tick); });
    for (const auto& [tick, value] : points)
        sequence_.controls.push_back({tick, lane.kind, lane.channel, lane.number, value});
    return {};
}

Status NoteEditor::clearLane() {
    carryPressures();
    const MidiOp& op = *op_;
    if (op.op == OpKind::PolyClear)
        SUPPLE_TRY(checkPressure());
    else if (!op.number)
        return refuse("midi.cc_args", "cc.clear needs number", "number",
                      "provide number as the MIDI CC number from 0 to 127");
    const Lane lane = laneOf(op);
    const auto from = op.from ? tickAt(*op.from) : std::numeric_limits<std::int64_t>::min();
    const auto to = op.to ? tickAt(*op.to) : std::numeric_limits<std::int64_t>::max();
    std::erase_if(sequence_.controls, [&](const midi::Control& c) {
        return lane.holds(c) && c.tick >= from && c.tick < to;
    });
    return {};
}

Status NoteEditor::checkPressure() const {
    const MidiOp& op = *op_;
    if (!op.pitch)
        return refuse("midi.pressure_args", "finger pressure needs a MIDI key", "pitch",
                      "give pitch from 0 to 127 and optionally channel from 1 to 16");
    if (op.number || op.notes ||
        (op.op == OpKind::PolySet ? op.from || op.to : op.points.has_value()))
        return refuse("midi.pressure_args", "finger pressure addresses a key and channel", "",
                      "give pitch and optional channel with points to set or a from/to range to "
                      "clear");
    return {};
}

}  // namespace supple::engine::detail

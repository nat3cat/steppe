// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Note-level MIDI editing (the piano roll's commands, and an agent's when
// notation is the wrong tool): midi.notes reads an item's notes and CCs in
// beats from the item's start, midi.edit applies ordered operations to them.
#include <algorithm>
#include <map>

#include "commands/command_helpers.h"
#include "commands/owner_args.h"
#include "midi/midi_edit.h"
#include "midi/midi_preview.h"
#include "midi/midi_target.h"
#include "midi/midi_words.h"
#include "music/music_midi.h"
#include "supple/model/follow.h"
#include "supple/model/schemas.h"
#include "supple/model/source_mapping.h"

namespace supple::engine {
namespace {

using namespace detail;

struct WordsArgs {
    std::string item;
    std::optional<std::string> fx;
};
struct NotesArgs {
    std::string item;
    bool sounding = false;  // also each note's sounding pitch (a following take's)
    bool knobs = false;
    bool polyPressure = false;
};

struct EditArgs {
    std::string item;
    std::vector<MidiOp> ops;
};

json::Value noteJson(const midi::Note& n, const MidiFrame& f) {
    auto v =
        json::Value::object({{"pitch", static_cast<std::int64_t>(n.pitch)},
                             {"start", roundBeats(f.beatOf(n.start))},
                             {"length", roundBeats(static_cast<double>(n.length) / f.ppq / f.rate)},
                             {"velocity", static_cast<std::int64_t>(n.velocity)}});
    if (n.channel) v["channel"] = static_cast<std::int64_t>(n.channel) + 1;
    if (!n.turns.empty()) {
        auto turns = json::Value::array();
        for (const auto& t : n.turns)
            turns.push_back(
                json::Value::object({{"knob", model::toJson(*t.knob)}, {"amount", t.amount}}));
        v["turns"] = std::move(turns);
    }
    return v;
}

json::Value describe(const model::Session& s, const MidiTarget& t, const NotesArgs& args) {
    const midi::Sequence& seq = t.midi->sequence;
    auto out =
        json::Value::object({{"item", t.item.str()}, {"ppq", static_cast<std::int64_t>(seq.ppq)}});
    if (const model::Clip* clip = s.clips.find(t.item)) {
        out["length"] = roundBeats(clip->length);  // a clip has no position
    } else {
        out["length"] = roundBeats(model::itemLengthBeats(s, *s.items.find(t.item)));
        out["position"] = roundBeats(t.frame.itemPosition);
    }
    if (t.midi->pooled) out["pooled"] = true;
    json::Value notes = json::Value::array();
    for (const midi::Note& n : seq.notes) notes.push_back(noteJson(n, t.frame));
    if (args.sounding) {
        // Each note's pitch as it sounds (its first whole pass; as written when the take does
        // not follow or the note is never heard): `sounds`, beside the written `pitch`.
        const model::Item* item = s.items.find(t.item);
        const auto heard = item ? model::soundingNotes(s, t.item, -1e18, 1e18)
                                : std::vector<model::SoundingNote>{};
        std::vector<std::int64_t> sounded;
        for (const auto& h : heard) sounded.push_back(h.channel == 9 ? h.written : h.sounds.pitch);
        const model::LeadPitches lead = model::leadPitches(
            heard, sounded, item ? model::itemSpan(s, *item).startBeat : 0.0, seq.notes.size());
        for (std::size_t i = 0; i < seq.notes.size() && i < lead.keep.size(); ++i)
            notes.asArray()[i]["sounds"] =
                lead.keep[i] ? *lead.keep[i] : static_cast<std::int64_t>(seq.notes[i].pitch);
        if (!lead.alike) out["differs_by_pass"] = true;
    }
    out["notes"] = std::move(notes);
    json::Value ccs = json::Value::array(), pressure = json::Value::array();
    std::int64_t pressureCount = 0;
    for (const midi::Control& c : seq.controls) {
        const bool poly = c.kind == midi::ControlKind::PolyPressure;
        if (poly) {
            ++pressureCount;
            if (!args.polyPressure) continue;
        } else if (c.kind != midi::ControlKind::CC)
            continue;
        auto v =
            json::Value::object({{poly ? "pitch" : "number", static_cast<std::int64_t>(c.number)},
                                 {"beat", roundBeats(t.frame.beatOf(c.tick))},
                                 {"value", static_cast<std::int64_t>(c.value)}});
        if (c.channel) v["channel"] = static_cast<std::int64_t>(c.channel) + 1;
        (poly ? pressure : ccs).push_back(std::move(v));
    }
    out["cc"] = std::move(ccs);
    if (pressureCount) out["poly_pressure_count"] = pressureCount;
    if (args.polyPressure) out["poly_pressure"] = std::move(pressure);
    return out;
}

// Resolve live names only for an explicit edit. The log contains the
// amounts and exact knob descriptors in one operation per selection.
// Replaying an edit cannot consult a new player, a library or a Lua program.
Status spellWords(EditArgs& edit, EngineApp& app, const model::Session& s, const MidiTarget& t) {
    if (app.history().replaying())
        return Error("midi.word", "the recorded word has no knob settings", "/ops",
                     "repeat this edit with the original instrument");
    const auto players = detail::turnPlayers(app, s, t.item, t.take);
    std::map<std::string, detail::NoteWords> vocabularies;
    for (std::size_t i = 0; i < edit.ops.size(); ++i) {
        auto& op = edit.ops[i];
        if (op.op != OpKind::Word) continue;
        const auto here = "/ops/" + std::to_string(i);
        if (!op.word || op.settings)
            return Error("midi.word", "choose one word for the selected notes", here + "/word",
                         "use a name from midi.words");
        const auto fx =
            op.fx.value_or(players.layers.empty() ? "" : players.layers.front().fx.str());
        auto found = vocabularies.find(fx);
        if (found == vocabularies.end()) {
            auto words = detail::noteWords(app, s, players, fx);
            if (!words) return Error(words.error()).at(here + words.error().path);
            found = vocabularies.emplace(fx, std::move(*words)).first;
        }
        auto settings = found->second.spell(*op.word, op.keepOthers.value_or(false));
        if (!settings) return Error(settings.error()).at(here + "/word");
        op.op = OpKind::SetTurns;
        op.settings = std::move(*settings);
        op.word.reset();
        op.keepOthers.reset();
        op.fx.reset();
    }
    return {};
}

Error wordMerge(const std::string& path) {
    return Error("midi.word_merge", "this change would merge identical notes", path,
                 "keep a different length, touch or turn on each strike, or edit individual knobs "
                 "to merge them");
}

}  // namespace

Result<detail::MidiSelection> detail::midiSelection(EngineApp& app, const model::Session& s,
                                                    const MidiPreviewArgs& args) {
    auto t = midiTarget(s, args.item);
    if (!t) return t.error();
    const auto track = t->frame.clip ? s.clips.find(t->item)->track : s.items.find(t->item)->track;
    MidiSelection out{t->item, t->take, track, t->midi->sequence};
    auto& seq = out.sequence;
    out.origin = t->frame.itemPosition + t->frame.shift;
    if (t->frame.clip) {
        const auto& loop = s.clips.find(t->item)->loop;
        if (loop.on && loop.length > 0) out.origin -= loop.start;
    } else if (s.items.find(t->item)->loop) {
        const model::SourceBeatMapping mapping{t->frame.offset, t->frame.rate,
                                               static_cast<double>(seq.length) / t->frame.ppq};
        out.period = mapping.period();
        out.origin -= mapping.shownPass(true) * out.period;
    }
    // A trial uses the same edit interpreter as the final command, including
    // offsets on notes which are silent on the player that defines the word.
    MidiOp op;
    op.op = OpKind::SetTurns;
    op.notes = args.notes;
    op.settings.emplace();
    if (args.word) {
        const auto players = turnPlayers(app, s, t->item, t->take);
        auto words = noteWords(app, s, players, args.fx.value_or(""));
        if (!words) return words.error();
        auto settings = words->spell(*args.word, args.keepOthers);
        if (!settings) return settings.error();
        op.settings = std::move(*settings);
    } else if (args.fx || args.keepOthers)
        return Error("midi.word", "fx and keep_others apply to a word",
                     args.fx ? "/fx" : "/keep_others",
                     "choose a word from midi.words or omit these fields to hear the selection");
    auto editor = NoteEditor::open(s, *t);
    if (!editor) return std::move(editor).error();
    if (Status applied = editor->apply(op, ""); !applied) {
        Error error = std::move(applied).error();
        error.path = error.code == "midi.note_index" ? "/notes" : "/word";
        return error;
    }
    std::vector<midi::Note> selected;
    const auto& notes = editor->notes();
    for (std::size_t i = 0; i < notes.size(); ++i) {
        if (!notes[i].touched) continue;
        if (seq.notes[i] != notes[i].note) {
            ++out.changed;
            seq.notes[i] = notes[i].note;
        }
        selected.push_back(notes[i].note);
    }
    if (out.changed) {
        seq.canonicalize();
        if (notes.size() != seq.notes.size()) return wordMerge("/word");
    }
    seq.notes = std::move(selected);
    seq.canonicalize();
    return out;
}

namespace {

Result<json::Value> midiNotes(const NotesArgs& a, Context& ctx) {
    const model::Session s = ctx.service<EngineApp>().view();
    auto t = midiTarget(s, a.item);
    if (!t) return std::move(t).error();
    if (a.sounding && s.clips.find(t->item))
        return Error("midi.sounding_clip",
                     a.item +
                         " is a clip: what it sounds as depends on where it is "
                         "launched",
                     "/sounding",
                     "launch.state says how a launched clip follows; lay it on the "
                     "timeline (item.add {clip}) to read what sounds");
    auto out = describe(s, *t, a);
    if (a.knobs) detail::describeKnobs(ctx.service<EngineApp>(), s, t->item, t->take, out);
    return out;
}

void addMidiNotes(cmd::Registry& registry) {
    Command<NotesArgs, json::Value> c("midi.notes", Kind::Query);
    c.summary = "List MIDI notes, CCs and optional finger pressure in item or clip beats.";
    c.description =
        "Notes are in a fixed order (by start, then pitch); midi.edit refers to them by their "
        "position in this list. start/length/beat are in beats from the item's start; channel "
        "is 1-16 (omitted for 1). pooled: other items share this MIDI, and edits change them "
        "too. poly_pressure_count counts polyphonic key pressure points when present. "
        "A note with per-strike settings has turns [{knob,amount}]. Ask for knobs "
        "to list the current instrument's knob descriptors and saved settings. Errors: "
        "midi.sounding_clip (sounding on a clip: what it sounds as depends on where it is "
        "launched).";
    c.tags = {"midi"};
    c.errors = {{"midi.sounding_clip", "sounding was asked of a clip",
                 "launch.state says how a launched clip follows; lay the clip on the "
                 "timeline (item.add {clip}) to read what sounds"}};
    c.args = schema::object<NotesArgs>("midi_notes_args")
                 .field("item", &NotesArgs::item, ownerIdArg())
                 .field("knobs", &NotesArgs::knobs,
                        schema::boolean().doc(
                            "Include knobs [{knob:{key,name,min,max},base,fx}] and turn_fx when "
                            "available. turn_players lists the instruments in playing order for "
                            "midi.words. turn_warning explains where an unavailable plug-in "
                            "prevented checking the remaining layers, or that the instrument "
                            "is in a rack, where notes have no turns. "
                            "Any turn whose knob is absent stays on the note but is inactive."))
                 .defaultValue(false)
                 .field("poly_pressure", &NotesArgs::polyPressure,
                        schema::boolean().doc(
                            "Include poly_pressure [{pitch,beat,value,channel?}] for each key. A "
                            "point affects all sounding notes on this key and channel (default 1). "
                            "pitch is as written, and sounds where its note does."))
                 .defaultValue(false)
                 .field("sounding", &NotesArgs::sounding,
                        schema::boolean().doc("Add each note's sounding pitch as `sounds` "
                                              "(a following take's notes as they play; the "
                                              "first pass of a looped item, and "
                                              "differs_by_pass when later passes differ). "
                                              "`pitch` stays the written one. A clip is "
                                              "refused: midi.sounding_clip."))
                 .defaultValue(false)
                 .build();
    c.examples = {
        {"Notes of a MIDI item", j(R"({"item": "it_1"})"),
         j(R"({"item": "it_1", "ppq": 960, "length": "<any>", "position": "<any>", "notes": "<any>", "cc": "<any>"})"),
         "song_with_item"},
        {"A following take's notes with the pitches they sound as",
         j(R"({"item": "it_1", "sounding": true})"),
         j(R"({"item": "it_1", "ppq": 960, "length": "<any>", "position": "<any>", "notes": "<any>", "cc": "<any>"})"),
         "song_following"}};
    c.run = midiNotes;
    addChecked(registry, std::move(c));
}

void addMidiWords(cmd::Registry& registry) {
    Command<WordsArgs, json::Value> c("midi.words", Kind::Query);
    c.summary = "Read a playing instrument's words and the knobs they change on notes.";
    c.description =
        "Use a name from words with midi.edit op word. Each word lists signed offsets "
        "in the player's units. knobs lists the whole vocabulary's knobs. "
        "The default player is turn_fx from midi.notes with knobs:true. Choose fx for "
        "another layer. A roll without words returns empty words and knobs. If a plug-in "
        "on the note path cannot be checked, only earlier layers are available. An "
        "instrument in a rack is refused with midi.word, since gates play it. "
        "Checks the installed voice in the music sandbox without reading its recording. "
        "Does not guess the names of existing gestures from their amounts.";
    c.tags = {"midi", "music"};
    c.args = schema::object<WordsArgs>("midi_words_args")
                 .field("item", &WordsArgs::item, ownerIdArg())
                 .field("fx", &WordsArgs::fx,
                        idArg("fx", "Choose a layer from midi.notes turn_players."))
                 .build();
    c.examples = {{"Look for gestures on the current instrument", j(R"({"item":"it_1"})"),
                   j(R"({"words":{},"knobs":[]})"), "song_with_item"}};
    c.run = [](const WordsArgs& a, Context& ctx) -> Result<json::Value> {
        auto& app = ctx.service<EngineApp>();
        const auto s = app.view();
        auto t = midiTarget(s, a.item);
        if (!t) return t.error();
        auto players = detail::turnPlayers(app, s, t->item, t->take);
        auto words = detail::noteWords(app, s, players, a.fx.value_or(""));
        if (!words) return words.error();
        return words->describe();
    };
    addChecked(registry, std::move(c));
}

// Whether an operation that reads pitches ran on a take whose notes sound at
// other ones: what the user hears is not what was edited.
bool editedWrittenPitches(const EditArgs& a, const model::Session& s, Id owner) {
    if (!followingTake(s, owner)) return false;
    const bool reads = std::ranges::any_of(a.ops, [](const MidiOp& op) {
        return op.op == OpKind::TransposeDegrees || op.op == OpKind::SnapToScale ||
               op.op == OpKind::FitToChord;
    });
    if (!reads) return false;
    return std::ranges::any_of(model::soundingNotes(s, owner, -1e18, 1e18), [](const auto& h) {
        return h.channel != 9 && h.sounds.pitch != h.written;
    });
}

Result<json::Value> editMidi(const EditArgs& a, Context& ctx, const model::Session& s,
                             const MidiTarget& t) {
    auto editor = NoteEditor::open(s, t);
    if (!editor) return std::move(editor).error();
    for (std::size_t i = 0; i < a.ops.size(); ++i)
        SUPPLE_TRY(editor->apply(a.ops[i], "/ops/" + std::to_string(i)));
    auto edited = std::move(*editor).finish();
    if (edited.merged &&
        std::ranges::any_of(a.ops, [](const auto& op) { return op.op == OpKind::SetTurns; }))
        return wordMerge("/ops");
    model::MidiSource source = *t.midi;
    source.sequence = std::move(edited.sequence);
    music_code::preserveMidi(s, *s.takes.find(t.take), *t.midi, source);
    app(ctx).txn().put<model::MidiSource>(t.source, std::move(source));
    json::Value touched = json::Value::array();
    for (const std::size_t i : edited.touched) touched.push_back(static_cast<std::int64_t>(i));
    auto out = json::Value::object({{"notes", std::move(touched)}});
    if (edited.merged) out["merged"] = static_cast<std::int64_t>(edited.merged);
    if (editedWrittenPitches(a, s, t.item)) out["acts_on"] = "written";
    return out;
}

void addMidiEdit(cmd::Registry& registry) {
    Command<EditArgs, json::Value> c("midi.edit", Kind::Edit);
    c.summary = "Edit notes, CCs and key pressure. Move, resize, quantize or fit to a chord.";
    c.description =
        "ops run in order and are one undo step. notes: indices into midi.notes' list as it "
        "was before this command (every op refers to that list, so later ops are not "
        "affected by earlier removals). Beats are from the item's start. add {pitch, start, "
        "length, velocity?, channel?, turns?} accepts the turns from midi.notes. "
        "turn {notes, knob, amount | delta | clear:true} uses the knob object from "
        "midi.notes with knobs:true. Give a signed amount in the knob's units, up to its "
        "full range. A delta stops at the range limits. Zero amount clears a turn. "
        "clear:true without knob clears every turn on those notes. "
        "word {notes, word, fx?, keep_others?} uses a name from midi.words. It resets other "
        "knobs in the vocabulary unless keep_others:true. Unrelated knobs stay untouched. "
        "set_turns {notes, settings:[{knob,amount}]} applies literal offsets together. "
        "Both refuse to merge unisons. "
        "The result lists the edited notes at their new indices. If identical notes "
        "combine, merged counts the duplicates removed. "
        "remove {notes}; move {notes, beats?, semitones?}; "
        "resize {notes, length? | length_delta? | start_delta?}; velocity {notes, velocity? "
        "and/or velocity_delta?}; quantize {notes? (all), grid (beats, on the project's grid, "
        "at the note's place in the item's roll), grid_from? (bar: lines count from each bar's "
        "start, so every bar line is one in any metre; song: from beat 0. A clip counts the "
        "song's bars from its own start), "
        "strength? 0-1, ends?}; cc.set {number, points "
        "[{beat, "
        "value}], channel?}; cc.clear "
        "{number, from?, to?, channel?}. poly_pressure.set {pitch, channel?, points:[{beat, "
        "value}]} writes values 0..127 on one key, last point at a tick wins. "
        "poly_pressure.clear {pitch, channel?, from?, to?} erases from inclusive to exclusive. "
        "Both default to channel 1. A point belongs to the last note of that key that has "
        "started by then, one at a note's start to that note. It goes along when an op moves or "
        "repitches the note. "
        "Scale ops read the context track (key.set, chord.set) at "
        "the project beat each note starts, in the order of the ops: transpose_degrees "
        "{notes, degrees, key?} moves notes by scale degrees (a pitch outside the scale "
        "first goes down to the scale); snap_to_scale {notes? (all), mode? nearest|down|up, "
        "key?} moves notes outside the scale to it (nearest: a tie goes down); fit_to_chord "
        "{notes? (all), chord?} moves each note to the nearest tone of the chord (a tie "
        "goes down; a slash bass counts). key is \"Eb major\", chord is \"Cm7\"; given, they "
        "replace the context. A note that is looped or shared by another item in a "
        "different key or chord is refused with midi.context_varies; none holding is "
        "midi.no_key or midi.no_chord. On a clip they read the clip's own context (the key "
        "and chords it was written against, clip.set {context}) at the clip beat each note "
        "sounds, never the project's. On an item whose take follows (take.set {follow}) they "
        "read the take's own context at each note's context beat, and act on the notes as "
        "written: the answer says acts_on: \"written\" when some heard note sounds "
        "otherwise (take.bake writes what sounds). Returns the new indices of the notes the "
        "ops added "
        "or changed (to keep a selection).";
    c.tags = {"midi"};
    auto point = schema::object<CcPoint>("cc_point")
                     .field("beat", &CcPoint::beat)
                     .field("value", &CcPoint::value, schema::integer().range(0, 127))
                     .build();
    c.errors = {{"midi.word", "unknown word or player", "read midi.words for this item and player"},
                {"midi.word_merge", "a word would merge notes",
                 "keep the strikes different or use individual turn operations"},
                {"midi.turn", "invalid knob or offset for these notes",
                 "read midi.notes with knobs:true and use a matching knob and signed amount"}};
    const auto turn = schema::object<TurnSetting>("note_turn")
                          .field("knob", &TurnSetting::knob, model::schemaOf<midi::Knob>())
                          .field("amount", &TurnSetting::amount)
                          .build();
    auto opSchema =
        schema::object<MidiOp>("midi_op")
            .field("op", &MidiOp::op,
                   schema::enumeration<OpKind>({{OpKind::Add, "add"},
                                                {OpKind::Remove, "remove"},
                                                {OpKind::Move, "move"},
                                                {OpKind::Resize, "resize"},
                                                {OpKind::Velocity, "velocity"},
                                                {OpKind::Turn, "turn"},
                                                {OpKind::Word, "word"},
                                                {OpKind::SetTurns, "set_turns"},
                                                {OpKind::Quantize, "quantize"},
                                                {OpKind::CcSet, "cc.set"},
                                                {OpKind::CcClear, "cc.clear"},
                                                {OpKind::PolySet, "poly_pressure.set"},
                                                {OpKind::PolyClear, "poly_pressure.clear"},
                                                {OpKind::TransposeDegrees, "transpose_degrees"},
                                                {OpKind::SnapToScale, "snap_to_scale"},
                                                {OpKind::FitToChord, "fit_to_chord"}}))
            .field("notes", &MidiOp::notes, schema::arrayOf(schema::integer().min(0)))
            .field("pitch", &MidiOp::pitch, schema::integer().range(0, 127))
            .field("start", &MidiOp::start)
            .field("length", &MidiOp::length, schema::number().exclusiveMin(0))
            .field("velocity", &MidiOp::velocity, schema::integer().range(1, 127))
            .field("channel", &MidiOp::channel, schema::integer().range(1, 16))
            .field("beats", &MidiOp::beats)
            .field("semitones", &MidiOp::semitones, schema::integer().range(-127, 127))
            .field("length_delta", &MidiOp::lengthDelta)
            .field("start_delta", &MidiOp::startDelta)
            .field("velocity_delta", &MidiOp::velocityDelta, schema::integer().range(-127, 127))
            .field("turns", &MidiOp::turns, schema::arrayOf(turn).maxItems(midi::kMaxTurns))
            .field("knob", &MidiOp::knob, model::schemaOf<midi::Knob>())
            .field("amount", &MidiOp::amount)
            .field("delta", &MidiOp::delta)
            .field("clear", &MidiOp::clear)
            .field("word", &MidiOp::word, schema::string().minLength(1).maxLength(32))
            .field("fx", &MidiOp::fx, idArg("fx", "Player to read for word. Defaults to turn_fx."))
            .field("keep_others", &MidiOp::keepOthers)
            .field("settings", &MidiOp::settings, schema::arrayOf(turn).maxItems(64))
            .field("grid", &MidiOp::grid, schema::number().exclusiveMin(0))
            .field("grid_from", &MidiOp::gridFrom, gridFromArg())
            .field("strength", &MidiOp::strength, schema::number().range(0, 1))
            .field("ends", &MidiOp::ends)
            .field("number", &MidiOp::number, schema::integer().range(0, 127))
            .field("points", &MidiOp::points, schema::arrayOf(point))
            .field("from", &MidiOp::from)
            .field("to", &MidiOp::to)
            .field("degrees", &MidiOp::degrees, schema::integer().range(-127, 127))
            .field("mode", &MidiOp::mode,
                   schema::enumeration<harmony::SnapMode>({{harmony::SnapMode::Nearest, "nearest"},
                                                           {harmony::SnapMode::Down, "down"},
                                                           {harmony::SnapMode::Up, "up"}}))
            .field("key", &MidiOp::key)
            .field("chord", &MidiOp::chord)
            .build();
    c.args = schema::object<EditArgs>("midi_edit_args")
                 .field("item", &EditArgs::item, ownerIdArg())
                 .field("ops", &EditArgs::ops, schema::arrayOf(opSchema))
                 .build();
    c.examples = {
        {"Add a note and move the first one up an octave",
         j(R"({"item": "it_1", "ops": [{"op": "add", "pitch": 64, "start": 0.5, "length": 0.5}, {"op": "move", "notes": [0], "semitones": 12}]})"),
         j(R"({"notes": "<any>"})"), "song_with_item"},
        {"Move the first note up two degrees of C major",
         j(R"({"item": "it_1", "ops": [{"op": "transpose_degrees", "notes": [0], "degrees": 2, "key": "C major"}]})"),
         j(R"({"notes": "<any>"})"), "song_with_item"}};
    c.resolve = [](EditArgs& a, Context& ctx) -> Status {
        for (MidiOp& op : a.ops)
            if (op.op == OpKind::Quantize) resolveGridFrom(op.gridFrom, ctx);
        return {};
    };
    c.sets = cmd::Sets::Together;
    c.run = [args = c.args](const EditArgs& request, Context& ctx) -> Result<json::Value> {
        const model::Session s = app(ctx).view();
        auto t = midiTarget(s, request.item);
        if (!t) return std::move(t).error();
        SUPPLE_TRY(checkUnlocked(s, t->item));
        if (std::ranges::none_of(request.ops, [](const auto& op) { return op.op == OpKind::Word; }))
            return editMidi(request, ctx, s, *t);
        EditArgs resolved = request;
        SUPPLE_TRY(spellWords(resolved, app(ctx), s, *t));
        ctx.setResolvedArgs(args.encode(resolved));
        return editMidi(resolved, ctx, s, *t);
    };
    addChecked(registry, std::move(c));
}

}  // namespace

void registerMidiCommands(cmd::Registry& registry) {
    detail::registerMidiPreview(registry);
    addMidiNotes(registry);
    addMidiWords(registry);
    addMidiEdit(registry);
}

}  // namespace supple::engine

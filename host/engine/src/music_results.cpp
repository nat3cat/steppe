// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/music_results.h"
#include <supple/music/trace.h>
#include <cmath>

namespace supple::engine::music_results {
namespace {
using json::Value;
using schema::ObjectBuilder;
using schema::Schema;

template <class M>
Schema<M> plain(const char* doc) {
    return schema::detail::fieldSchema<M>().doc(doc);
}
// Add a member whose wire type follows its C++ type.
template <class T, class M, class Owner>
void add(ObjectBuilder<T>& b, const char* name, M Owner::* member, const char* doc) {
    b.field(name, member, plain<M>(doc));
}
template <class T, class M, class Owner>
void add(ObjectBuilder<T>& b, const char* name, M Owner::* member, Schema<M> codec,
         const char* doc) {
    b.field(name, member, codec.doc(doc));
}
template <class T, class M, class Owner>
void maybe(ObjectBuilder<T>& b, const char* name, std::optional<M> Owner::* member, Schema<M> codec,
           const char* doc) {
    b.field(name, member, schema::optional(std::move(codec)).doc(doc));
}

Schema<Reading> readingSchema() {
    auto exported = Value::object();
    exported["type"] = json::Array{Value("number"), Value("null")};
    return {"number or null",
            [](const Value& v, Reading& out, schema::DecodeCtx& c, const std::string& p) {
                if (v.isNull()) {
                    out.value.reset();
                    return true;
                }
                if (!v.isNumber()) {
                    schema::wrongType(c, p, "number or null");
                    return false;
                }
                out.value = v.asDouble();
                return true;
            },
            [](const Reading& r) { return r.value ? Value(*r.value) : Value(); },
            std::move(exported)};
}
Schema<std::string> kindOf(const char* pattern, const char* label) {
    return schema::string().pattern(pattern, label);
}
const Schema<std::string>& hash() {
    static const auto s = schema::string().pattern("^sha256:[a-f0-9]{64}$", "a sha256: hash");
    return s;
}

Schema<Turn> turnSchema() {
    auto b = schema::object<Turn>("music_turn").doc("A knob moved for one strike.");
    add(b, "base", &Turn::base, "The knob's setting before the turn.");
    add(b, "amount", &Turn::amount, "The requested change, in the knob's units.");
    add(b, "value", &Turn::value, "The value played, within the knob's range.");
    add(b, "clamped", &Turn::clamped, "The range limited the turn.");
    return b.build();
}
Schema<Turns> turnsSchema() { return schema::mapOf(turnSchema()); }

Schema<Control> controlSchema() {
    auto b = schema::object<Control>("music_control");
    add(b, "name", &Control::name, "Name declared by control().");
    add(b, "minimum", &Control::minimum, "Lowest setting.");
    add(b, "maximum", &Control::maximum, "Highest setting.");
    add(b, "initial", &Control::initial, "Declared default.");
    add(b, "value", &Control::value, "Setting used by this run.");
    add(b, "signal", &Control::signal, "The control was read as a signal.");
    return b.build();
}

Schema<Event> eventSchema() {
    auto b = schema::object<Event>("music_event")
                 .doc(
                     "One scheduled strike. Pass event to music.preview or music.trace to hear or "
                     "inspect it.");
    add(b, "event", &Event::event, "Strike number, from 1.");
    add(b, "line", &Event::line, "Source line that scheduled it, from 1. 0 for a played note.");
    add(b, "beat", &Event::beat, "Start in quarter beats from the source origin.");
    add(b, "length", &Event::length, "Written length in quarter beats.");
    add(b, "pitch", &Event::pitch, "MIDI key, 69 for an unpitched emit.");
    add(b, "cents", &Event::cents, "Fine tuning from the key.");
    add(b, "offset", &Event::offset, "Per-hit time in seconds read by offset.");
    add(b, "send", &Event::send, "Amount sent to the shared echo and room.");
    add(b, "gain", &Event::gain, "Linear note gain.");
    add(b, "pan", &Event::pan, "-1 left to 1 right.");
    add(b, "velocity", &Event::velocity, "0..1.");
    add(b, "instrument", &Event::instrument, "Voice name, empty for an unnamed expression.");
    add(b, "start_frame", &Event::startFrame, "First frame, relative to the source origin.");
    add(b, "end_frame", &Event::endFrame, "Frame after the release ends.");
    add(b, "column", &Event::column, "Byte column of a phrase token, from 1.");
    add(b, "word", &Event::word, "Written word.");
    maybe(b, "turn", &Event::turn, turnsSchema(), "Knob turns for this strike by control name.");
    add(b, "ring", &Event::ring, "Sustained MIDI gate in quarter beats.");
    add(b, "channel", &Event::channel, "MIDI channel 1..16.");
    add(b, "note_index", &Event::noteIndex, "Zero-based index in midi.notes after writing.");
    add(b, "release_velocity", &Event::releaseVelocity, "MIDI release velocity.");
    add(b, "by_hand", &Event::byHand, "A player's note kept with edits=keep.");
    return b.build();
}

Schema<MidiPoint> midiPointSchema() {
    auto b = schema::object<MidiPoint>("music_midi_point");
    add(b, "lane", &MidiPoint::lane, "Lane ID such as ch1:cc64.");
    add(b, "beat", &MidiPoint::beat, "Quarter beats.");
    add(b, "channel", &MidiPoint::channel, "MIDI channel 1..16.");
    add(b, "kind", &MidiPoint::kind, "Controller kind.");
    add(b, "number", &MidiPoint::number, "Controller number.");
    add(b, "value", &MidiPoint::value, "Raw controller value.");
    return b.build();
}

Schema<Buffers> buffersSchema() {
    auto play = schema::object<BufferPlay>("music_buffer_play");
    add(play, "line", &BufferPlay::line, "First line that played it.");
    add(play, "frames", &BufferPlay::frames, "Length in frames.");
    add(play, "sample_rate", &BufferPlay::sampleRate, readingSchema(), "Frames per second.");
    add(play, "seconds", &BufferPlay::seconds, readingSchema(), "Length in seconds.");
    add(play, "peak", &BufferPlay::peak, readingSchema(), "Linear peak.");
    add(play, "rms", &BufferPlay::rms, readingSchema(), "Linear RMS.");
    auto b = schema::object<Buffers>("music_buffers")
                 .doc("Computed buffers, only for a score that made any (ADR-0150).");
    add(b, "created", &Buffers::created, "Buffers created.");
    add(b, "work", &Buffers::work, "Charged work units.");
    add(b, "work_limit", &Buffers::workLimit, "Work allowed per run.");
    add(b, "memory_limit", &Buffers::memoryLimit, "Bytes of buffer memory allowed.");
    add(b, "play_limit", &Buffers::playLimit, "Buffer plays allowed.");
    add(b, "played", &Buffers::played, schema::arrayOf(play.build()), "Each buffer a voice plays.");
    add(b, "offline_only", &Buffers::offlineOnly, "A voice plays a buffer, so it cannot go live.");
    add(b, "live", &Buffers::live, "Why music.instrument refuses such a voice.");
    return b.build();
}

Schema<Input> buildInput() {
    auto b = schema::object<Input>("music_input").doc("The selected recording interval.");
    add(b, "hash", &Input::hash, "Media hash of the recording.");
    add(b, "first_frame", &Input::firstFrame, "First frame of the interval.");
    add(b, "frames", &Input::frames, "Frames in the interval.");
    add(b, "range_hash", &Input::rangeHash, hash(), "Pass as expect_input_hash.");
    add(b, "item", &Input::item, "The audio item chosen.");
    maybe(b, "status", &Input::status,
          kindOf("^(missing|current|changed|unavailable)$",
                 "missing, current, changed or unavailable"),
          "The item compared with the saved interval.");
    add(b, "current_hash", &Input::currentHash, "range_hash of the item now.");
    add(b, "notice", &Input::notice, "Timing advice.");
    add(b, "sample_rate", &Input::sampleRate, "Recording rate.");
    add(b, "channels", &Input::channels, "Recording channels.");
    add(b, "seconds", &Input::seconds, "Interval length.");
    add(b, "selector", &Input::selector, "Pass as input to borrow this sample.");
    add(b, "wrap", &Input::wrap, "The interval runs past the end of the media.");
    add(b, "hits", &Input::hits, "Hits detected in the interval.");
    return b.build();
}

Schema<Keyboard> keyboardSchema() {
    auto b = schema::object<Keyboard>("music_keyboard").doc("A voice's keyboard response.");
    add(b, "gain", &Keyboard::gain, "Starting gain.");
    add(b, "voices", &Keyboard::voices, "Polyphony.");
    add(b, "dynamics", &Keyboard::dynamics,
        kindOf("^(level|articulation|both)$", "level, articulation or both"),
        "What velocity changes.");
    add(b, "articulation", &Keyboard::articulation, "Starting articulation.");
    add(b, "pressure", &Keyboard::pressure, "The voice reads per-key pressure.");
    return b.build();
}

Schema<Replacement> replacementSchema() {
    auto b = schema::object<Replacement>("music_replacement")
                 .doc("One change for patch, against this exact source.");
    add(b, "line", &Replacement::line, "Line, from 1.");
    add(b, "column", &Replacement::column, "Byte column, from 1.");
    add(b, "old", &Replacement::before, "Text to replace.");
    add(b, "new", &Replacement::after, "Replacement.");
    return b.build();
}

Schema<Part> buildPart() {
    auto b = schema::object<Part>("music_part").doc("The MIDI performance read by part().");
    add(b, "hash", &Part::hash, hash(), "Pass as expect_part_hash.");
    add(b, "length", &Part::length, "Quarter beats.");
    add(b, "notes", &Part::notes, "Notes.");
    add(b, "controls", &Part::controls, "Controller events.");
    add(b, "item", &Part::item, "Source item.");
    add(b, "status", &Part::status,
        kindOf("^(current|changed|unavailable|missing|detached)$",
               "current, changed, unavailable, missing or detached"),
        "The saved part compared with its item.");
    add(b, "current_hash", &Part::currentHash, "hash of the item now.");
    add(b, "ignored_sysex", &Part::ignoredSysex, "System exclusive messages left out.");
    add(b, "ignored_turns", &Part::ignoredTurns, "Notes whose knob turns were left out.");
    return b.build();
}

Schema<std::vector<DroppedControl>> buildDropped() {
    auto b = schema::object<DroppedControl>("music_dropped_control");
    add(b, "name", &DroppedControl::name, "Saved control name.");
    add(b, "value", &DroppedControl::value, "Saved value the new score cannot use.");
    return schema::arrayOf(b.build());
}

template <class T>
void addCommon(ObjectBuilder<T>& b) {
    maybe(b, "controls_dropped", &T::controlsDropped, droppedSchema(),
          "After a patch, saved settings the new score cannot use.");
    auto lane = schema::object<MidiLane>("music_midi_lane");
    add(lane, "id", &MidiLane::id, "Lane ID, such as ch1:cc64.");
    add(lane, "owner", &MidiLane::owner,
        kindOf("^(code|played|cleared)$", "code, played or cleared"), "Who wrote the lane.");
    add(lane, "events", &MidiLane::events, "Events in the result.");
    add(lane, "code_changed", &MidiLane::codeChanged, "The program changed this lane.");
    add(lane, "player_changed", &MidiLane::playerChanged, "The player changed this lane.");
    add(lane, "played_events", &MidiLane::playedEvents, "Events the player wrote.");
    add(lane, "code_events", &MidiLane::codeEvents, "Events the program wrote.");
    maybe(b, "midi_lanes", &T::midiLanes, schema::arrayOf(lane.build()),
          "MIDI only. The owner of each controller lane.");
    add(b, "midi_controls", &T::midiControls, "MIDI only. Controller events.");
    auto turns = schema::object<TurnCount>("music_turn_count");
    add(turns, "events", &TurnCount::events, "Strikes with knob turns.");
    add(turns, "clamped", &TurnCount::clamped, "Strikes with a turn clamped at a knob limit.");
    maybe(b, "turns", &T::turns, turns.build(), "Only when a strike turns a knob.");
    auto kept = schema::object<KeptEdits>("music_kept_edits");
    add(kept, "removed", &KeptEdits::removed, "Program notes the player removed.");
    add(kept, "added", &KeptEdits::added, "Notes the player added.");
    add(kept, "absorbed", &KeptEdits::absorbed, "Player notes the program now writes.");
    add(kept, "code_notes", &KeptEdits::codeNotes, "Notes from the program.");
    add(kept, "unchanged", &KeptEdits::unchanged, "Same as the previous take.");
    add(kept, "period", &KeptEdits::period, "Quarter beats.");
    add(kept, "controls", &KeptEdits::controls, "Controller events.");
    add(kept, "sysex", &KeptEdits::sysex, "System exclusive messages.");
    maybe(b, "edits", &T::edits, kept.build(), "With edits=keep, how the player's edits carried.");
    maybe(b, "part", &T::part, partSchema(), "With part, the performance read.");
    maybe(b, "fx_hash", &T::fxHash, hash(), "With fx. Pass as fx_hash.");
    maybe(b, "voice_hash", &T::voiceHash, hash(), "With voice_file. Pass as voice_hash.");
    add(b, "warnings", &T::warnings, "Mix and installed-instrument notices.");
}

Schema<Blocked> blockedSchema() {
    auto blocked = schema::object<Blocked>("music_blocked");
    add(blocked, "code", &Blocked::code, "Error code a write would return.");
    add(blocked, "message", &Blocked::message, "Why.");
    add(blocked, "hint", &Blocked::hint, "What to change.");
    add(blocked, "line", &Blocked::line, "Source line, when known.");
    return blocked.build();
}

template <class T>
void addDrawing(ObjectBuilder<T>& b, bool preview) {
    add(b, "env", &T::env, "A drawing's lane.");
    add(b, "automation_item", &T::automationItem, "The drawing being regenerated.");
    auto lane = schema::object<Lane>("music_lane");
    add(lane, "param", &Lane::param, "Parameter.");
    add(lane, "object", &Lane::object, "Owner ID.");
    add(lane, "minimum", &Lane::minimum, "Lowest value.");
    add(lane, "maximum", &Lane::maximum, "Highest value.");
    add(lane, "unit", &Lane::unit, "Lane units.");
    add(lane, "covers", &Lane::covers, "The lane varies under the drawing.");
    add(lane, "start", &Lane::start, "Underlying value at the start.");
    add(lane, "end", &Lane::end, "Underlying value at the end.");
    add(lane, "profile", &Lane::profile, "With outline, 257 underlying samples.");
    maybe(b, "lane", &T::lane, lane.build(), "A drawing's lane.");
    add(b, "loop", &T::loop,
        preview ? "A drawing's item loops. With play, whether the audition repeats."
                : "A drawing's item loops.");
    add(b, "baseline", &T::baseline, "A drawing item's baseline.");
    add(b, "amplitude", &T::amplitude, "A drawing item's amplitude.");
    maybe(b, "blocked", &T::blocked, blockedSchema(), "Why a drawing cannot be written.");
    auto point = schema::object<CurvePoint>("music_curve_point");
    add(point, "beat", &CurvePoint::beat, "Quarter beats.");
    add(point, "scaled", &CurvePoint::scaled, readingSchema(), "After the item's amplitude.");
    add(point, "value", &CurvePoint::value, "Written value.");
    add(point, "shape", &CurvePoint::shape, "Point shape.");
    add(point, "tension", &CurvePoint::tension, "Shape tension.");
    add(point, "line", &CurvePoint::line, "Source line.");
    add(point, "base", &CurvePoint::base, "Underlying value at the point.");
    maybe(b, "points", &T::points, schema::arrayOf(point.build()), "A drawing's points.");
}

Schema<CurveAt> curveAtSchema() {
    auto at = schema::object<CurveAt>("music_curve_at");
    add(at, "beat", &CurveAt::beat, "Item-relative beat.");
    add(at, "source_beat", &CurveAt::sourceBeat, "Beat in the drawing.");
    add(at, "base", &CurveAt::base, "Underlying value.");
    add(at, "value", &CurveAt::value, "Written value.");
    add(at, "line", &CurveAt::line, "Source line of the segment.");
    add(at, "scaled", &CurveAt::scaled, readingSchema(), "After the item's amplitude.");
    return at.build();
}

template <class T>
void addSummary(ObjectBuilder<T>& b, bool preview) {
    add(b, "kind", &T::kind,
        kindOf("^(audio|midi|analysis|automation)$", "audio, midi, analysis or automation"),
        preview ? "audio or midi, or automation for a drawing. audio for a key."
                : "audio or midi, analysis for a report with no notes, or automation.");
    add(b, "position", &T::position, "Start in quarter beats. With mix, the mixed span.");
    add(b, "length", &T::length, "Quarter beats including tails.");
    add(b, "seed", &T::seed, "Random seed.");
    add(b, "sample_rate", &T::sampleRate, "Project rate of the render.");
    add(b, "frames", &T::frames, "Frames rendered.");
    add(b, "seconds", &T::seconds, "Length in seconds.");
    add(b, "events", &T::events, "Strikes scheduled.");
    add(b, "controls", &T::controls, schema::arrayOf(controlSchema()), "Declared controls.");
    add(b, "instruments", &T::instruments, "Named voices.");
    maybe(b, "library_hash", &T::libraryHash, hash(), "With library. Pass as library_hash.");
    maybe(b, "recipe_hash", &T::recipeHash, hash(), "With item. Pass as expect_hash.");
    add(b, "item_position", &T::itemPosition, "With item, its start in quarter beats.");
    add(b, "item_length", &T::itemLength, "With item, its length in quarter beats.");
    maybe(b, "input", &T::input, inputSchema(), "With input, the selected recording interval.");
    maybe(b, "buffers", &T::buffers, buffersSchema(), "Only for a score that made buffers.");
    addDrawing(b, preview);
    addCommon(b);
}

template <class T>
void addKey(ObjectBuilder<T>& b) {
    add(b, "key", &T::key, "With key, the MIDI key.");
    add(b, "hold", &T::hold, "With key, seconds held.");
    add(b, "velocity", &T::velocity, "With key, 0..1.");
    maybe(b, "keyboard", &T::keyboard, keyboardSchema(), "With key, the voice's response.");
    add(b, "pressure", &T::pressure, "With key on a pressure voice, 0..1.");
    add(b, "word", &T::word, "With key, the word auditioned.");
    maybe(b, "turn", &T::turn, turnsSchema(), "With key and word, its turns by control name.");
}

Schema<Check> buildCheck() {
    auto b =
        schema::object<Check>("music_check")
            .doc("Synchronous result. With job true the reply is {job}; job.get returns this.");
    addSummary(b, false);
    maybe(b, "at", &Check::at, curveAtSchema(), "A drawing's value at the requested beat.");
    maybe(b, "outline", &Check::outline, schema::arrayOf(eventSchema()),
          "With outline, the first 1024 strikes.");
    maybe(b, "midi_outline", &Check::midiOutline, schema::arrayOf(midiPointSchema()),
          "With outline on MIDI, the first 1024 controller events.");
    add(b, "source_beat", &Check::sourceBeat, "With at, the beat in the source.");
    add(b, "source_frame", &Check::sourceFrame, "With at, the frame in the source.");
    maybe(b, "active", &Check::active, schema::arrayOf(eventSchema()),
          "With at, up to 64 sounding strikes.");
    add(b, "active_count", &Check::activeCount, "With at, all sounding strikes.");
    add(b, "source", &Check::source, "With include_source, the program after any patch.");
    maybe(b, "report", &Check::report, schema::any(), "Values given to report(name, value).");
    add(b, "live_node_limit", &Check::liveNodeLimit, "Nodes a live instrument may use.");
    add(b, "instrument_nodes", &Check::instrumentNodes, schema::mapOf(schema::integer()),
        "Nodes per named voice.");
    maybe(b, "instrument_keyboard", &Check::instrumentKeyboard, schema::mapOf(keyboardSchema()),
          "Keyboard response per voice.");
    maybe(b, "instrument_words", &Check::instrumentWords,
          schema::mapOf(schema::mapOf(turnsSchema())), "Named turns per voice and word.");
    add(b, "instrument_material", &Check::instrumentMaterial, "Voices that read the recording.");
    maybe(b, "instrument_keys", &Check::instrumentKeys,
          schema::mapOf(schema::detail::fieldSchema<std::vector<int>>()),
          "Playable keys of sparse by_key voices.");
    add(b, "node_samples", &Check::nodeSamples, "Work of this score.");
    add(b, "render_budget", &Check::renderBudget, "Work allowed for a render.");
    add(b, "renderable", &Check::renderable, "Fits the interactive limits for audio rendering.");
    add(b, "profile", &Check::profile, "A background or extended check's profile.");
    maybe(b, "refusal", &Check::refusal, blockedSchema(),
          "With profile, why an interactive write refuses an unrenderable score.");
    add(b, "profile_renderable", &Check::profileRenderable,
        "With profile, whether a write job under that profile renders the score.");
    add(b, "profile_render_budget", &Check::profileRenderBudget,
        "With profile, the work that profile allows a render.");
    maybe(b, "profile_refusal", &Check::profileRefusal, blockedSchema(),
          "With profile, why a write under it refuses an unrenderable score.");
    auto cost = schema::object<VoiceCost>("music_voice_cost");
    add(cost, "instrument", &VoiceCost::instrument, "Voice.");
    add(cost, "line", &VoiceCost::line, "Source line.");
    add(cost, "events", &VoiceCost::events, "Strikes.");
    add(cost, "nodes", &VoiceCost::nodes, "Weighted nodes per frame.");
    add(cost, "node_samples", &VoiceCost::nodeSamples, "Work.");
    add(b, "voice_costs", &Check::voiceCosts, schema::arrayOf(cost.build()).maxItems(32),
        "Most expensive voices first, at most 32.");
    return b.build();
}

template <class T>
Schema<T> buildDrawing() {
    auto b = schema::object<T>("music_drawing");
    add(b, "kind", &T::kind, "automation");
    add(b, "item_length", &T::itemLength, "The drawing item's length.");
    addDrawing(b, std::is_same_v<T, Preview>);
    if constexpr (std::is_same_v<T, Check>) maybe(b, "at", &Check::at, curveAtSchema(), "");
    return b.build();
}
template <class T>
Status decodeInto(const Schema<T>& s, const Value& v, T& into) {
    schema::DecodeCtx c;
    s.decodeInto(v, into, c, "");
    if (c.errors.empty()) return {};
    return c.errors.front();
}
Schema<Preview> buildMix() {
    auto b = schema::object<Preview>("music_mix");
    add(b, "mix", &Preview::mix, "");
    add(b, "position", &Preview::position, "");
    add(b, "length", &Preview::length, "");
    add(b, "frames", &Preview::frames, "");
    add(b, "seconds", &Preview::seconds, "");
    add(b, "warnings", &Preview::warnings, "");
    return b.build();
}
Schema<Preview> buildFile() {
    auto b = schema::object<Preview>("music_preview_file");
    add(b, "path", &Preview::path, "");
    add(b, "format", &Preview::format, "");
    add(b, "file_sample_rate", &Preview::fileSampleRate, "");
    return b.build();
}
Schema<Common> buildCommon() {
    auto b = schema::object<Common>("music_common");
    addCommon(b);
    return b.build();
}

Schema<Preview> buildPreview() {
    auto b =
        schema::object<Preview>("music_preview")
            .doc("Synchronous result. With job true the reply is {job}; job.get returns this.");
    addSummary(b, true);
    addKey(b);
    add(b, "instrument", &Preview::instrument, "With key, the voice.");
    auto stage = schema::object<StageEdit>("music_stage_edit");
    add(stage, "patch", &StageEdit::patch, schema::arrayOf(replacementSchema()),
        "Apply with patch to keep the swap.");
    add(stage, "events", &StageEdit::events, "Strikes whose voice uses this operation.");
    add(stage, "instruments", &StageEdit::instruments, "Voices affected.");
    maybe(b, "stage_edit", &Preview::stageEdit, stage.build(), "With swap, the checked edit.");
    auto word = schema::object<WordEdit>("music_word_edit");
    add(word, "reason", &WordEdit::reason, "Why no edit is offered.");
    maybe(word, "patch", &WordEdit::patch, schema::arrayOf(replacementSchema()),
          "Apply with patch.");
    add(word, "events", &WordEdit::events, "Strikes the edit changes, from 1.");
    maybe(b, "word_edit", &Preview::wordEdit, word.build(),
          "With event and word, a source edit or the reason there is none.");
    add(b, "mix", &Preview::mix, "Heard in the arrangement.");
    add(b, "tap", &Preview::tap, "Stage heard.");
    add(b, "without", &Preview::without, "Stage or input left out.");
    add(b, "listen_gain_db", &Preview::listenGainDb, "Trim applied to tap or without.");
    add(b, "dc_removed", &Preview::dcRemoved, "Offset removed for tap or without.");
    maybe(b, "solo", &Preview::solo, eventSchema(), "With event, the strike heard.");
    add(b, "peak", &Preview::peak, "Linear peak before encoding.");
    add(b, "reference_voice", &Preview::referenceVoice, "MIDI heard through a neutral voice.");
    add(b, "reference_controllers", &Preview::referenceControllers,
        "Controllers the reference voice follows.");
    add(b, "audition", &Preview::audition, "With play, the audition ID.");
    add(b, "audition_seconds", &Preview::auditionSeconds, "With play, seconds queued.");
    add(b, "truncated", &Preview::truncated, "With play, the audition was shortened.");
    add(b, "path", &Preview::path, "Without play, the preview file.");
    maybe(b, "format", &Preview::format, kindOf("^(mp3|wav)$", "mp3 or wav"), "File format.");
    add(b, "file_sample_rate", &Preview::fileSampleRate, "File rate.");
    auto inline_ = schema::object<InlineAudio>("music_inline_audio");
    add(inline_, "path", &InlineAudio::path, "File.");
    add(inline_, "bytes", &InlineAudio::bytes, "Size.");
    add(inline_, "mime_type", &InlineAudio::mimeType, "Attached as this type.");
    add(inline_, "reason", &InlineAudio::reason, "Why it was not attached.");
    maybe(b, "inline_audio", &Preview::inlineAudio, schema::arrayOf(inline_.build()),
          "Synchronous with include_audio, the attached file.");
    return b.build();
}

Schema<TraceSite> siteSchema() {
    auto b = schema::object<TraceSite>("music_trace_site");
    add(b, "step", &TraceSite::step, "Stage step, from 1.");
    add(b, "op", &TraceSite::op, "Operation.");
    add(b, "label", &TraceSite::label, "Display name.");
    add(b, "line", &TraceSite::line, "Source line.");
    maybe(b, "channel", &TraceSite::channel, kindOf("^(left|right)$", "left or right"),
          "Only one side.");
    add(b, "knobs", &TraceSite::knobs, "Controls feeding it.");
    return b.build();
}

Schema<Trace> buildTrace() {
    auto b =
        schema::object<Trace>("music_trace")
            .doc("Synchronous result. With job true the reply is {job}; job.get returns this.");
    add(b, "instrument", &Trace::instrument, "Voice of the strike.");
    maybe(b, "kind", &Trace::kind, kindOf("^audio$", "audio"), "audio for a test key.");
    add(b, "seconds", &Trace::seconds, "Cursor from note-on.");
    add(b, "sample_rate", &Trace::sampleRate, "Render rate.");
    add(b, "peak", &Trace::peak, "Output peak.");
    add(b, "frames", &Trace::frames, "Strike length.");
    add(b, "cursor", &Trace::cursor, "Seconds read.");
    add(b, "first", &Trace::first, "First row, from 1.");
    add(b, "total", &Trace::total, "Rows in the path.");
    auto harmonic = schema::object<TraceHarmonic>("music_trace_harmonic");
    add(harmonic, "sine", &TraceHarmonic::sine, "Sine weight.");
    add(harmonic, "cosine", &TraceHarmonic::cosine, "Cosine weight.");
    add(harmonic, "level", &TraceHarmonic::level, readingSchema(), "Amplitude.");
    auto component = schema::object<TraceComponent>("music_trace_component");
    add(component, "name", &TraceComponent::name, "Component.");
    add(component, "inputs", &TraceComponent::inputs, "process() parameters.");
    add(component, "states", &TraceComponent::states, "State variables.");
    add(component, "instructions", &TraceComponent::instructions, "Instructions.");
    add(component, "cost", &TraceComponent::cost, "Cost per sample.");
    add(component, "source", &TraceComponent::source, "Canonical text.");
    auto input = schema::object<TraceInput>("music_trace_input");
    add(input, "id", &TraceInput::id, "Source stage ID.");
    add(input, "name", &TraceInput::name, "Inlet.");
    add(input, "value", &TraceInput::value, "Value at the cursor.");
    add(input, "at_start", &TraceInput::atStart, "Read at onset.");
    add(input, "unit", &TraceInput::unit, "Units.");
    add(input, "right", &TraceInput::right, "Right value.");
    add(input, "right_id", &TraceInput::rightId, "Right source stage ID.");
    add(input, "mute", &TraceInput::mute, "Pass as without to hear this use left out.");
    maybe(input, "source", &TraceInput::source, siteSchema(), "With connections.");
    maybe(input, "right_source", &TraceInput::rightSource, siteSchema(), "With connections.");
    auto feed = schema::object<TraceFeed>("music_trace_feed");
    add(feed, "step", &TraceFeed::step, "Stage step, from 1.");
    add(feed, "op", &TraceFeed::op, "Operation.");
    add(feed, "label", &TraceFeed::label, "Display name.");
    add(feed, "line", &TraceFeed::line, "Source line.");
    maybe(feed, "channel", &TraceFeed::channel, kindOf("^(left|right)$", "left or right"),
          "Only one side.");
    add(feed, "id", &TraceFeed::id, "Stage ID.");
    add(feed, "input", &TraceFeed::input, "Inlet.");
    maybe(feed, "side", &TraceFeed::side, kindOf("^(left|right)$", "left or right"),
          "Side of a split stereo input.");
    auto stage = schema::object<TraceStage>("music_trace_stage");
    add(stage, "id", &TraceStage::id, "Pass as tap, without or swap.stage.");
    add(stage, "op", &TraceStage::op, "Operation.");
    add(stage, "label", &TraceStage::label, "Display name.");
    add(stage, "line", &TraceStage::line, "Source line.");
    add(stage, "uses", &TraceStage::uses, "Uses in this voice.");
    add(stage, "stereo", &TraceStage::stereo, "Two channels.");
    add(stage, "output", &TraceStage::output, "The voice output.");
    add(stage, "sound", &TraceStage::sound, "An audio-rate signal.");
    add(stage, "listen", &TraceStage::listen, "Can be heard with tap.");
    add(stage, "bypass", &TraceStage::bypass, "Can be skipped with without.");
    add(stage, "peak", &TraceStage::peak, "Linear peak over the strike.");
    add(stage, "rms", &TraceStage::rms, "RMS over the strike.");
    add(stage, "mean", &TraceStage::mean, "Mean over the strike.");
    add(stage, "value", &TraceStage::value, "Left value at the cursor.");
    add(stage, "alternatives", &TraceStage::alternatives, "Operations for swap.op.");
    maybe(stage, "harmonics", &TraceStage::harmonics, schema::arrayOf(harmonic.build()),
          "Written weights of harmonics().");
    maybe(stage, "component", &TraceStage::component, component.build(), "A component stage.");
    add(stage, "right", &TraceStage::right, "Right value at the cursor.");
    maybe(stage, "turn", &TraceStage::turn, turnSchema(), "A knob turned for this note.");
    add(stage, "unit", &TraceStage::unit, "Units.");
    maybe(stage, "inputs", &TraceStage::inputs, schema::arrayOf(input.build()), "Inlets.");
    add(stage, "bins", &TraceStage::bins, "With bins, [low, high, first sample] per bin.");
    add(stage, "weight_list", &TraceStage::weightList, "harmonics() has a literal weight list.");
    add(stage, "step", &TraceStage::step, "With connections, step from 1.");
    maybe(stage, "feeds", &TraceStage::feeds, schema::arrayOf(feed.build()),
          "With connections, where the output goes.");
    add(b, "stages", &Trace::stages, schema::arrayOf(stage.build()),
        "Inputs to output. Set detail for every operation.");
    auto window = schema::object<TraceWindow>("music_trace_window");
    add(window, "first_frame", &TraceWindow::firstFrame, "From note-on.");
    add(window, "frames", &TraceWindow::frames, "Frames in the window.");
    maybe(b, "window", &Trace::window, window.build(), "With window_seconds.");
    add(b, "next", &Trace::next, "Pass as first for the next page.");
    add(b, "lines", &Trace::lines, schema::mapOf(schema::string()),
        "Source text of the stages, by line number.");
    add(b, "lines_omitted", &Trace::linesOmitted, "Some lines exceeded 8192 bytes.");
    maybe(b, "recipe_hash", &Trace::recipeHash, hash(), "With item.");
    maybe(b, "library_hash", &Trace::libraryHash, hash(), "With library.");
    addKey(b);
    maybe(b, "solo", &Trace::solo, eventSchema(), "With event, the strike traced.");
    addCommon(b);
    return b.build();
}

struct JobReply {
    std::string job;
};
template <class T>
Schema<Value> reply(const Schema<T>& typed, const char* title) {
    const auto job = schema::object<JobReply>("music_job")
                         .doc("With job true. Follow it with job.get for the result.")
                         .field("job", &JobReply::job, schema::string().doc("Job ID."))
                         .build();
    auto exported = Value::object();
    exported["title"] = title;
    exported["oneOf"] = json::Array{typed.jsonSchema(), job.jsonSchema()};
    return {title,
            [typed, job](const Value& v, Value& out, schema::DecodeCtx& c, const std::string& p) {
                bool ok = false;
                if (v.isObject() && v.find("job")) {
                    JobReply r;
                    ok = job.decodeInto(v, r, c, p);
                } else {
                    T r;
                    ok = typed.decodeInto(v, r, c, p);
                }
                out = v;
                return ok;
            },
            [](const Value& v) { return v; }, std::move(exported)};
}
template <class T>
Result<T> read(const Schema<T>& s, const Value& v) {
    schema::DecodeOptions options;
    options.unknownMembers = schema::UnknownMembers::Ignore;
    return s.decode(v, options);
}
}  // namespace

Reading reading(double x) { return {std::isfinite(x) ? std::optional<double>(x) : std::nullopt}; }

const Schema<Input>& inputSchema() {
    static const auto s = buildInput();
    return s;
}
const Schema<Part>& partSchema() {
    static const auto s = buildPart();
    return s;
}
const Schema<std::vector<DroppedControl>>& droppedSchema() {
    static const auto s = buildDropped();
    return s;
}
const Schema<Check>& checkSchema() {
    static const auto s = buildCheck();
    return s;
}
const Schema<Preview>& previewSchema() {
    static const auto s = buildPreview();
    return s;
}
const Schema<Trace>& traceSchema() {
    static const auto s = buildTrace();
    return s;
}
Schema<Value> checkReply() { return reply(checkSchema(), "music_check_reply"); }
Schema<Value> previewReply() { return reply(previewSchema(), "music_preview_reply"); }
Schema<Value> traceReply() { return reply(traceSchema(), "music_trace_reply"); }
Result<Check> readCheck(const Value& v) { return read(checkSchema(), v); }
Result<Preview> readPreview(const Value& v) { return read(previewSchema(), v); }
Result<Trace> readTrace(const Value& v) { return read(traceSchema(), v); }
Status readDrawing(const Value& lane, Check& into) {
    static const auto s = buildDrawing<Check>();
    return decodeInto(s, lane, into);
}
Status readDrawing(const Value& lane, Preview& into) {
    static const auto s = buildDrawing<Preview>();
    return decodeInto(s, lane, into);
}
Status readMix(const Value& mix, Preview& into) {
    static const auto s = buildMix();
    return decodeInto(s, mix, into);
}
Status readFile(const Value& file, Preview& into) {
    static const auto s = buildFile();
    return decodeInto(s, file, into);
}
const Schema<Common>& commonSchema() {
    static const auto s = buildCommon();
    return s;
}

std::string operationName(std::string_view op) { return std::string(music::displayName(op)); }

}  // namespace supple::engine::music_results

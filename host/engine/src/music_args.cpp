// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "music_args.h"

#include <map>
#include <type_traits>

namespace supple::engine::music_code {
const char* commandName(Operation op) {
    switch (op) {
        case Operation::Check:
            return "music.check";
        case Operation::Trace:
            return "music.trace";
        case Operation::Preview:
            return "music.preview";
        case Operation::Write:
            return "music.write";
        case Operation::Instrument:
            return "music.instrument";
        case Operation::Automate:
            return "music.automate";
    }
    return "";
}

namespace {
template <class A, class G>
constexpr bool kHas = std::is_base_of_v<G, A>;

// A member of one of A's argument groups, as a member of A.
template <class A, class M, class G>
M A::* own(M G::* member) {
    return member;
}

// Which members belong together, and which exclude each other. Read by
// describe beside the argument rows.
template <class A>
std::string choices() {
    std::string out;
    if constexpr (kHas<A, VoiceArgs>)
        out +=
            "Code comes from source or library, or the voice of fx or voice_file. Source "
            "replaces a voice's code. A voice takes no library program";
    else
        out += "Code comes from source or library";
    out += kHas<A, ItemArgs> ? ", or the saved recipe of item or automation_item. "
                             : ", or the saved recipe of automation_item. ";
    out += "patch revises that code. ";
    if constexpr (std::is_same_v<A, CheckArgs>)
        out += "Choose at most one of item, env and automation_item. ";
    if constexpr (std::is_same_v<A, PreviewArgs>)
        out +=
            "Choose at most one of item, track, new_track, env and automation_item. track and "
            "new_track need mix. A lane is always mixed. ";
    if constexpr (std::is_same_v<A, WriteArgs>)
        out +=
            "Choose one of item for another take, track for a new item, new_track, or rack for "
            "notes a rack's Notes module plays (with new_track: on a new routed channel). ";
    if constexpr (std::is_same_v<A, AutomateArgs>)
        out += "Choose env for a new drawing or automation_item to regenerate one. ";
    if constexpr (kHas<A, LaneArgs>) {
        out += "automation_item owns its name, start and length";
        out += kHas<A, ItemArgs> ? ", as item does. " : ". ";
    } else if constexpr (kHas<A, ItemArgs>) {
        out += "item owns its track, start and length. ";
    }
    out += "Give position or bar, not both. ";
    if constexpr (kHas<A, StrikeArgs>)
        out +=
            "Strike one event, or one key with optional instrument, velocity, pressure and hold"
            "; word goes with either. ";
    if constexpr (std::is_same_v<A, TraceArgs>) out += "A trace needs a strike. ";
    if constexpr (std::is_same_v<A, PreviewArgs>)
        out +=
            "key and the listening choices tap, without and swap need a dry preview: no mix "
            "or lane. Choose at most one of them, with event or key. loop needs play. "
            "include_audio goes with neither play nor job. ";
    if constexpr (kHas<A, MidiArgs>) out += "code_lanes needs edits=keep. ";
    if constexpr (std::is_same_v<A, InstrumentArgs>)
        out +=
            "target fx needs fx and fx_hash and no item. path goes with target file, "
            "copy_notes with target track, rack and instrument with target rack. ";
    out.pop_back();
    return out;
}

template <class A>
schema::ObjectBuilder<A> members() {
    using Code = CodeArgs;
    constexpr auto operation = A::kOperation;
    auto builder = schema::object<A>("music_args");
    builder.doc(choices<A>());
    builder.field("source", own<A>(&Code::source),
                  schema::string()
                      .minLength(1)
                      .maxLength(music::kSourceBytes)
                      .doc("Lua score. Example: play(sine(pitch)*decay(.2),0,'A4',1)"));
    builder.field("patch", own<A>(&Code::patch),
                  schema::arrayOf(replacementSchema())
                      .minItems(1)
                      .maxItems(32)
                      .doc("Non-overlapping changes to the original program. Preserve compatible "
                           "control settings."));
    builder.field("expect_hash", own<A>(&Code::expectHash),
                  schema::string().pattern(
                      "^sha256:[a-f0-9]{64}$",
                      "The recipe_hash from music.get. Refuse if the saved recipe changed."));
    if constexpr (kHas<A, MidiArgs>) {
        builder.field("edits", own<A>(&MidiArgs::edits),
                      schema::string().pattern(
                          "^(keep|leave)$",
                          "keep piano-roll changes or leave them on the previous take (default)"));
        builder.field("code_lanes", own<A>(&MidiArgs::codeLanes),
                      schema::arrayOf(schema::string().minLength(1).maxLength(32))
                          .minItems(1)
                          .maxItems(4096)
                          .doc("With edits=keep, use the program's version of these MIDI lanes. "
                               "Give lane IDs from midi_lanes, such as ch1:cc64 for the pedal."));
        builder.field(
            "expect_midi_hash", own<A>(&MidiArgs::expectMidiHash),
            schema::string().pattern("^sha256:[a-f0-9]{64}$",
                                     "midi_hash from music.get to guard the current performance"));
    }
    builder.field("library", own<A>(&Code::library),
                  schema::string().minLength(1).maxLength(96).doc(
                      "A saved program name instead of source. Choose material with input."));
    builder.field("library_hash", own<A>(&Code::libraryHash),
                  schema::string().pattern("^sha256:[a-f0-9]{64}$",
                                           "the expected hash of the named program"));
    if constexpr (kHas<A, VoiceArgs>) {
        using Voice = VoiceArgs;
        builder.field("fx", own<A>(&Voice::fx),
                      idArg("fx",
                            "A music instrument on a track. Read its independent voice, current "
                            "knob values, keyboard response and recording."));
        builder.field("fx_hash", own<A>(&Voice::fxHash),
                      schema::string().pattern("^sha256:[a-f0-9]{64}$",
                                               "Guard fx with the hash returned by music.check."));
        builder.field("voice_file", own<A>(&Voice::voiceFile),
                      schema::string().minLength(1).doc(
                          "Absolute path to a portable .instrument file. Reads the independent "
                          "voice and its sample. Explicit source or input overrides either."));
        builder.field("voice_hash", own<A>(&Voice::voiceHash),
                      schema::string().pattern("^sha256:[a-f0-9]{64}$",
                                               "Guard voice_file with the hash from music.check."));
    }
    if constexpr (kHas<A, ItemArgs>)
        builder.field("item", own<A>(&ItemArgs::item),
                      idArg("it", "an item with music on its active take"));
    if constexpr (kHas<A, LaneArgs>) {
        builder.field("env", own<A>(&LaneArgs::env),
                      idArg("en", "An existing lane for a new drawing."));
        builder.field("automation_item", own<A>(&LaneArgs::automation),
                      idArg("ai", "Regenerate this automation item."));
        builder
            .field(
                "cover", own<A>(&LaneArgs::cover),
                schema::boolean().doc(
                    "Allow an item to mask a varying envelope. Underlying points remain intact."))
            .defaultValue(false);
    }
    if constexpr (operation == Operation::Automate) {
        builder.field("name", &A::name,
                      schema::string().maxLength(256).doc("Name for a new drawing."));
    }
    builder.field(
        "part", own<A>(&Code::part),
        schema::string().minLength(1).maxLength(32).doc(
            "MIDI item to read with part() and part_controls(). A fresh item supplies "
            "the default placement for a new score. Omit to keep the saved notes, "
            "give its item ID to refresh, none to clear or saved:tk_1 or saved:ai_1 to reuse."));
    builder.field(
        "expect_part_hash", own<A>(&Code::expectPartHash),
        schema::string().pattern("^sha256:[a-f0-9]{64}$",
                                 "part.hash from music.check to guard the selected performance"));
    builder.field("expect_input_hash", own<A>(&Code::expectInputHash),
                  schema::string().pattern(
                      "^sha256:[a-f0-9]{64}$",
                      "input.range_hash from music.check to guard the selected samples"));
    builder.field(
        "input", own<A>(&Code::input),
        schema::string().minLength(1).maxLength(104).doc(
            "Audio item for sampling, cycles, hits, levels, partials and pitches. Omit to keep "
            "the saved input. "
            "Use none to clear it or saved:tk_1 or saved:ai_1 to reuse a saved input. "
            "A score or instrument can borrow an installed sample with input.selector "
            "from music.check or sample_input from music.instrument."));
    if constexpr (kHas<A, StrikeArgs>)
        builder.field("instrument", own<A>(&StrikeArgs::instrument),
                      schema::string().minLength(1).maxLength(64).doc(
                          "The voice name. Omit for a single named instrument."));
    if constexpr (operation == Operation::Instrument) {
        builder.field("instrument", &A::instrument,
                      schema::string().minLength(1).maxLength(64).doc(
                          "The voice name. Omit for a single named instrument."));
        builder
            .field("target", &A::target,
                   schema::string().pattern("^(source|library|track|file|fx|rack)$",
                                            "source, library, track, file, fx or rack"))
            .defaultValue("source");
        builder.field("rack", &A::rack,
                      idArg("rk", "With target rack, the rack that receives the instrument"));
        builder.field(
            "path", &A::path,
            schema::string().minLength(1).doc(
                "With target=file, create this new absolute .instrument path. A sampling voice "
                "includes the complete selected recording interval."));
        builder
            .field("copy_notes", &A::copyNotes,
                   schema::boolean().doc("With target track, copy the voice's notes and per-strike "
                                         "knob turns to the piano roll."))
            .defaultValue(false);
    }
    if constexpr (kHas<A, TrackArgs>) {
        builder
            .field("new_track", own<A>(&TrackArgs::newTrack),
                   schema::boolean().doc("Use a new channel for this performance."))
            .defaultValue(false);
        builder.field("track", own<A>(&TrackArgs::track),
                      idArg("tr", "a channel for a new performance"));
    }
    if constexpr (operation == Operation::Write) {
        builder.field("name", &A::name, schema::string().maxLength(256));
        builder.field(
            "rack", &A::rack,
            schema::string()
                .pattern("^(rk|mo)_[0-9]+$", "a rack or Notes module id")
                .doc("Notes for this Notes module (mo_N), or a rack (rk_N) with one: on its "
                     "source channel, its rack's channel, or a new channel routed into it."));
    }
    builder.field("position", own<A>(&Code::position),
                  schema::number().min(0).doc("Start in quarter beats."));
    builder.field("bar", own<A>(&Code::bar),
                  schema::integerOf<int>().min(1).doc("Start bar, from 1."));
    builder.field("length", own<A>(&Code::length),
                  schema::number().exclusiveMin(0).max(4096).doc(
                      "Quarter beats including tails, default 4."));
    builder.field("seed", own<A>(&Code::seed), schema::integerOf<int>().min(0).doc("Default 1."));
    builder.field("controls", own<A>(&Code::controls),
                  schema::mapOf<double>(schema::number()).doc("Values by control name."));
    builder
        .field("recall", own<A>(&Code::recall),
               schema::boolean().doc(
                   "Start from declared defaults and recall only compatible supplied controls. "
                   "Useful while editing a score with renamed or conditional controls."))
        .defaultValue(false);
    if constexpr (operation == Operation::Check) {
        builder
            .field("include_source", &A::includeSource,
                   schema::boolean().doc("Return the complete program after any patch."))
            .defaultValue(false);
        builder
            .field("outline", &A::outline,
                   schema::boolean().doc(
                       "List the first 1024 strikes and first 1024 MIDI controls separately, "
                       "or sample the underlying automation lane at 257 beats."))
            .defaultValue(false);
        builder.field("at", &A::at,
                      schema::number().min(0).doc(
                          "Trace notes or inspect a curve at this item-relative beat."));
    }
    if constexpr (kHas<A, StrikeArgs>) {
        using Strike = StrikeArgs;
        builder.field(
            "event", own<A>(&Strike::event),
            schema::integerOf<int>().min(1).doc("Solo a dry event from music.check, 1-based."));
        builder.field("key", own<A>(&Strike::key),
                      schema::integerOf<int>().min(0).max(127).doc(
                          "Try a MIDI key on one named instrument, even without a phrase."));
        builder.field("word", own<A>(&Strike::word),
                      schema::string().maxLength(32).doc(
                          "With key or event, audition one of the instrument's words. An empty "
                          "string removes the word for this audition. Other turns stay."));
        builder.field("velocity", own<A>(&Strike::velocity),
                      schema::number().min(0).max(1).doc("Strike velocity with key, default 1."));
        builder.field(
            "pressure", own<A>(&Strike::pressure),
            schema::number().min(0).max(1).doc(
                "Constant finger pressure with key, 0..1. Default 0. See instrument_keyboard."));
        builder.field("hold", own<A>(&Strike::hold),
                      schema::number().min(.01).max(8).doc(
                          "Seconds to hold key before release, default 0.35."));
    }
    if constexpr (operation == Operation::Trace) {
        builder
            .field("bins", &A::bins,
                   schema::integerOf<int>().min(0).max(128).doc(
                       "Waveform bins per stage. Each gives minimum, maximum and first sample."))
            .defaultValue(0);
        builder
            .field("seconds", &A::seconds,
                   schema::number().min(0).doc("Read each stage this many seconds after note-on."))
            .defaultValue(0.);
        builder
            .field("window_seconds", &A::windowSeconds,
                   schema::number().min(0).doc(
                       "With bins, zoom in around seconds. Zero shows the full strike. "
                       "Levels always measure the full strike."))
            .defaultValue(0.);
        builder
            .field(
                "detail", &A::detail,
                schema::boolean().doc("Show all operations, including constants and arithmetic."))
            .defaultValue(false);
        builder
            .field("connections", &A::connections,
                   schema::boolean().doc(
                       "Show the sources and knobs feeding each input and where the output goes. "
                       "Follow a step with detail:true and first set to that step."))
            .defaultValue(false);
        builder
            .field("first", &A::first,
                   schema::integerOf<int>().min(1).max(1024).doc("First row in the path, from 1."))
            .defaultValue(1);
        builder
            .field("limit", &A::limit,
                   schema::integerOf<int>().min(1).max(64).doc(
                       "Rows to return. Use next for another page."))
            .defaultValue(16);
    }
    if constexpr (operation == Operation::Preview) {
        builder
            .field("mix", &A::mix,
                   schema::boolean().doc("Audition in the arrangement on item, track or new_track. "
                                         "Always on for a lane."))
            .defaultValue(false);
        builder.field(
            "tap", &A::tap,
            schema::string().minLength(1).maxLength(48).doc(
                "Hear a stage id with listen true from music.trace for this event or key."));
        builder.field("without", &A::without,
                      schema::string().minLength(1).maxLength(48).doc(
                          "Omit a sum input by its mute address or skip a stage with bypass true. "
                          "From music.trace."));
        using Swap = StageSwap;
        using Level = music::HarmonicLevel;
        auto level =
            schema::object<Level>("music_harmonic_level")
                .field("harmonic", &Level::harmonic,
                       schema::integerOf<int>().min(1).max(64).doc("1 is the fundamental."))
                .field("level", &Level::level,
                       schema::number().min(0).max(1.e6).doc(
                           "Linear amplitude. Keeps phase or starts a silent harmonic as a sine."))
                .build();
        builder.field("swap", &A::swap,
                      schema::object<Swap>("music_swap")
                          .field("stage", &Swap::stage,
                                 schema::string().minLength(1).maxLength(48).doc(
                                     "Stage id from music.trace on this event or key."))
                          .field("op", &Swap::op,
                                 schema::string().minLength(1).maxLength(16).doc(
                                     "An alternative from that stage, or harmonics with levels. "
                                     "Hear the new strike. "
                                     "Returns stage_edit with a checked patch and all affected "
                                     "instruments and note count."))
                          .field("levels", &Swap::levels,
                                 schema::arrayOf(level).minItems(1).maxItems(64).doc(
                                     "Only for harmonics. Set each chosen harmonic once in a "
                                     "literal list of weights. Omitted harmonics stay as written."))
                          .build());
        builder.field("preview", &A::preview).defaultValue(true);
        builder.field("include_audio", &A::includeAudio);
        builder
            .field("loop", &A::loop,
                   schema::boolean().doc("Repeat an in-memory audition until stopped or replaced."))
            .defaultValue(false);
        builder
            .field("play", &A::play,
                   schema::boolean().doc(
                       "Audition in memory on the running device. No file or inline data."))
            .defaultValue(false);
    }
    builder.field("job", own<A>(&Code::job)).defaultValue(false);
    return builder;
}

// The commands that take each member. An agent that sends a member to the
// wrong command is told where it belongs.
using Owners = std::map<std::string, std::vector<std::string>>;
template <class A>
void collectOwners(Owners& owners) {
    const auto schema = members<A>().build().jsonSchema();
    for (const auto& member : schema.find("properties")->asObject())
        owners[member.key].push_back(commandName(A::kOperation));
}
const Owners& owners() {
    static const Owners all = [] {
        Owners o;
        collectOwners<CheckArgs>(o);
        collectOwners<TraceArgs>(o);
        collectOwners<PreviewArgs>(o);
        collectOwners<WriteArgs>(o);
        collectOwners<InstrumentArgs>(o);
        collectOwners<AutomateArgs>(o);
        return o;
    }();
    return all;
}
}  // namespace

template <class A>
schema::Schema<A> argsSchema() {
    auto builder = members<A>();
    const auto mine = builder.build().jsonSchema();
    const auto& properties = *mine.find("properties");
    for (const auto& [member, commands] : owners()) {
        if (properties.find(member)) continue;
        std::string where;
        for (std::size_t i = 0; i < commands.size(); ++i)
            where += (i == 0 ? "" : i + 1 == commands.size() ? " or " : ", ") + commands[i];
        builder.elsewhere(member, member + " belongs to " + where);
    }
    return builder.build();
}
template schema::Schema<CheckArgs> argsSchema();
template schema::Schema<TraceArgs> argsSchema();
template schema::Schema<PreviewArgs> argsSchema();
template schema::Schema<WriteArgs> argsSchema();
template schema::Schema<InstrumentArgs> argsSchema();
template schema::Schema<AutomateArgs> argsSchema();
}  // namespace supple::engine::music_code

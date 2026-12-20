// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Music programs read an immutable snapshot. Only the final publication
// changes the project. The GUI uses the background form of these actions.
#include <algorithm>
#include <cmath>
#include <variant>
#include "music_automation.h"
#include "music_library.h"
#include "music_list.h"
#include "music_mix.h"
#include "music_module.h"
#include "music_publish.h"
#include "music_rack_destination.h"
#include "music_request.h"
#include "music_trace.h"
#include "preview_file.h"
#include "supple/cmd/inline_audio.h"
#include "supple/engine/music_results.h"
#include "supple/model/follow.h"
#include "supple/model/schemas.h"

namespace supple::engine {
namespace {
using music_code::Request;
using Value = json::Value;
namespace mr = music_results;

using music_code::musicItem;
using music_code::Operation;
using music_code::request;
using music_code::ScoreSpec;
namespace mc = music_code;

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
    if constexpr (kHas<A, mc::VoiceArgs>)
        out +=
            "Code comes from source or library, or the voice of fx or voice_file. Source "
            "replaces a voice's code. A voice takes no library program";
    else
        out += "Code comes from source or library";
    out += kHas<A, mc::ItemArgs> ? ", or the saved recipe of item or automation_item. "
                                 : ", or the saved recipe of automation_item. ";
    out += "patch revises that code. ";
    if constexpr (std::is_same_v<A, mc::CheckArgs>)
        out += "Choose at most one of item, env and automation_item. ";
    if constexpr (std::is_same_v<A, mc::PreviewArgs>)
        out +=
            "Choose at most one of item, track, new_track, env and automation_item. track and "
            "new_track need mix. A lane is always mixed. ";
    if constexpr (std::is_same_v<A, mc::WriteArgs>)
        out +=
            "Choose one of item for another take, track for a new item, new_track, or rack for "
            "notes a rack's Notes module plays (with new_track: on a new routed channel). ";
    if constexpr (std::is_same_v<A, mc::AutomateArgs>)
        out += "Choose env for a new drawing or automation_item to regenerate one. ";
    if constexpr (kHas<A, mc::LaneArgs>) {
        out += "automation_item owns its name, start and length";
        out += kHas<A, mc::ItemArgs> ? ", as item does. " : ". ";
    } else if constexpr (kHas<A, mc::ItemArgs>) {
        out += "item owns its track, start and length. ";
    }
    out += "Give position or bar, not both. ";
    if constexpr (kHas<A, mc::StrikeArgs>)
        out +=
            "Strike one event, or one key with optional instrument, velocity, pressure and hold"
            "; word goes with either. ";
    if constexpr (std::is_same_v<A, mc::TraceArgs>) out += "A trace needs a strike. ";
    if constexpr (std::is_same_v<A, mc::PreviewArgs>)
        out +=
            "key and the listening choices tap, without and swap need a dry preview: no mix "
            "or lane. Choose at most one of them, with event or key. loop needs play. "
            "include_audio goes with neither play nor job. ";
    if constexpr (kHas<A, mc::MidiArgs>) out += "code_lanes needs edits=keep. ";
    if constexpr (std::is_same_v<A, mc::WriteArgs>)
        out +=
            "A background or extended profile needs job. item keeps the profile its take was "
            "written under unless profile is given. ";
    else if constexpr (kHas<A, mc::ProfileArgs>)
        out += std::is_same_v<A, mc::PreviewArgs>
                   ? "A background or extended profile needs job, and no mix or lane. "
                   : "A background or extended profile needs job and no lane. ";
    if constexpr (std::is_same_v<A, mc::InstrumentArgs>)
        out +=
            "target fx needs fx and fx_hash and no item. path goes with target file, "
            "copy_notes with target track, rack and instrument with target rack. ";
    out.pop_back();
    return out;
}

// Members of other score commands. An agent that sends one is told where it belongs.
using Owners = std::map<std::string, std::vector<std::string>>;

template <class A>
schema::Schema<A> argsSchema(const Owners* owners = nullptr) {
    using Code = mc::CodeArgs;
    constexpr auto operation = A::kOperation;
    auto builder = schema::object<A>("music_args");
    builder.doc(choices<A>());
    builder.field("source", own<A>(&Code::source),
                  schema::string()
                      .minLength(1)
                      .maxLength(music::kSourceBytes)
                      .doc("Lua score. Example: play(sine(pitch)*decay(.2),0,'A4',1)"));
    builder.field("patch", own<A>(&Code::patch),
                  schema::arrayOf(music_code::replacementSchema())
                      .minItems(1)
                      .maxItems(32)
                      .doc("Non-overlapping changes to the original program. Preserve compatible "
                           "control settings."));
    builder.field("expect_hash", own<A>(&Code::expectHash),
                  schema::string().pattern(
                      "^sha256:[a-f0-9]{64}$",
                      "The recipe_hash from music.get. Refuse if the saved recipe changed."));
    if constexpr (kHas<A, mc::MidiArgs>) {
        builder.field("edits", own<A>(&mc::MidiArgs::edits),
                      schema::string().pattern(
                          "^(keep|leave)$",
                          "keep piano-roll changes or leave them on the previous take (default)"));
        builder.field("code_lanes", own<A>(&mc::MidiArgs::codeLanes),
                      schema::arrayOf(schema::string().minLength(1).maxLength(32))
                          .minItems(1)
                          .maxItems(4096)
                          .doc("With edits=keep, use the program's version of these MIDI lanes. "
                               "Give lane IDs from midi_lanes, such as ch1:cc64 for the pedal."));
        builder.field(
            "expect_midi_hash", own<A>(&mc::MidiArgs::expectMidiHash),
            schema::string().pattern("^sha256:[a-f0-9]{64}$",
                                     "midi_hash from music.get to guard the current performance"));
    }
    builder.field("library", own<A>(&Code::library),
                  schema::string().minLength(1).maxLength(96).doc(
                      "A saved program name instead of source. Choose material with input."));
    builder.field("library_hash", own<A>(&Code::libraryHash),
                  schema::string().pattern("^sha256:[a-f0-9]{64}$",
                                           "the expected hash of the named program"));
    if constexpr (kHas<A, mc::VoiceArgs>) {
        using Voice = mc::VoiceArgs;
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
    if constexpr (kHas<A, mc::ItemArgs>)
        builder.field("item", own<A>(&mc::ItemArgs::item),
                      idArg("it", "an item with music on its active take"));
    if constexpr (kHas<A, mc::LaneArgs>) {
        builder.field("env", own<A>(&mc::LaneArgs::env),
                      idArg("en", "An existing lane for a new drawing."));
        builder.field("automation_item", own<A>(&mc::LaneArgs::automation),
                      idArg("ai", "Regenerate this automation item."));
        builder
            .field(
                "cover", own<A>(&mc::LaneArgs::cover),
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
    if constexpr (kHas<A, mc::StrikeArgs>)
        builder.field("instrument", own<A>(&mc::StrikeArgs::instrument),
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
    if constexpr (kHas<A, mc::TrackArgs>) {
        builder
            .field("new_track", own<A>(&mc::TrackArgs::newTrack),
                   schema::boolean().doc("Use a new channel for this performance."))
            .defaultValue(false);
        builder.field("track", own<A>(&mc::TrackArgs::track),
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
    if constexpr (kHas<A, mc::StrikeArgs>) {
        using Strike = mc::StrikeArgs;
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
        using Swap = music_code::StageSwap;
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
    if constexpr (kHas<A, mc::ProfileArgs>)
        builder.field(
            "profile", own<A>(&mc::ProfileArgs::profile),
            schema::enumeration<music::Profile>({{music::Profile::Interactive, "interactive"},
                                                 {music::Profile::Background, "background"},
                                                 {music::Profile::Extended, "extended"}})
                .doc(operation == Operation::Write
                         ? "Limits for a job (default interactive, or for item the take's saved "
                           "profile). background allows about 100x the Lua, 20x the render work "
                           "and 4x the buffer memory. extended also allows items up to 300 s. "
                           "The take records it and regenerates under it."
                         : "Limits for a job (default interactive). background allows about "
                           "100x the Lua, 20x the render work and 4x the buffer memory. "
                           "extended also allows items up to 300 s. A write job can use the "
                           "same profile."));
    builder.field("job", own<A>(&Code::job)).defaultValue(false);
    if (owners) {
        const auto mine = argsSchema<A>().jsonSchema();
        const auto& properties = *mine.find("properties");
        for (const auto& [member, commands] : *owners) {
            if (properties.find(member)) continue;
            std::string where;
            for (std::size_t i = 0; i < commands.size(); ++i)
                where += (i == 0 ? "" : i + 1 == commands.size() ? " or " : ", ") + commands[i];
            builder.elsewhere(member, member + " belongs to " + where);
        }
    }
    return builder.build();
}

struct ItemRef {
    std::optional<std::string> item, automation;
};
Status oneRef(const ItemRef& ref) {
    if (ref.item.has_value() == ref.automation.has_value())
        return Error("music.destination", "choose one music item", "/item",
                     "give item or automation_item");
    return {};
}
auto refSchema() {
    return schema::object<ItemRef>("music_item")
        .field("item", &ItemRef::item, idArg("it", "a music item"))
        .field("automation_item", &ItemRef::automation, idArg("ai", "a generated automation item"))
        .build();
}
mr::Turns describeTurns(const music::Score& score, const std::vector<music::Turn>& turns) {
    mr::Turns out;
    for (const auto& t : turns) out[score.controls[t.control].name] = music_code::describeTurn(t);
    return out;
}

mr::Event describeEvent(const music::Score& score, size_t index) {
    const auto& e = score.events[index];
    mr::Event out;
    out.event = static_cast<std::int64_t>(index + 1);
    out.line = e.line;
    out.beat = e.beat;
    out.length = e.duration;
    out.pitch = e.pitch;
    out.cents = e.cents;
    out.offset = e.offset;
    out.send = e.send;
    out.gain = e.gain;
    out.pan = e.pan;
    out.velocity = e.velocity;
    out.instrument = e.instrument;
    out.startFrame = e.start;
    out.endFrame = e.end;
    if (e.column) out.column = e.column;
    if (!e.word.empty()) out.word = e.word;
    if (!e.turns.empty()) out.turn = describeTurns(score, e.turns);
    if (e.ring > 0) out.ring = e.ring;
    if (e.channel) out.channel = e.channel;
    if (e.noteIndex >= 0) out.noteIndex = e.noteIndex;
    if (e.releaseVelocity) out.releaseVelocity = e.releaseVelocity;
    if (e.byHand) out.byHand = true;
    return out;
}

mr::Keyboard describeKeyboard(const music::Keyboard& keys) {
    mr::Keyboard out{keys.gain, keys.voices, std::string(keys.response()), keys.articulation, {}};
    if (keys.pressure) out.pressure = true;
    return out;
}

// Computed buffers (ADR-0150), only for a score that made any. Every field
// depends only on the source, seed and input: peak live bytes and forced
// collections follow the Lua collector, whose timing can vary with the
// per-state string hash seed, so they stay out of answers that agents diff.
mr::Buffers describeBuffers(const music::Score& score, const music::Budget& limits) {
    const auto& stats = score.bufferStats;
    mr::Buffers out;
    for (const auto& use : score.buffers) {
        const double seconds =
            use.sampleRate > 0 ? static_cast<double>(use.frames) / use.sampleRate : 0.;
        out.played.push_back({use.line, use.frames, mr::reading(use.sampleRate),
                              mr::reading(seconds), mr::reading(use.peak), mr::reading(use.rms)});
    }
    out.created = static_cast<std::int64_t>(stats.created);
    out.work = static_cast<std::int64_t>(stats.work);
    out.workLimit = static_cast<std::int64_t>(limits.bufferWork);
    out.memoryLimit = static_cast<std::int64_t>(limits.bufferBytes);
    out.playLimit = static_cast<std::int64_t>(music::kBufferPlays);
    out.offlineOnly = !score.buffers.empty();
    if (!score.buffers.empty())
        out.live = "music.instrument refuses a voice that plays a buffer; other voices can go live";
    return out;
}

template <class Report>
Status describe(Report& out, const Request& work, const music::Score& score, music::Profile profile,
                std::optional<double> at, bool outline = false) {
    out.kind = score.midi ? "midi" : "audio";
    out.position = work.position;
    out.length = work.recipe.length;
    out.seed = work.recipe.seed;
    out.sampleRate = score.sampleRate;
    out.frames = score.frames;
    out.seconds = static_cast<double>(score.frames) / score.sampleRate;
    out.events = static_cast<std::int64_t>(score.events.size());
    for (const auto& c : score.controls)
        out.controls.push_back({c.name, c.minimum, c.maximum, c.initial, c.value, c.signal});
    out.instruments = score.instruments;
    if (!work.libraryHash.empty()) out.libraryHash = work.libraryHash;
    if (!work.recipeHash.empty()) out.recipeHash = work.recipeHash;
    if (work.item) {
        const auto& it = *work.snapshot.items.find(*work.item);
        out.itemPosition = model::itemSpan(work.snapshot, it).startBeat;
        out.itemLength = model::itemLengthBeats(work.snapshot, it);
    }
    if (work.recipe.input) {
        const auto& range = *work.recipe.input;
        const auto& media =
            work.inputMedia ? *work.snapshot.media.find(*work.inputMedia) : work.recording->media;
        auto input = mr::inputSchema().decode(music_code::describeInput(work.snapshot, range));
        if (!input) return input.error();
        input->sampleRate = media.sampleRate;
        input->channels = media.channels;
        input->seconds = range.frames / media.sampleRate;
        if (!work.sampleInput.empty()) input->selector = work.sampleInput;
        if (range.firstFrame + range.frames > media.frames) input->wrap = true;
        if (score.hitCount) input->hits = *score.hitCount;
        out.input = std::move(*input);
    }
    if (!score.buffers.empty() || score.bufferStats.created || score.bufferStats.work)
        out.buffers = describeBuffers(score, music::budgetFor(profile));
    if (work.lane) {
        auto lane = Value::object();
        music_code::describeCurve(lane, work, score, at, outline);
        return mr::readDrawing(lane, out);
    }
    if constexpr (std::is_same_v<Report, mr::Check>) {
        if (outline) {
            auto& list = out.outline.emplace();
            for (size_t i = 0; i < score.events.size() && i < 1024; ++i)
                list.push_back(describeEvent(score, i));
            if (score.midi) {
                auto& points = out.midiOutline.emplace();
                for (const auto& c : score.midi->controls) {
                    if (points.size() >= 1024) break;
                    points.push_back({music::controllerLane(c),
                                      static_cast<double>(c.tick) / score.midi->ppq, c.channel + 1,
                                      music::controlKindName(c.kind), static_cast<int>(c.number),
                                      c.value});
                }
            }
        }
        if (at) {
            const auto [frame, beat] = music_code::sourceLocation(work, score, *at);
            out.sourceBeat = beat;
            out.sourceFrame = frame;
            auto& active = out.active.emplace();
            int count = 0;
            for (size_t i = 0; i < score.events.size(); ++i) {
                const auto& e = score.events[i];
                if (frame < e.start || frame >= e.end) continue;
                if (++count > 64) continue;
                active.push_back(describeEvent(score, i));
            }
            out.activeCount = count;
        }
    }
    return {};
}

struct Output {
    // music.check, music.preview and music.trace encode through their schema.
    std::variant<std::monostate, mr::Check, mr::Preview, mr::Trace> typed;
    mr::Common common;
    std::optional<music_code::Performance> performance;
    std::optional<music_code::CurveCommit> curve;
    std::optional<PreparedAudition> audition;
    std::optional<music_code::Live> live;
};

void levels(mr::Preview& report, const audio::AudioData& sound) {
    double peak = 0;
    for (const auto& channel : sound.channels)
        for (float x : channel) peak = std::max(peak, std::abs(static_cast<double>(x)));
    report.peak = peak;
    const bool reference = !report.mix && report.kind == "midi";
    report.referenceVoice = reference;
    if (reference) report.referenceControllers = std::vector<std::string>{"sustain"};
}

using Cancelled = std::function<bool()>;

// A compiled program with the members every score operation reports.
struct Compiled {
    music::Program program;
    music::StageEdit stageEdit;
    Output output;
};

Result<Compiled> compiled(Request& work, const ScoreSpec& spec, Operation op,
                          const Cancelled& cancelled, std::optional<Error>* refusal = nullptr) {
    music::StageEdit stageEdit;
    auto program = music_code::compileScore(work, spec, op, cancelled, &stageEdit, refusal);
    if (!program) return program.error();
    const auto& score = program->score();
    Output output;
    auto& common = output.common;
    int turned = 0, clamped = 0;
    for (const auto& event : score.events) {
        if (event.turns.empty()) continue;
        ++turned;
        if (std::any_of(event.turns.begin(), event.turns.end(),
                        [](const music::Turn& t) { return t.clamped; }))
            ++clamped;
    }
    if (turned) common.turns = mr::TurnCount{turned, clamped};
    if (score.midi) {
        common.midiControls = static_cast<std::int64_t>(score.midi->controls.size());
        auto& lanes = common.midiLanes.emplace();
        for (const auto& lane : score.midiLanes)
            lanes.push_back({lane.id,
                             !lane.byHand  ? "code"
                             : lane.events ? "played"
                                           : "cleared",
                             static_cast<std::int64_t>(lane.events), lane.codeChanged,
                             lane.playerChanged, static_cast<std::int64_t>(lane.playedEvents),
                             static_cast<std::int64_t>(lane.codeEvents)});
    }
    if (score.edits) {
        const auto& kept = *score.edits;
        common.edits = mr::KeptEdits{kept.removed,
                                     kept.added,
                                     kept.absorbed,
                                     kept.codeNotes,
                                     kept.unchanged,
                                     static_cast<double>(score.midi->length) / score.midi->ppq,
                                     static_cast<std::int64_t>(score.midi->controls.size()),
                                     static_cast<std::int64_t>(score.midi->sysex.size())};
    }
    if (spec.patch) {
        auto dropped = mr::droppedSchema().decode(music_code::droppedControls(work, score));
        if (!dropped) return dropped.error();
        if (!dropped->empty()) common.controlsDropped = std::move(*dropped);
    }
    return Compiled{std::move(*program), std::move(stageEdit), std::move(output)};
}

template <class Report>
void describeKey(Report& report, const music::Score& score, const music::KeyPress& key) {
    report.kind = "audio";
    report.key = key.key;
    report.hold = key.hold;
    report.velocity = key.velocity;
    const auto& name = key.instrument.empty() ? score.instruments.front() : key.instrument;
    report.instrument = name;
    const auto& keys = score.keyboards.at(name);
    report.keyboard = describeKeyboard(keys);
    if (keys.pressure) report.pressure = key.pressure;
    if (!key.word.empty()) {
        report.word = key.word;
        report.turn = describeTurns(score, score.instrumentWords.at(name).at(key.word));
    }
}

Result<Output> run(Request& work, const mc::AutomateArgs&, const ScoreSpec& spec,
                   const Cancelled& cancelled = {}) {
    auto c = compiled(work, spec, Operation::Automate, cancelled);
    if (!c) return c.error();
    auto drawing = music_code::drawCurve(work, c->program.score());
    if (!drawing) return drawing.error();
    c->output.curve = std::move(*drawing);
    return std::move(c->output);
}

Result<Output> run(Request& work, const mc::WriteArgs&, const ScoreSpec& spec,
                   const Cancelled& cancelled = {}) {
    auto c = compiled(work, spec, Operation::Write, cancelled);
    if (!c) return c.error();
    SUPPLE_TRY(music_code::rackPlaysNotes(work, c->program.score()));
    auto performance = music_code::stageTake(work, c->program, cancelled);
    if (!performance) return performance.error();
    c->output.performance = std::move(*performance);
    return std::move(c->output);
}

Result<Output> run(Request& work, const mc::InstrumentArgs& args, const ScoreSpec& spec,
                   const Cancelled& cancelled = {}) {
    auto c = compiled(work, spec, Operation::Instrument, cancelled);
    if (!c) return c.error();
    const auto& program = c->program;
    const auto& recipe = work.recipe;
    auto live = music_code::prepareLive(program, args.instrument.value_or(""), args.target,
                                        args.copyNotes, recipe.length);
    if (!live) return live.error();
    if (args.rack) live->rack = *args.rack;
    if (args.target == "fx") SUPPLE_TRY(music_code::prepareRevision(work, program.score(), *live));
    if (args.target == "track" || args.target == "library" || args.target == "fx" ||
        args.target == "rack") {
        auto code = music::voiceSource(program, live->instrument.name);
        auto origin = code ? music_code::prepareOrigin(work.scriptDir, live->instrument,
                                                       std::move(*code), cancelled)
                           : Result<std::string>(code.error());
        if (origin)
            live->origin = std::move(*origin);
        else if (args.target == "fx" || origin.error().code == "job.cancelled")
            return origin.error();
        else
            live->warnings.push_back("Keep the original score to edit this instrument. " +
                                     origin.error().message);
    }
    if (args.target == "file") {
        auto code = music::voiceSource(program, live->instrument.name);
        if (!code) return code.error();
        auto file = music_code::encodeVoiceFile(*args.path, live->instrument, std::move(*code),
                                                recipe.seed, live->material, cancelled);
        if (!file) return file.error();
        live->file = std::move(*file);
    }
    c->output.live = std::move(*live);
    return std::move(c->output);
}

// Why a write or render under `profile` refuses a score that the profile
// evaluates but cannot render: its length, its render work, its render
// memory, or no notes. The messages match the ones a write or preview returns.
std::optional<Error> renderRefusal(const music::Program& program, music::Profile profile) {
    const auto& score = program.score();
    const auto& limits = music::budgetFor(profile);
    const auto frames = limits.maxFrames(score.sampleRate);
    if (score.frames < 1 || score.frames > frames)
        return Error("music.length",
                     "a performance needs 1.." + std::to_string(frames) + " audio frames",
                     "/length",
                     score.midi ? "write the MIDI take, or shorten the item to preview its sound"
                                : "split long performances into shorter items");
    if (score.work > limits.renderWork) {
        auto error = Error("music.limit",
                           "score needs " + std::to_string(score.work) + " node samples (limit " +
                               std::to_string(limits.renderWork) + ")",
                           "/source",
                           "compare voice_costs, then shorten notes, releases or oneshot lengths, "
                           "or simplify the busiest voices");
        if (!score.costs.empty()) {
            const auto& first = score.costs.front();
            error.message +=
                ". " +
                (first.instrument.empty() ? "voice at line " + std::to_string(first.line)
                                          : first.instrument) +
                " uses " + std::to_string(first.samples);
            error.loc = SourceLoc{first.line, 1};
        }
        return error;
    }
    if (limits.renderBytes) {
        const auto memory = music::renderMemory(program);
        if (memory > limits.renderBytes)
            return Error("music.limit",
                         "the render needs " + std::to_string(memory / music::kMiB) +
                             " MiB (limit " + std::to_string(limits.renderBytes / music::kMiB) +
                             " MiB in the " + std::string(music::profileName(profile)) +
                             " profile)",
                         "/length", "shorten the item or lower the project sample rate");
    }
    if (score.events.empty() && !score.midi)
        return Error("music.empty", "the score schedules no events", "/source",
                     "call play(signal,0,'C4',1), emit(signal,0,1) or note(0,'C4',1)");
    return std::nullopt;
}

Result<Output> run(Request& work, const mc::CheckArgs& args, const ScoreSpec& spec,
                   const Cancelled& cancelled = {}) {
    // Under a larger profile, why Interactive refuses the score, if it does.
    std::optional<Error> refusal;
    auto c = compiled(work, spec, Operation::Check, cancelled, &refusal);
    if (!c) return c.error();
    const auto& score = c->program.score();
    mr::Check report;
    SUPPLE_TRY(describe(report, work, score, spec.profile, args.at, args.outline));
    if (args.includeSource) report.source = work.recipe.source;
    if (score.report.size()) {
        report.report = score.report;
        if (score.curve.empty() && score.events.empty() && score.instruments.empty())
            report.kind = "analysis";
    }
    report.liveNodeLimit = static_cast<std::int64_t>(music::kLiveNodeLimit);
    for (const auto& [name, count] : score.instrumentNodes)
        report.instrumentNodes[name] = static_cast<std::int64_t>(count);
    if (!score.keyboards.empty()) {
        auto& keyboards = report.instrumentKeyboard.emplace();
        for (const auto& [name, keys] : score.keyboards) keyboards[name] = describeKeyboard(keys);
    }
    if (!score.instrumentWords.empty()) {
        auto& vocabularies = report.instrumentWords.emplace();
        for (const auto& [name, words] : score.instrumentWords)
            for (const auto& [word, turns] : words)
                vocabularies[name][word] = describeTurns(score, turns);
    }
    if (!score.instrumentMaterial.empty()) report.instrumentMaterial = score.instrumentMaterial;
    if (!score.instrumentKeys.empty()) report.instrumentKeys = score.instrumentKeys;
    report.nodeSamples = static_cast<std::int64_t>(score.work);
    // Always the limits of an interactive write, whatever profile this check
    // ran under; profile_renderable describes a write job under its profile.
    report.renderBudget = static_cast<std::int64_t>(music::kWorkLimit);
    report.renderable = !refusal && score.work <= music::kWorkLimit &&
                        score.frames <= music::kMaxFrames && (!score.events.empty() || score.midi);
    // An interactive check's reply is unchanged: its own errors say why.
    if (spec.profile != music::Profile::Interactive) {
        const auto blocked = [](const Error& why) {
            return mr::Blocked{why.code, why.message, why.hint,
                               why.loc ? std::optional<int>(why.loc->line) : std::nullopt};
        };
        report.profile = std::string(music::profileName(spec.profile));
        if (!report.renderable) {
            const auto why =
                refusal ? refusal : renderRefusal(c->program, music::Profile::Interactive);
            report.refusal = blocked(
                why.value_or(Error("music.empty", "the score schedules no events", "/source")));
        }
        // What a write job under this profile would do (ADR-0154).
        const auto mine = renderRefusal(c->program, spec.profile);
        report.profileRenderable = !mine;
        report.profileRenderBudget =
            static_cast<std::int64_t>(music::budgetFor(spec.profile).renderWork);
        if (mine) report.profileRefusal = blocked(*mine);
    }
    for (const auto& cost : score.costs) {
        if (report.voiceCosts.size() == 32) break;
        report.voiceCosts.push_back({cost.instrument, cost.line, cost.events,
                                     static_cast<std::int64_t>(cost.nodes),
                                     static_cast<std::int64_t>(cost.samples)});
    }
    c->output.typed = std::move(report);
    return std::move(c->output);
}

Result<Output> run(Request& work, const mc::TraceArgs& args, const ScoreSpec& spec,
                   const Cancelled& cancelled = {}) {
    auto c = compiled(work, spec, Operation::Trace, cancelled);
    if (!c) return c.error();
    const auto& score = c->program.score();
    const auto& source = work.recipe.source;
    auto path = music::trace(c->program, spec.traced(), args.bins, args.seconds, cancelled,
                             args.windowSeconds);
    if (!path) return path.error();
    auto report = music_code::describePath(*path, args.detail, args.first, args.limit,
                                           args.connections ? &score : nullptr, source);
    // The shared line reader takes the lines of a page of stages.
    auto page = Value::object({{"stages", Value::array()}});
    for (const auto& stage : report.stages)
        page["stages"].push_back(Value::object({{"line", stage.line}}));
    music_code::explainLines(page, source);
    for (const auto& line : page["lines"].asObject())
        report.lines[line.key] = line.value.asString();
    if (page.find("lines_omitted")) report.linesOmitted = true;
    if (!work.recipeHash.empty()) report.recipeHash = work.recipeHash;
    if (!work.libraryHash.empty()) report.libraryHash = work.libraryHash;
    if (const auto* key = spec.key())
        describeKey(report, score, *key);
    else
        report.solo = describeEvent(score, spec.event()->event - 1);
    c->output.typed = std::move(report);
    return std::move(c->output);
}

Result<Output> run(Request& work, const mc::PreviewArgs& args, const ScoreSpec& spec,
                   const Cancelled& cancelled = {}) {
    auto c = compiled(work, spec, Operation::Preview, cancelled);
    if (!c) return c.error();
    const auto& program = c->program;
    const auto& score = program.score();
    const auto* event = spec.event();
    const auto* key = spec.key();
    mr::Preview report;
    SUPPLE_TRY(describe(report, work, score, spec.profile, {}));
    const auto replacement = [](const auto& edit) {
        return std::vector<mr::Replacement>{
            {edit.at.line, edit.at.column, edit.before, edit.after}};
    };
    if (std::holds_alternative<mc::StageSwap>(spec.listen)) {
        const auto& stageEdit = c->stageEdit;
        report.stageEdit =
            mr::StageEdit{replacement(stageEdit), stageEdit.events, stageEdit.instruments};
    }
    if (score.wordEdit) {
        const auto& edit = *score.wordEdit;
        auto& word = report.wordEdit.emplace();
        if (!edit.reason.empty()) {
            word.reason = edit.reason;
        } else {
            word.patch = replacement(edit);
            auto& events = word.events.emplace();
            for (auto i : edit.events) events.push_back(static_cast<int>(i + 1));
        }
    }
    auto hear = [&]() -> Result<audio::AudioData> {
        if (work.mix) {
            auto mixed = Value::object();
            auto sound = music_code::mixPreview(work, program, mixed, cancelled);
            if (sound) SUPPLE_TRY(mr::readMix(mixed, report));
            return sound;
        }
        const auto* tap = std::get_if<mc::Tap>(&spec.listen);
        const auto* without = std::get_if<mc::Without>(&spec.listen);
        if (tap || without) {
            auto heard = music::compare(program, spec.traced(),
                                        tap ? music::Listen::Tap : music::Listen::Without,
                                        tap ? tap->stage : without->address, cancelled);
            if (!heard) return heard.error();
            if (tap)
                report.tap = tap->stage;
            else
                report.without = without->address;
            report.listenGainDb = 20. * std::log10(heard->gain);
            report.dcRemoved = heard->dcRemoved;
            if (key) describeKey(report, score, *key);
            return std::move(heard->audio);
        }
        if (event) return music::renderEvent(program, event->event - 1, cancelled);
        if (!key) return music::render(program, cancelled);
        auto sound = music::renderKey(program, *key, cancelled);
        if (!sound) return sound.error();
        describeKey(report, score, *key);
        return sound;
    };
    auto sound = hear();
    if (!sound) return sound.error();
    if (event) report.solo = describeEvent(score, event->event - 1);
    if (spec.strike) {
        report.frames = static_cast<std::int64_t>(sound->frames());
        report.seconds = sound->seconds();
    }
    levels(report, *sound);
    auto& output = c->output;
    if (args.play) {
        auto ready =
            prepareAudition(std::move(*sound), work.deviceRate, work.auditionFrames, args.loop);
        if (!ready) return ready.error();
        if (!key)
            ready->info.scoreBeatAt = music_code::scoreClock(
                work, score, event ? std::optional<int>(event->event) : std::nullopt);
        output.audition = std::move(*ready);
        report.loop = args.loop;
        output.typed = std::move(report);
        return std::move(output);
    }
    auto file = writePreviewFile(work.previews, Value::object(), *sound, args.preview, cancelled);
    if (!file) return file.error();
    SUPPLE_TRY(mr::readFile(*file, report));
    output.typed = std::move(report);
    return std::move(output);
}

// Only an audition changes the result of a typed operation.
Result<Value> applyOutput(EngineApp& host, cmd::Dispatcher& dispatcher, const cmd::Origin& origin,
                          const Request& work, Output& output) {
    if (output.curve)
        return music_code::publishCurve(host, dispatcher, origin, work, *output.curve);
    if (output.live)
        return music_code::publishLive(host, dispatcher, origin, work, std::move(*output.live));
    if (output.audition) {
        SUPPLE_TRY(music_code::current(host, work));
        if (work.mix && host.view().version != work.snapshot.version)
            return Error("music.stale", "the mix has changed", {},
                         "preview the current arrangement again");
        if (!host.auditionCurrent(work.auditionTicket))
            return Error("music.superseded", "a newer audition or Stop superseded this preview",
                         "/play", "play again when ready");
        auto info = host.playPreparedAudition(*output.audition,
                                              "music:" + std::to_string(work.auditionTicket));
        if (!info) return info.error();
        auto& report = std::get<mr::Preview>(output.typed);
        report.audition = info->path;
        report.auditionSeconds = info->seconds;
        report.truncated = info->truncated;
    }
    if (!output.performance) return Value();
    return music_code::publish(host, dispatcher, origin, work, std::move(output.performance->edit),
                               output.performance->bytes());
}

// Members every score operation adds. A typed result has a place for each.
Result<mr::Common> provenance(const Request& work, mr::Common common) {
    if (work.partInfo) {
        auto part = mr::partSchema().decode(*work.partInfo);
        if (!part) return part.error();
        common.part = std::move(*part);
    }
    if (work.installed) {
        common.fxHash = work.installed->hash;
        if (!work.installed->warnings.empty()) common.warnings = work.installed->warnings;
    } else if (work.voiceFile)
        common.voiceHash = work.voiceFile->hash;
    return common;
}
void merge(mr::Common& into, mr::Common&& extra) {
    auto warnings = std::move(into.warnings);
    if (extra.warnings) {
        if (!warnings) warnings.emplace();
        warnings->insert(warnings->end(), extra.warnings->begin(), extra.warnings->end());
    }
    into = std::move(extra);
    into.warnings = std::move(warnings);
}

Result<Value> finish(EngineApp& host, cmd::Dispatcher& dispatcher, const cmd::Origin& origin,
                     const Request& work, Output&& output) {
    auto described = provenance(work, std::move(output.common));
    if (!described) return described.error();
    auto& common = *described;
    auto result = applyOutput(host, dispatcher, origin, work, output);
    if (!result) return result;
    return std::visit(
        [&](auto& typed) -> Result<Value> {
            using T = std::decay_t<decltype(typed)>;
            if constexpr (std::is_same_v<T, std::monostate>) {
                // A write, instrument or drawing: its publisher owns the shape.
                auto& out = *result;
                auto extra = mr::commonSchema().encode(common);
                for (auto& member : extra.asObject()) {
                    if (member.key == "warnings") {
                        if (!out.find("warnings")) out["warnings"] = Value::array();
                        for (auto& warning : member.value.asArray())
                            out["warnings"].push_back(std::move(warning));
                    } else if ((member.key != "fx_hash" && member.key != "voice_hash") ||
                               !out.find(member.key))
                        out[member.key] = std::move(member.value);
                }
                if (work.recipe.input && !out.find("input") &&
                    (out.find("take") || out.find("automation_item")))
                    out["input"] = music_code::describeInput(host.view(), *work.recipe.input);
                return std::move(out);
            } else {
                merge(typed, std::move(common));
                if constexpr (std::is_same_v<T, mr::Check>) return mr::checkSchema().encode(typed);
                if constexpr (std::is_same_v<T, mr::Preview>)
                    return mr::previewSchema().encode(typed);
                if constexpr (std::is_same_v<T, mr::Trace>) return mr::traceSchema().encode(typed);
            }
        },
        output.typed);
}
template <class A>
Result<Value> perform(const A& args, Context& ctx,
                      const std::shared_ptr<music_code::InputCache>& inputCache,
                      const std::shared_ptr<music_code::VoiceCache>& voiceCache) {
    constexpr auto op = A::kOperation;
    auto& host = app(ctx);
    auto& dispatcher = ctx.service<cmd::Dispatcher>();
    auto spec = music_code::validate(args);
    if (!spec) return spec.error();
    auto work = request(host, *spec, op);
    if (!work) return work.error();
    work->inputCache = inputCache;
    work->voiceCache = voiceCache;
    if (!args.job) {
        auto result = run(*work, args, *spec);
        if (!result) return result.error();
        std::optional<fs::path> file;
        if constexpr (op == Operation::Preview)
            if (!args.play && args.includeAudio.value_or(true))
                file = std::get<mr::Preview>(result->typed).path.value();
        auto done = finish(host, dispatcher, ctx.origin(), *work, std::move(*result));
        // The shared attachment helper adds inline_audio, which the schema describes.
        if (done && file) cmd::addInlineAudio(*done, {&*file, 1}, ctx);
        return done;
    }
    auto& jobs = ctx.service<cmd::JobManager>();
    const bool local =
        ctx.origin().type == cmd::Origin::Type::Ui && ctx.origin().client == "music" &&
        (op == Operation::Check || op == Operation::Preview || op == Operation::Trace);
    const auto job = jobs.create(local ? cmd::JobManager::Retention::Transient
                                       : cmd::JobManager::Retention::Public);
    auto cancel = jobs.cancellationFlag(job);
    host.startJob([&host, &jobs, &dispatcher, job, args, spec = std::move(*spec),
                   work = std::move(*work), origin = ctx.origin(), cancel](StopToken stop) mutable {
        (void)jobs.progress(job, .05,
                            op == Operation::Check   ? "Checking score"
                            : op == Operation::Trace ? "Tracing note"
                                                     : "Generating performance");
        if (work.mix) {
            work.mix->settings.cancelFlag = cancel;
            work.mix->settings.stopToken = stop;
        }
        auto result =
            run(work, args, spec, [&] { return stop.stop_requested() || cancel->load(); });
        if (!result) {
            if (!jobs.cancelled(job)) (void)jobs.fail(job, result.error());
            return;
        }
        if (cancel->load() || stop.stop_requested()) return;
        (void)jobs.progress(job, .95, op == Operation::Write ? "Adding take" : "Finishing");
        dispatcher.post(
            "music.complete",
            [&host, &jobs, &dispatcher, job, origin, work = std::move(work),
             result = std::move(*result)]() mutable -> Status {
                if (jobs.cancelled(job)) return {};
                auto done = finish(host, dispatcher, origin, work, std::move(result));
                if (!done) return jobs.fail(job, done.error());
                return jobs.complete(job, *done);
            },
            cmd::Dispatcher::PostKind::Edit);
    });
    return Value::object({{"job", job}});
}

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

template <class A>
void collectOwners(Owners& owners) {
    const auto schema = argsSchema<A>().jsonSchema();
    for (const auto& member : schema.find("properties")->asObject())
        owners[member.key].push_back(commandName(A::kOperation));
}

}  // namespace

void registerMusicCommands(cmd::Registry& registry) {
    music_code::registerModuleExport(registry);
    const auto inputCache = music_code::makeInputCache();
    const auto voiceCache = music_code::makeVoiceCache();
    music_code::registerExamples(registry);
    music_code::registerLibrary(registry);
    music_code::registerList(registry);
    music_code::registerRevise(registry, inputCache);
    music_code::registerCommit(registry);
    music_code::registerRevision(registry);
    music_code::registerTransfer(registry);
    music_code::registerCurveCommit(registry);
    Owners owners;
    collectOwners<music_code::CheckArgs>(owners);
    collectOwners<music_code::TraceArgs>(owners);
    collectOwners<music_code::PreviewArgs>(owners);
    collectOwners<music_code::WriteArgs>(owners);
    collectOwners<music_code::InstrumentArgs>(owners);
    collectOwners<music_code::AutomateArgs>(owners);
    const auto add = [&](auto type) {
        using A = typename decltype(type)::type;
        constexpr auto op = A::kOperation;
        const bool previewing = op == Operation::Preview, writing = op == Operation::Write;
        Command<A, Value> command(commandName(op), Kind::Action);
        command.args = argsSchema<A>(&owners);
        if (op == Operation::Check) command.result = mr::checkReply();
        if (op == Operation::Preview) command.result = mr::previewReply();
        if (op == Operation::Trace) command.result = mr::traceReply();
        command.tags = {"music", "code"};
        command.description =
            "A Lua 5.4 score in a fresh state. See guides/music-code.md. Give source and "
            "optionally "
            "length (quarter beats, default 4), seed, controls by name and bar or position. "
            "Use library instead of source to copy a saved program and recall compatible "
            "settings, with explicit arguments taking priority. Or "
            "give item for its active music take. The full saved period uses the current "
            "tempo and harmony at the source origin, before trimming and looping. With unchanged "
            "source, controls override the saved values. New source starts from its own defaults. "
            "For long scores set job true and follow the job id with job.get. ";
        command.errors = {
            {"music.*", "invalid program, timing, target or signal",
             "check the source line, controls and the available item span"},
            {"job.cancelled", "a background render was cancelled", "run again when ready"}};
        if (op == Operation::Automate) {
            command.summary =
                "Draw or regenerate an editable automation item from a music program.";
            command.tags.push_back("automation");
            command.description =
                "Give env for an active mixer lane with an underlying point, "
                "source or library, position or bar and length in beats. Or give automation_item "
                "to regenerate that drawing. Pass its recipe_hash from music.get as expect_hash "
                "to guard against another author's edits. Use curve(beat,value,shape) in the "
                "lane's units, "
                "base(beat) for the underlying value, and control for adjustable settings. "
                "Use music.check with the same target to see the points and any write "
                "restrictions. "
                "An item masks the lane over its span. A varying lane needs cover true. "
                "Never overwrites hand edits, a pool or another drawing. One undo step.";
            command.examples = {
                {"Dip a fader for one bar",
                 j(R"json({"env":"en_1","source":"curve(0,base(0),'slow') curve(2,-6,'slow') curve(4,base(4))"})json"),
                 Value("<any>"), "music_lane"}};
        } else if (op == Operation::Instrument) {
            command.summary = "Turn a Music Code voice into a playable track or rack instrument.";
            command.description +=
                "target source (default) returns checked DSP text. library installs a distinct "
                "script without replacing edits. track also adds a new channel with this "
                "instrument. rack adds a plugin module playing the named instrument to rack, "
                "returning its ports and the cable ends of its knobs, in one undo step. "
                "fx revises that channel or rack module in one undo step. Pass fx and fx_hash from "
                "music.check. Patch its current voice or give source with the desired settings. "
                "Connected parameters must keep their name, key and range. "
                "copy_notes adds editable MIDI on a new track, folding gain "
                "into velocity. Each note keeps its knob turns. The channel and notes undo "
                "together. The library script stays. "
                "Only connected knobs become parameters. The player keeps by_key maps, formant, "
                "harmonics, resonate, travel, wrap and stereo signals. A formant band costs 16 "
                "nodes per channel. A harmonic series costs 2 plus half its length rounded up. "
                "cycle captures weights in the voice. Only sample needs the original recording. "
                "Nonzero sample offsets cannot be copied as MIDI. "
                "Echo, room and event pans stay in "
                "the original score. Track creation requires Script Player. A voice reading "
                "sample() reports requires_material. Installation saves the selected interval "
                "beside the script and returns its local path in properties.material. "
                "A new track stores sample_input in the patch. Pass it as input to borrow the "
                "recording independently. "
                "file creates a portable instrument at path, including the selected recording "
                "when sampled, with no library or project edit.";
            command.examples = {
                {"Get DSP for an instrument without writing files",
                 j(R"json({"source":"instrument('Glass',sine(pitch)*decay(.35))"})json"),
                 Value("<any>"), "empty"}};
            command.errors.push_back({"music.player", "Script Player did not list the script",
                                      "check the plug-in search path"});
        } else if (writing) {
            command.exposure = cmd::Exposure::McpTool;
            command.summary = "Compose and synthesize audio or MIDI items with Lua Music Code.";
            command.mcpHint =
                "Give source, length in quarter beats (default 4) and track or new_track:true. "
                "Use item instead for another take. emit() produces audio. note() writes MIDI "
                "that needs an instrument or rack to sound. See music.examples, music.check and "
                "music.preview. Use music.instrument to turn a compatible named voice into a "
                "playable track or rack instrument.";
            command.description +=
                "Give track for a new item, new_track true to make its channel too, or item for "
                "another take. "
                "Earlier takes and their FX stay available. One undo step. Audio uses a stereo "
                "float WAV. note() creates editable MIDI and needs a track instrument for "
                "playback, or give rack to write for its Notes module. If needed this creates "
                "a routed channel in the same undo step. A job may set profile background or "
                "extended for larger scores. Check profile_renderable first. The take records "
                "its profile and a later write of the item keeps it.";
            command.examples = {
                {"Play a bell on a channel",
                 j(R"json({"track":"tr_1","source":"play(sine(pitch)*decay(.15),0,'D5',1)"})json"),
                 j(R"({"item":"it_1","take":"tk_1","source":"md_1","kind":"audio","position":0.0,"length":4.0})"),
                 "song"}};
        } else if (op == Operation::Trace) {
            command.summary = "Inspect the sound path, source lines and levels inside one note.";
            command.description +=
                "Choose one dry event by its 1-based outline number, or a test key on a named "
                "instrument. Give word to compare another gesture on that event or key. "
                "Give seconds from note-on for sample readings and bins for waveforms. "
                "Use window_seconds to see a few cycles near the cursor. "
                "Stages run from inputs to output. Read the corresponding code in lines. "
                "Set detail true for every operation, connections true to follow the wiring. "
                "Level readings precede the note gain and pan. A resonate stage measures "
                "its strike at note-on and frequency and ring at the cursor. "
                "To compare with music.preview "
                "on the same strike, give tap the id of a stage with listen true. Or give "
                "without the id of a stage with bypass true or an input's mute address. "
                "No project edit or audio file.";
            command.examples = {
                {"Hear what set the string ringing",
                 j(R"json({"source":"play(resonate(saw(pitch)*decay(.03),pitch,1.8,velocity),0,'C3',2)","event":1,"seconds":0.15})json"),
                 Value("<any>"), "empty"},
                {"Follow a strike into a resonant filter",
                 j(R"json({"source":"play(lowpass(saw(pitch),850,2),0,'D4',1)","event":1,"seconds":0.1})json"),
                 Value("<any>"), "empty"}};
        } else if (previewing) {
            command.summary = "Preview a Music Code score or instrument with inline audio.";
            command.errors.push_back({"audition.loop", "the audition would be truncated",
                                      "shorten the score or set loop false"});
            command.description =
                "No project edits. See guides/music-code.md. Length in quarter beats (default 4). "
                "Dry by default, with a neutral MIDI voice. For mix, MIDI needs a track "
                "instrument. "
                "Try a word on an event at its written touch. Check word_edit.events before "
                "applying "
                "the patch to chords or repeats. Use music.trace for tap and without. "
                "Files in renders/auditions are 48 kHz MP3 or project-rate float WAV (preview "
                "false). "
                "Peak is linear before encoding. Inline audio defaults on except with job or play. "
                "Follow jobs with job.get. Stop device playback with audition.stop.";
            command.examples = {
                {"Audition a struck sine",
                 j(R"json({"source":"emit(sine(550)*decay(.16),0,1)","length":1})json"),
                 Value("<any>"), "empty"},
                {"Tap a mapped pad",
                 j(R"json({"source":"instrument('Kit',sine(by_key({C2=110,D2=340}))*decay(.05)*oneshot(.3))","key":38,"hold":0.02})json"),
                 Value("<any>"), "empty"}};
        } else {
            command.summary = "Check Music Code, list controls and trace notes at a beat.";
            command.description +=
                "No audio render. at is a relative beat. active lists up to 64 "
                "sounding events, including release but excluding shared echo and room tails. "
                "Line and event numbers start at 1. MIDI note_index is the zero-based position "
                "in midi.notes after writing. Use phrase('1: C4:q D4:q G4:h') with play or note "
                "to read a bar of piano-roll notation. instrument_material lists voices that read "
                "the recording. instrument_keys lists playable MIDI keys for sparse by_key maps. "
                "instrument_keyboard gives each voice's starting gain, touch response and "
                "polyphony. pressure:true means it reads per-key pressure. "
                "instrument_words lists named turns per voice. Play C4:q(oh) in "
                "a phrase, or audition a key with word 'oh'. "
                "Use play(v,0,60,1,{turn={Ring=.1}}) to add .1 to a voice knob "
                "for one strike. turns counts affected events and events clamped at a knob limit. "
                "See outline or active for each knob's base, amount and value. "
                "Try a strike with music.preview and key. "
                "report(name, value) adds results under report, even "
                "with no notes. With input, try report('Chord', pitches(0)) or "
                "report('Attacks', hits(.5, .1)). Give env or automation_item to check a drawing "
                "and inspect points, lane, blocked and the value at an optional beat.";
            command.examples = {
                {"Find the first note", j(R"json({"source":"note(0,'C4',1)","at":0})json"),
                 Value("<any>"), "empty"},
                {"Follow a written bar",
                 j(R"json({"source":"note(phrase('1: C4:q D4:q G4:h'))","outline":true})json"),
                 Value("<any>"), "empty"}};
        }
        command.description +=
            " Use part with a MIDI item to read its played notes and pedal lengths via part(). "
            "A write saves those notes. Omit part to use that copy, or select the item again "
            "to update it. This works alongside an audio input. "
            "For small revisions use patch, an array of {old,new} replacements against the "
            "original text. Give line and optional byte column to disambiguate a match. "
            "An item patch keeps compatible settings the player changed. Guard it with "
            "expect_hash from music.get's recipe_hash.";
        if (op == Operation::Check || op == Operation::Write || op == Operation::Preview)
            command.description +=
                " For a generated MIDI item, edits=keep carries the player's "
                "notes and entire changed controller lanes. midi_lanes shows the owner "
                "of each lane. Return individual lanes to the program with code_lanes. "
                "A conflict stops the operation. The default, leave, "
                "keeps edits on the earlier take. Pass its midi_hash as expect_midi_hash.";
        if (op != Operation::Automate)
            command.description +=
                " Read a portable .instrument with voice_file. Check with include_source "
                "to get the Lua voice, then add play(voice, ...) to the source. Keep voice_file "
                "for its recording and guard the file with voice_hash. Or give fx to read "
                "a generated instrument on a track with its current settings. Use fx_hash "
                "to guard a later request against changes.";
        command.run = [inputCache, voiceCache](const A& args, Context& ctx) {
            return perform(args, ctx, inputCache, voiceCache);
        };
        registry.add(std::move(command));
    };
    add(std::type_identity<music_code::CheckArgs>{});
    add(std::type_identity<music_code::TraceArgs>{});
    add(std::type_identity<music_code::PreviewArgs>{});
    add(std::type_identity<music_code::WriteArgs>{});
    add(std::type_identity<music_code::InstrumentArgs>{});
    add(std::type_identity<music_code::AutomateArgs>{});
    {
        Command<ItemRef, Value> get("music.get", Kind::Query);
        get.summary = "Read the source of a take or automation item without running it.";
        get.description =
            "recipe holds the original generated length, seed and controls. length "
            "is the item's current span. Give item for a take or automation_item for a curve. "
            "modified compares the points and period, stored media identity or current MIDI "
            "against the original output hash. It ignores take FX and playback settings. "
            "Pass recipe_hash as expect_hash when changing a program. For MIDI, can_keep_edits "
            "reports whether the original notes are available. Guard the performance with "
            "midi_hash. part.status compares the saved part with its source item.";
        get.args = refSchema();
        get.errors = {
            {"music.missing", "the active take has no generator", "activate a music take"}};
        get.examples = {{"Inspect an existing score", j(R"({"item":"it_1"})"), Value("<any>"),
                         "song_with_music"}};
        get.run = [](const ItemRef& a, Context& ctx) -> Result<Value> {
            const auto s = app(ctx).view();
            SUPPLE_TRY(oneRef(a));
            auto id =
                a.automation ? music_code::generatedCurve(s, *a.automation) : musicItem(s, *a.item);
            if (!id) return id.error();
            return music_code::readScore(s, *id);
        };
        registry.add(std::move(get));
    }
    {
        Command<ItemRef, Empty> detach("music.detach", Kind::Edit);
        detach.summary = "Keep the sound, notes or automation and remove the music code.";
        detach.args = refSchema();
        detach.errors = {
            {"music.missing", "the active take has no generator", "activate a music take"}};
        detach.examples = {
            {"Detach a performance", j(R"({"item":"it_1"})"), j("{}"), "song_with_music"}};
        detach.run = [](const ItemRef& a, Context& ctx) -> Result<Empty> {
            auto& host = app(ctx);
            const auto s = host.view();
            SUPPLE_TRY(oneRef(a));
            if (a.automation) {
                SUPPLE_TRY(music_code::detachCurve(host, *a.automation));
                return Empty{};
            }
            auto id = musicItem(s, *a.item);
            if (!id) return id.error();
            SUPPLE_TRY(checkUnlocked(s, *id));
            host.txn().modify<model::Take>(*s.items.find(*id)->activeTake,
                                           [](auto& t) { t.music.reset(); });
            return Empty{};
        };
        addChecked(registry, std::move(detach));
    }
}

}  // namespace supple::engine

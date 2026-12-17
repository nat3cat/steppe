// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Music programs read an immutable snapshot. Only the final publication
// changes the project. The GUI uses the background form of these actions.
#include <algorithm>
#include <cmath>
#include "music_automation.h"
#include "music_library.h"
#include "music_list.h"
#include "music_mix.h"
#include "music_publish.h"
#include "music_request.h"
#include "music_trace.h"
#include "preview_file.h"
#include "supple/cmd/inline_audio.h"
#include "supple/model/follow.h"
#include "supple/model/schemas.h"

namespace supple::engine {
namespace {
using music_code::Request;
using Value = json::Value;

using Args = music_code::ScoreArgs;
using music_code::musicItem;
using music_code::Operation;
using music_code::request;

schema::Schema<Args> argsSchema(Operation operation) {
    auto builder = schema::object<Args>("music_args");
    builder.field("source", &Args::source,
                  schema::string().minLength(1).maxLength(65536).doc(
                      "Lua score. Example: play(sine(pitch)*decay(.2),0,'A4',1)"));
    builder.field("patch", &Args::patch,
                  schema::arrayOf(music_code::replacementSchema())
                      .minItems(1)
                      .maxItems(32)
                      .doc("Non-overlapping changes to the original program. Preserve compatible "
                           "control settings."));
    builder.field("expect_hash", &Args::expectHash,
                  schema::string().pattern(
                      "^sha256:[a-f0-9]{64}$",
                      "The recipe_hash from music.get. Refuse if the saved recipe changed."));
    if (operation == Operation::Check || operation == Operation::Preview ||
        operation == Operation::Write) {
        builder.field("edits", &Args::edits,
                      schema::string().pattern(
                          "^(keep|leave)$",
                          "keep piano-roll changes or leave them on the previous take (default)"));
        builder.field("code_lanes", &Args::codeLanes,
                      schema::arrayOf(schema::string().minLength(1).maxLength(32))
                          .minItems(1)
                          .maxItems(4096)
                          .doc("With edits=keep, use the program's version of these MIDI lanes. "
                               "Give lane IDs from midi_lanes, such as ch1:cc64 for the pedal."));
        builder.field(
            "expect_midi_hash", &Args::expectMidiHash,
            schema::string().pattern("^sha256:[a-f0-9]{64}$",
                                     "midi_hash from music.get to guard the current performance"));
    }
    builder.field("library", &Args::library,
                  schema::string().minLength(1).maxLength(96).doc(
                      "A saved program name instead of source. Choose material with input."));
    builder.field("library_hash", &Args::libraryHash,
                  schema::string().pattern("^sha256:[a-f0-9]{64}$",
                                           "the expected hash of the named program"));
    if (operation != Operation::Automate) {
        builder.field("fx", &Args::fx,
                      idArg("fx",
                            "A music instrument on a track. Read its independent voice, current "
                            "knob values, keyboard response and recording."));
        builder.field("fx_hash", &Args::fxHash,
                      schema::string().pattern("^sha256:[a-f0-9]{64}$",
                                               "Guard fx with the hash returned by music.check."));
        builder.field("voice_file", &Args::voiceFile,
                      schema::string().minLength(1).doc(
                          "Absolute path to a portable .instrument file. Reads the independent "
                          "voice and its sample. Explicit source or input overrides either."));
        builder.field("voice_hash", &Args::voiceHash,
                      schema::string().pattern("^sha256:[a-f0-9]{64}$",
                                               "Guard voice_file with the hash from music.check."));
    }
    if (operation != Operation::Automate)
        builder.field("item", &Args::item, idArg("it", "an item with music on its active take"));
    if (operation == Operation::Check || operation == Operation::Automate ||
        operation == Operation::Preview) {
        builder.field("env", &Args::env, idArg("en", "An existing lane for a new drawing."));
        builder.field("automation_item", &Args::automation,
                      idArg("ai", "Regenerate this automation item."));
        builder
            .field(
                "cover", &Args::cover,
                schema::boolean().doc(
                    "Allow an item to mask a varying envelope. Underlying points remain intact."))
            .defaultValue(false);
    }
    if (operation == Operation::Automate) {
        builder.field("name", &Args::name,
                      schema::string().maxLength(256).doc("Name for a new drawing."));
    }
    builder.field(
        "part", &Args::part,
        schema::string().minLength(1).maxLength(32).doc(
            "MIDI item to read with part() and part_controls(). A fresh item supplies "
            "the default placement for a new score. Omit to keep the saved notes, "
            "give its item ID to refresh, none to clear or saved:tk_1 or saved:ai_1 to reuse."));
    builder.field(
        "expect_part_hash", &Args::expectPartHash,
        schema::string().pattern("^sha256:[a-f0-9]{64}$",
                                 "part.hash from music.check to guard the selected performance"));
    builder.field("expect_input_hash", &Args::expectInputHash,
                  schema::string().pattern(
                      "^sha256:[a-f0-9]{64}$",
                      "input.range_hash from music.check to guard the selected samples"));
    builder.field(
        "input", &Args::input,
        schema::string().minLength(1).maxLength(104).doc(
            "Audio item for sampling, cycles, hits, levels, partials and pitches. Omit to keep "
            "the saved input. "
            "Use none to clear it or saved:tk_1 or saved:ai_1 to reuse a saved input. "
            "A score or instrument can borrow an installed sample with input.selector "
            "from music.check or sample_input from music.instrument."));
    if (operation == Operation::Instrument || operation == Operation::Preview ||
        operation == Operation::Trace)
        builder.field("instrument", &Args::instrument,
                      schema::string().minLength(1).maxLength(64).doc(
                          "The voice name. Omit for a single named instrument."));
    if (operation == Operation::Instrument) {
        builder
            .field("target", &Args::target,
                   schema::string().pattern("^(source|library|track|file|fx)$",
                                            "source, library, track, file or fx"))
            .defaultValue("source");
        builder.field(
            "path", &Args::path,
            schema::string().minLength(1).doc(
                "With target=file, create this new absolute .instrument path. A sampling voice "
                "includes the complete selected recording interval."));
        builder
            .field("copy_notes", &Args::copyNotes,
                   schema::boolean().doc("With target track, copy the voice's notes and per-strike "
                                         "knob turns to the piano roll."))
            .defaultValue(false);
    }
    if (operation == Operation::Write || operation == Operation::Preview) {
        builder
            .field("new_track", &Args::newTrack,
                   schema::boolean().doc("Use a new channel for this performance."))
            .defaultValue(false);
        builder.field("track", &Args::track, idArg("tr", "a channel for a new performance"));
        if (operation == Operation::Write)
            builder.field("name", &Args::name, schema::string().maxLength(256));
    }
    builder.field("position", &Args::position,
                  schema::number().min(0).doc("Start in quarter beats."));
    builder.field("bar", &Args::bar, schema::integerOf<int>().min(1).doc("Start bar, from 1."));
    builder.field("length", &Args::length,
                  schema::number().exclusiveMin(0).max(4096).doc(
                      "Quarter beats including tails, default 4."));
    builder.field("seed", &Args::seed, schema::integerOf<int>().min(0).doc("Default 1."));
    builder.field("controls", &Args::controls,
                  schema::mapOf<double>(schema::number()).doc("Values by control name."));
    builder
        .field("recall", &Args::recall,
               schema::boolean().doc(
                   "Start from declared defaults and recall only compatible supplied controls. "
                   "Useful while editing a score with renamed or conditional controls."))
        .defaultValue(false);
    if (operation == Operation::Check) {
        builder
            .field("include_source", &Args::includeSource,
                   schema::boolean().doc("Return the complete program after any patch."))
            .defaultValue(false);
        builder
            .field("outline", &Args::outline,
                   schema::boolean().doc(
                       "List the first 1024 strikes and first 1024 MIDI controls separately, "
                       "or sample the underlying automation lane at 257 beats."))
            .defaultValue(false);
        builder.field("at", &Args::at,
                      schema::number().min(0).doc(
                          "Trace notes or inspect a curve at this item-relative beat."));
    }
    if (operation == Operation::Preview || operation == Operation::Trace) {
        builder.field(
            "event", &Args::event,
            schema::integerOf<int>().min(1).doc("Solo a dry event from music.check, 1-based."));
        builder.field("key", &Args::key,
                      schema::integerOf<int>().min(0).max(127).doc(
                          "Try a MIDI key on one named instrument, even without a phrase."));
        builder.field("word", &Args::word,
                      schema::string().maxLength(32).doc(
                          "With key or event, audition one of the instrument's words. An empty "
                          "string removes the word for this audition. Other turns stay."));
        builder.field("velocity", &Args::velocity,
                      schema::number().min(0).max(1).doc("Strike velocity with key, default 1."));
        builder.field(
            "pressure", &Args::pressure,
            schema::number().min(0).max(1).doc(
                "Constant finger pressure with key, 0..1. Default 0. See instrument_keyboard."));
        builder.field("hold", &Args::hold,
                      schema::number().min(.01).max(8).doc(
                          "Seconds to hold key before release, default 0.35."));
    }
    if (operation == Operation::Trace) {
        builder
            .field("bins", &Args::bins,
                   schema::integerOf<int>().min(0).max(128).doc(
                       "Waveform bins per stage. Each gives minimum, maximum and first sample."))
            .defaultValue(0);
        builder
            .field("seconds", &Args::seconds,
                   schema::number().min(0).doc("Read each stage this many seconds after note-on."))
            .defaultValue(0.);
        builder
            .field("window_seconds", &Args::windowSeconds,
                   schema::number().min(0).doc(
                       "With bins, zoom in around seconds. Zero shows the full strike. "
                       "Levels always measure the full strike."))
            .defaultValue(0.);
        builder
            .field(
                "detail", &Args::detail,
                schema::boolean().doc("Show all operations, including constants and arithmetic."))
            .defaultValue(false);
        builder
            .field("connections", &Args::connections,
                   schema::boolean().doc(
                       "Show the sources and knobs feeding each input and where the output goes. "
                       "Follow a step with detail:true and first set to that step."))
            .defaultValue(false);
        builder
            .field("first", &Args::first,
                   schema::integerOf<int>().min(1).max(1024).doc("First row in the path, from 1."))
            .defaultValue(1);
        builder
            .field("limit", &Args::limit,
                   schema::integerOf<int>().min(1).max(64).doc(
                       "Rows to return. Use next for another page."))
            .defaultValue(16);
    }
    if (operation == Operation::Preview) {
        builder
            .field("mix", &Args::mix,
                   schema::boolean().doc("Audition in the arrangement on item, track or new_track. "
                                         "Always on for a lane."))
            .defaultValue(false);
        builder.field(
            "tap", &Args::tap,
            schema::string().minLength(1).maxLength(48).doc(
                "Hear a stage id with listen true from music.trace for this event or key."));
        builder.field("without", &Args::without,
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
        builder.field("swap", &Args::swap,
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
        builder.field("preview", &Args::preview).defaultValue(true);
        builder.field("include_audio", &Args::includeAudio);
        builder
            .field("loop", &Args::loop,
                   schema::boolean().doc("Repeat an in-memory audition until stopped or replaced."))
            .defaultValue(false);
        builder
            .field("play", &Args::play,
                   schema::boolean().doc(
                       "Audition in memory on the running device. No file or inline data."))
            .defaultValue(false);
    }
    builder.field("job", &Args::job).defaultValue(false);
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
Value describeTurns(const music::Score& score, const std::vector<music::Turn>& turns) {
    auto out = Value::object();
    for (const auto& t : turns) out[score.controls[t.control].name] = music_code::describeTurn(t);
    return out;
}

Value describeEvent(const music::Score& score, size_t index) {
    const auto& e = score.events[index];
    auto out = Value::object({{"event", static_cast<std::int64_t>(index + 1)},
                              {"line", e.line},
                              {"beat", e.beat},
                              {"length", e.duration},
                              {"pitch", e.pitch},
                              {"cents", e.cents},
                              {"offset", e.offset},
                              {"send", e.send},
                              {"gain", e.gain},
                              {"pan", e.pan},
                              {"velocity", e.velocity},
                              {"instrument", e.instrument},
                              {"start_frame", e.start},
                              {"end_frame", e.end}});
    if (e.column) out["column"] = e.column;
    if (!e.word.empty()) out["word"] = e.word;
    if (!e.turns.empty()) out["turn"] = describeTurns(score, e.turns);
    if (e.ring > 0) out["ring"] = e.ring;
    if (e.channel) out["channel"] = e.channel;
    if (e.noteIndex >= 0) out["note_index"] = e.noteIndex;
    if (e.releaseVelocity) out["release_velocity"] = e.releaseVelocity;
    if (e.byHand) out["by_hand"] = true;
    return out;
}

// Computed buffers (ADR-0150), only for a score that made any. Every field
// depends only on the source, seed and input: peak live bytes and forced
// collections follow the Lua collector, whose timing can vary with the
// per-state string hash seed, so they stay out of answers that agents diff.
Value describeBuffers(const music::Score& score) {
    const auto finite = [](double x) { return std::isfinite(x) ? Value(x) : Value(nullptr); };
    const auto& stats = score.bufferStats;
    auto played = Value::array();
    for (const auto& use : score.buffers) {
        const double seconds =
            use.sampleRate > 0 ? static_cast<double>(use.frames) / use.sampleRate : 0.;
        played.push_back(Value::object({{"line", use.line},
                                        {"frames", use.frames},
                                        {"sample_rate", finite(use.sampleRate)},
                                        {"seconds", finite(seconds)},
                                        {"peak", finite(use.peak)},
                                        {"rms", finite(use.rms)}}));
    }
    auto out = Value::object({{"created", static_cast<std::int64_t>(stats.created)},
                              {"work", static_cast<std::int64_t>(stats.work)},
                              {"work_limit", static_cast<std::int64_t>(music::kBufferWork)},
                              {"memory_limit", static_cast<std::int64_t>(music::kBufferBytes)},
                              {"play_limit", static_cast<std::int64_t>(music::kBufferPlays)},
                              {"played", std::move(played)},
                              {"offline_only", !score.buffers.empty()}});
    if (!score.buffers.empty())
        out["live"] =
            "music.instrument refuses a voice that plays a buffer; other voices can go live";
    return out;
}

Value describe(const Request& work, const music::Score& score, std::optional<double> at,
               bool outline = false) {
    Value out = Value::object({{"kind", score.midi ? "midi" : "audio"},
                               {"position", work.position},
                               {"length", work.recipe.length},
                               {"seed", work.recipe.seed},
                               {"sample_rate", score.sampleRate},
                               {"frames", score.frames},
                               {"seconds", static_cast<double>(score.frames) / score.sampleRate},
                               {"events", static_cast<std::int64_t>(score.events.size())},
                               {"controls", Value::array()},
                               {"instruments", Value::array()}});
    for (const auto& c : score.controls)
        out["controls"].push_back(Value::object({{"name", c.name},
                                                 {"minimum", c.minimum},
                                                 {"maximum", c.maximum},
                                                 {"initial", c.initial},
                                                 {"value", c.value},
                                                 {"signal", c.signal}}));
    for (const auto& label : score.instruments) out["instruments"].push_back(label);
    if (!work.libraryHash.empty()) out["library_hash"] = work.libraryHash;
    if (!work.recipeHash.empty()) out["recipe_hash"] = work.recipeHash;
    if (work.item) {
        const auto& it = *work.snapshot.items.find(*work.item);
        out["item_position"] = model::itemSpan(work.snapshot, it).startBeat;
        out["item_length"] = model::itemLengthBeats(work.snapshot, it);
    }
    if (work.recipe.input) {
        const auto& range = *work.recipe.input;
        const auto& media =
            work.inputMedia ? *work.snapshot.media.find(*work.inputMedia) : work.recording->media;
        out["input"] = music_code::describeInput(work.snapshot, range);
        out["input"]["sample_rate"] = media.sampleRate;
        out["input"]["channels"] = media.channels;
        out["input"]["seconds"] = range.frames / media.sampleRate;
        if (!work.sampleInput.empty()) out["input"]["selector"] = work.sampleInput;
        if (range.firstFrame + range.frames > media.frames) out["input"]["wrap"] = true;
        if (score.hitCount) out["input"]["hits"] = *score.hitCount;
    }
    if (!score.buffers.empty() || score.bufferStats.created || score.bufferStats.work)
        out["buffers"] = describeBuffers(score);
    if (work.lane) {
        music_code::describeCurve(out, work, score, at, outline);
        return out;
    }
    if (outline) {
        auto list = Value::array();
        for (size_t i = 0; i < score.events.size() && i < 1024; ++i)
            list.push_back(describeEvent(score, i));
        out["outline"] = std::move(list);
        if (score.midi) {
            auto points = Value::array();
            for (const auto& c : score.midi->controls) {
                if (points.size() >= 1024) break;
                points.push_back(
                    Value::object({{"lane", music::controllerLane(c)},
                                   {"beat", static_cast<double>(c.tick) / score.midi->ppq},
                                   {"channel", c.channel + 1},
                                   {"kind", music::controlKindName(c.kind)},
                                   {"number", static_cast<int>(c.number)},
                                   {"value", c.value}}));
            }
            out["midi_outline"] = std::move(points);
        }
    }
    if (at) {
        const auto [frame, beat] = music_code::sourceLocation(work, score, *at);
        out["source_beat"] = beat;
        out["source_frame"] = frame;
        Value active = Value::array();
        int count = 0;
        for (size_t i = 0; i < score.events.size(); ++i) {
            const auto& e = score.events[i];
            if (frame < e.start || frame >= e.end) continue;
            if (++count > 64) continue;
            active.push_back(describeEvent(score, i));
        }
        out["active"] = std::move(active);
        out["active_count"] = count;
    }
    return out;
}

struct Output {
    Value result;
    Value dropped = Value::array();
    std::optional<Value> edits, turns;
    Value midiLanes = Value::array();
    std::optional<std::int64_t> midiControls;
    std::optional<music_code::Performance> performance;
    std::optional<music_code::CurveCommit> curve;
    std::optional<PreparedAudition> audition;
    std::optional<music_code::Live> live;
};

void levels(Value& report, const audio::AudioData& sound) {
    double peak = 0;
    for (const auto& channel : sound.channels)
        for (float x : channel) peak = std::max(peak, std::abs(static_cast<double>(x)));
    report["peak"] = peak;
    const bool reference = !report.find("mix") && report.find("kind")->asString() == "midi";
    report["reference_voice"] = reference;
    if (reference) {
        auto heard = Value::array();
        heard.push_back("sustain");
        report["reference_controllers"] = std::move(heard);
    }
}

Result<Output> evaluate(Request& work, const Args& args, Operation op,
                        const std::function<bool()>& cancelled = {}) {
    const auto& recipe = work.recipe;
    music::StageEdit stageEdit;
    auto program = music_code::compileScore(work, args, op, cancelled, &stageEdit);
    if (!program) return program.error();
    const auto& score = program->score();
    Output output;
    int turned = 0, clamped = 0;
    for (const auto& event : score.events) {
        if (event.turns.empty()) continue;
        ++turned;
        if (std::any_of(event.turns.begin(), event.turns.end(),
                        [](const music::Turn& t) { return t.clamped; }))
            ++clamped;
    }
    if (turned) output.turns = Value::object({{"events", turned}, {"clamped", clamped}});
    if (score.midi) {
        output.midiControls = static_cast<std::int64_t>(score.midi->controls.size());
        for (const auto& lane : score.midiLanes)
            output.midiLanes.push_back(
                Value::object({{"id", lane.id},
                               {"owner", !lane.byHand  ? "code"
                                         : lane.events ? "played"
                                                       : "cleared"},
                               {"events", static_cast<std::int64_t>(lane.events)},
                               {"code_changed", lane.codeChanged},
                               {"player_changed", lane.playerChanged},
                               {"played_events", static_cast<std::int64_t>(lane.playedEvents)},
                               {"code_events", static_cast<std::int64_t>(lane.codeEvents)}}));
    }
    if (score.edits) {
        const auto& kept = *score.edits;
        output.edits =
            Value::object({{"removed", kept.removed},
                           {"added", kept.added},
                           {"absorbed", kept.absorbed},
                           {"code_notes", kept.codeNotes},
                           {"unchanged", kept.unchanged},
                           {"period", static_cast<double>(score.midi->length) / score.midi->ppq},
                           {"controls", static_cast<std::int64_t>(score.midi->controls.size())},
                           {"sysex", static_cast<std::int64_t>(score.midi->sysex.size())}});
    }
    if (args.patch) output.dropped = music_code::droppedControls(work, score);
    if (op == Operation::Automate) {
        auto drawing = music_code::drawCurve(work, score);
        if (!drawing) return drawing.error();
        output.curve = std::move(*drawing);
        return output;
    }
    if (op == Operation::Instrument) {
        auto live = music_code::prepareLive(*program, args.instrument.value_or(""), args.target,
                                            args.copyNotes, recipe.length);
        if (!live) return live.error();
        if (args.target == "fx")
            SUPPLE_TRY(music_code::prepareRevision(work, program->score(), *live));
        if (args.target == "track" || args.target == "library" || args.target == "fx") {
            auto code = music::voiceSource(*program, live->instrument.name);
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
            auto code = music::voiceSource(*program, live->instrument.name);
            if (!code) return code.error();
            auto file = music_code::encodeVoiceFile(*args.path, live->instrument, std::move(*code),
                                                    recipe.seed, live->material, cancelled);
            if (!file) return file.error();
            live->file = std::move(*file);
        }
        output.live = std::move(*live);
        return output;
    }
    if (op == Operation::Check) {
        output.result = describe(work, score, args.at, args.outline);
        auto& report = output.result;
        if (args.includeSource) report["source"] = recipe.source;
        if (score.report.size()) {
            report["report"] = score.report;
            if (score.curve.empty() && score.events.empty() && score.instruments.empty())
                report["kind"] = "analysis";
        }
        report["live_node_limit"] = static_cast<std::int64_t>(music::kLiveNodeLimit);
        report["instrument_nodes"] = Value::object();
        for (const auto& [name, count] : score.instrumentNodes)
            report["instrument_nodes"][name] = static_cast<std::int64_t>(count);
        if (!score.keyboards.empty()) {
            auto keyboards = Value::object();
            for (const auto& [name, keys] : score.keyboards)
                keyboards[name] = music_code::keyboardInfo(keys);
            report["instrument_keyboard"] = std::move(keyboards);
        }
        if (!score.instrumentWords.empty()) {
            auto vocabularies = Value::object();
            for (const auto& [name, words] : score.instrumentWords) {
                auto meanings = Value::object();
                for (const auto& [word, turns] : words)
                    meanings[word] = describeTurns(score, turns);
                vocabularies[name] = std::move(meanings);
            }
            report["instrument_words"] = std::move(vocabularies);
        }
        if (!score.instrumentMaterial.empty()) {
            auto sampling = Value::array();
            for (const auto& name : score.instrumentMaterial) sampling.push_back(name);
            report["instrument_material"] = std::move(sampling);
        }
        if (!score.instrumentKeys.empty()) {
            auto keys = Value::object();
            for (const auto& [name, pitches] : score.instrumentKeys) {
                auto list = Value::array();
                for (int pitch : pitches) list.push_back(pitch);
                keys[name] = std::move(list);
            }
            report["instrument_keys"] = std::move(keys);
        }
        report["node_samples"] = static_cast<std::int64_t>(score.work);
        report["render_budget"] = static_cast<std::int64_t>(music::kWorkLimit);
        report["renderable"] = score.work <= music::kWorkLimit && score.frames <= 12000000 &&
                               (!score.events.empty() || score.midi);
        report["voice_costs"] = Value::array();
        for (const auto& cost : score.costs) {
            if (report["voice_costs"].size() == 32) break;
            report["voice_costs"].push_back(
                Value::object({{"instrument", cost.instrument},
                               {"line", cost.line},
                               {"events", cost.events},
                               {"nodes", static_cast<std::int64_t>(cost.nodes)},
                               {"node_samples", static_cast<std::int64_t>(cost.samples)}}));
        }
        return output;
    }
    const auto describeKey = [&](Value& report) {
        report["kind"] = "audio";
        report["key"] = *args.key;
        report["hold"] = args.hold.value_or(.35);
        report["velocity"] = args.velocity.value_or(1);
        const auto& name = args.instrument ? *args.instrument : score.instruments.front();
        report["instrument"] = name;
        const auto& keys = score.keyboards.at(name);
        report["keyboard"] = music_code::keyboardInfo(keys);
        if (keys.pressure) report["pressure"] = args.pressure.value_or(0);
        if (args.word && !args.word->empty()) {
            report["word"] = *args.word;
            report["turn"] = describeTurns(score, score.instrumentWords.at(name).at(*args.word));
        }
    };
    if (op == Operation::Trace) {
        auto path = music::trace(*program, args.strike(), args.bins, args.seconds, cancelled,
                                 args.windowSeconds);
        if (!path) return path.error();
        auto& report = output.result;
        report = music_code::describePath(*path, args.detail, args.first, args.limit,
                                          args.connections ? &score : nullptr, recipe.source);
        music_code::explainLines(report, recipe.source);
        if (!work.recipeHash.empty()) report["recipe_hash"] = work.recipeHash;
        if (!work.libraryHash.empty()) report["library_hash"] = work.libraryHash;
        if (args.key)
            describeKey(report);
        else
            report["solo"] = describeEvent(score, *args.event - 1);
        return output;
    }
    if (op == Operation::Preview) {
        auto report = describe(work, score, {});
        const auto replacement = [](const auto& edit) {
            auto patch = Value::array();
            patch.push_back(Value::object({{"line", edit.at.line},
                                           {"column", edit.at.column},
                                           {"old", edit.before},
                                           {"new", edit.after}}));
            return patch;
        };
        if (args.swap) {
            auto instruments = Value::array();
            for (const auto& name : stageEdit.instruments) instruments.push_back(name);
            report["stage_edit"] = Value::object({{"patch", replacement(stageEdit)},
                                                  {"events", stageEdit.events},
                                                  {"instruments", std::move(instruments)}});
        }
        if (score.wordEdit) {
            const auto& edit = *score.wordEdit;
            if (!edit.reason.empty()) {
                report["word_edit"] = Value::object({{"reason", edit.reason}});
            } else {
                auto events = Value::array();
                for (auto i : edit.events) events.push_back(static_cast<int>(i + 1));
                report["word_edit"] =
                    Value::object({{"patch", replacement(edit)}, {"events", std::move(events)}});
            }
        }
        auto hear = [&]() -> Result<audio::AudioData> {
            if (work.mix) return music_code::mixPreview(work, *program, report, cancelled);
            if (args.tap || args.without) {
                auto heard = music::compare(*program, args.strike(),
                                            args.tap ? music::Listen::Tap : music::Listen::Without,
                                            args.tap ? *args.tap : *args.without, cancelled);
                if (!heard) return heard.error();
                report[args.tap ? "tap" : "without"] = args.tap ? *args.tap : *args.without;
                report["listen_gain_db"] = 20. * std::log10(heard->gain);
                report["dc_removed"] = heard->dcRemoved;
                if (args.key) describeKey(report);
                return std::move(heard->audio);
            }
            if (args.event) return music::renderEvent(*program, *args.event - 1, cancelled);
            if (!args.key) return music::render(*program, cancelled);
            auto sound =
                music::renderKey(*program, std::get<music::KeyPress>(args.strike()), cancelled);
            if (!sound) return sound.error();
            describeKey(report);
            return sound;
        };
        auto sound = hear();
        if (!sound) return sound.error();
        if (args.event) report["solo"] = describeEvent(score, *args.event - 1);
        if (args.key || args.event) {
            report["frames"] = static_cast<std::int64_t>(sound->frames());
            report["seconds"] = sound->seconds();
        }
        levels(report, *sound);
        if (args.play) {
            auto ready =
                prepareAudition(std::move(*sound), work.deviceRate, work.auditionFrames, args.loop);
            if (!ready) return ready.error();
            if (!args.key)
                ready->info.scoreBeatAt = music_code::scoreClock(work, score, args.event);
            output.audition = std::move(*ready);
            report["loop"] = args.loop;
            output.result = std::move(report);
            return output;
        }
        auto file =
            writePreviewFile(work.previews, std::move(report), *sound, args.preview, cancelled);
        if (!file) return file.error();
        output.result = std::move(*file);
        return output;
    }
    auto performance = music_code::stageTake(work, *program, cancelled);
    if (!performance) return performance.error();
    output.performance = std::move(*performance);
    return output;
}

Result<Value> applyOutput(EngineApp& host, cmd::Dispatcher& dispatcher, const cmd::Origin& origin,
                          const Request& work, Output&& output) {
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
        output.result["audition"] = info->path;
        output.result["audition_seconds"] = info->seconds;
        output.result["truncated"] = info->truncated;
    }
    if (!output.performance) return std::move(output.result);
    return music_code::publish(host, dispatcher, origin, work, std::move(output.performance->edit),
                               output.performance->bytes);
}
Result<Value> finish(EngineApp& host, cmd::Dispatcher& dispatcher, const cmd::Origin& origin,
                     const Request& work, Output&& output) {
    auto dropped = std::move(output.dropped);
    auto edits = std::move(output.edits);
    auto turns = std::move(output.turns);
    auto lanes = std::move(output.midiLanes);
    const auto count = output.midiControls;
    auto result = applyOutput(host, dispatcher, origin, work, std::move(output));
    if (result && dropped.size()) (*result)["controls_dropped"] = std::move(dropped);
    if (result && count) {
        (*result)["midi_lanes"] = std::move(lanes);
        (*result)["midi_controls"] = *count;
    }
    if (result && turns) (*result)["turns"] = std::move(*turns);
    if (result && edits) (*result)["edits"] = std::move(*edits);
    if (result && work.partInfo) (*result)["part"] = *work.partInfo;
    if (result && work.recipe.input && !result->find("input") &&
        (result->find("take") || result->find("automation_item")))
        (*result)["input"] = music_code::describeInput(host.view(), *work.recipe.input);
    if (result && work.installed) {
        if (!result->find("fx_hash")) (*result)["fx_hash"] = work.installed->hash;
        if (!work.installed->warnings.empty()) {
            if (!result->find("warnings")) (*result)["warnings"] = Value::array();
            for (const auto& warning : work.installed->warnings)
                (*result)["warnings"].push_back(warning);
        }
    } else if (result && work.voiceFile && !result->find("voice_hash"))
        (*result)["voice_hash"] = work.voiceFile->hash;
    return result;
}
Result<Value> perform(Operation op, const Args& args, Context& ctx,
                      const std::shared_ptr<music_code::InputCache>& inputCache,
                      const std::shared_ptr<music_code::VoiceCache>& voiceCache) {
    auto& host = app(ctx);
    auto& dispatcher = ctx.service<cmd::Dispatcher>();
    if (args.codeLanes && args.edits != "keep")
        return Error("music.edits", "choosing MIDI lanes needs edits=keep", "/code_lanes",
                     "choose keep or omit code_lanes for a clean take");
    if (args.job && args.includeAudio.value_or(false))
        return Error("music.job", "inline audio is available only for a synchronous preview",
                     "/job", "omit job or set include_audio to false");
    auto work = request(host, args, op);
    if (!work) return work.error();
    work->inputCache = inputCache;
    work->voiceCache = voiceCache;
    if (!args.job) {
        auto result = evaluate(*work, args, op);
        if (!result) return result.error();
        if (op == Operation::Preview && !args.play && args.includeAudio.value_or(true)) {
            const fs::path path = result->result.find("path")->asString();
            cmd::addInlineAudio(result->result, {&path, 1}, ctx);
        }
        return finish(host, dispatcher, ctx.origin(), *work, std::move(*result));
    }
    auto& jobs = ctx.service<cmd::JobManager>();
    const bool local =
        ctx.origin().type == cmd::Origin::Type::Ui && ctx.origin().client == "music" &&
        (op == Operation::Check || op == Operation::Preview || op == Operation::Trace);
    const auto job = jobs.create(local ? cmd::JobManager::Retention::Transient
                                       : cmd::JobManager::Retention::Public);
    auto cancel = jobs.cancellationFlag(job);
    host.startJob([&host, &jobs, &dispatcher, job, op, args, work = std::move(*work),
                   origin = ctx.origin(), cancel](StopToken stop) mutable {
        (void)jobs.progress(job, .05,
                            op == Operation::Check   ? "Checking score"
                            : op == Operation::Trace ? "Tracing note"
                                                     : "Generating performance");
        if (work.mix) {
            work.mix->settings.cancelFlag = cancel;
            work.mix->settings.stopToken = stop;
        }
        auto result =
            evaluate(work, args, op, [&] { return stop.stop_requested() || cancel->load(); });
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
}  // namespace

void registerMusicCommands(cmd::Registry& registry) {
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
    for (const auto op : {Operation::Check, Operation::Trace, Operation::Preview, Operation::Write,
                          Operation::Instrument, Operation::Automate}) {
        const bool previewing = op == Operation::Preview, writing = op == Operation::Write;
        Command<Args, Value> command(op == Operation::Automate     ? "music.automate"
                                     : op == Operation::Instrument ? "music.instrument"
                                     : writing                     ? "music.write"
                                     : op == Operation::Trace      ? "music.trace"
                                     : previewing                  ? "music.preview"
                                                                   : "music.check",
                                     Kind::Action);
        command.args = argsSchema(op);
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
            command.summary = "Turn one named voice into a playable, polyphonic DSP instrument.";
            command.description +=
                "target source (default) returns checked DSP text. library installs a distinct "
                "script without replacing edits. track also adds a new channel with this "
                "instrument. fx revises that channel in one undo step. Pass fx and fx_hash from "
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
            command.summary = "Generate an audio or MIDI item, or another take on a music item.";
            command.description +=
                "Give track for a new item, new_track true to make its channel too, or item for "
                "another take. "
                "Earlier takes and their FX stay available. One undo step. Audio uses a stereo "
                "float WAV. note() creates editable MIDI and needs a track instrument for "
                "playback.";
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
            command.summary = "Hear a Lua music score before editing, with inline audio.";
            command.errors.push_back({"audition.loop", "the audition would be truncated",
                                      "shorten the score or set loop false"});
            command.description +=
                "MP3 at 48 kHz by default. preview false gives project-rate float WAV. "
                "Dry by default, with a neutral voice for MIDI. Try one instrument with key "
                "and optional word, velocity, pressure and hold, without installing it. "
                "With event, try a different word on that strike at its written touch and length. "
                "Check word_edit.events before applying word_edit.patch to this score. A chord "
                "or repeated bar can change several notes. Otherwise word_edit.reason explains. "
                "For one event or key, use tap or without from music.trace to listen inside it. "
                "listen_gain_db and dc_removed describe the audition treatment. "
                "To hear the arrangement with "
                "the proposed take, set mix true and give item, track or new_track. MIDI then "
                "needs an instrument on the track. Give env or automation_item to hear a "
                "drawing in the mix. No project edits. peak is linear before encoding. "
                "include_audio "
                "defaults to true except for jobs or play. Preview files go in renders/auditions. "
                "With play true, audition the source on the running device instead. Stop with "
                "audition.stop or replace with another audition.";
            command.examples = {
                {"Audition a struck sine",
                 j(R"json({"source":"emit(sine(550)*decay(.16),0,1)","length":1})json"),
                 Value("<any>"), "empty"},
                {"Tap a mapped pad",
                 j(R"json({"source":"instrument('Kit',sine(by_key({C2=110,D2=340}))*decay(.05)*oneshot(.3))","key":38,"hold":0.02})json"),
                 Value("<any>"), "empty"}};
        } else {
            command.summary = "Compile a music score, list controls and trace notes at a beat.";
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
        command.run = [op, inputCache, voiceCache](const Args& args, Context& ctx) {
            return perform(op, args, ctx, inputCache, voiceCache);
        };
        registry.add(std::move(command));
    }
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

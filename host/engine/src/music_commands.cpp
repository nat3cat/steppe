// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Music programs read an immutable snapshot. Only the final publication
// changes the project. The GUI uses the background form of these actions.
#include <algorithm>
#include <cmath>
#include "music_automation.h"
#include "music_library.h"
#include "music_mix.h"
#include "music_patch.h"
#include "music_publish.h"
#include "music_trace.h"
#include "supple/base/files.h"
#include "supple/base/sha256.h"
#include "supple/cmd/inline_audio.h"
#include "supple/codecs/codecs.h"
#include "supple/model/follow.h"
#include "supple/model/schemas.h"
#include "transients.h"

namespace supple::engine {
namespace {
using music_code::Request;
using Value = json::Value;

enum class Operation { Check, Trace, Preview, Write, Instrument, Automate };
struct Args {
    std::optional<std::string> source, name, track, item, input, library, libraryHash;
    std::optional<std::string> env, automation, expectHash, edits, expectMidiHash;
    std::optional<std::string> part, expectPartHash;
    std::optional<std::string> voiceFile, voiceHash, path, fx, fxHash;
    std::optional<std::vector<music_code::Replacement>> patch;
    std::optional<std::vector<std::string>> codeLanes;
    bool cover = false, mix = false, includeSource = false;
    std::optional<double> position, length, at;
    std::optional<int> bar, seed, event, key;
    std::optional<double> hold, velocity;
    std::optional<std::string> tap, without;
    bool detail = false;
    int first = 1, limit = 16, bins = 0;
    double seconds = 0;
    bool outline = false, newTrack = false, recall = false;
    std::optional<std::map<std::string, double>> controls;
    bool job = false, preview = true, play = false, loop = false, copyNotes = false;
    std::optional<std::string> instrument;
    std::string target = "source";
    std::optional<bool> includeAudio;
};

schema::Schema<Args> argsSchema(Operation operation) {
    auto builder = schema::object<Args>("music_args");
    builder.field("source", &Args::source,
                  schema::string().minLength(1).maxLength(65536).doc(
                      "Lua score. Example: play(sine(pitch)*decay(.2),0,'A4',1)"));
    using music_code::Replacement;
    auto replacement =
        schema::object<Replacement>("music_replacement")
            .field("old", &Replacement::before,
                   schema::string().minLength(1).maxLength(65536).doc(
                       "Exact text to find once in the original source."))
            .field(
                "new", &Replacement::after,
                schema::string().maxLength(65536).doc("Text to put in its place, empty to delete."))
            .field("line", &Replacement::line,
                   schema::integerOf<int>().min(1).doc("Limit the start to this line, from 1."))
            .field("column", &Replacement::column,
                   schema::integerOf<int>().min(1).doc(
                       "With line, pin the start to this byte column, from 1."))
            .build();
    builder.field("patch", &Args::patch,
                  schema::arrayOf(replacement)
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
    builder.field("input", &Args::input,
                  schema::string().minLength(1).maxLength(104).doc(
                      "Audio item for sampling, hits, levels, partials and pitches. Omit to keep "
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
        builder.field("velocity", &Args::velocity,
                      schema::number().min(0).max(1).doc("Strike velocity with key, default 1."));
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
            .field(
                "detail", &Args::detail,
                schema::boolean().doc("Show all operations, including constants and arithmetic."))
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
Result<Id> musicItem(const model::Session& s, const std::string& text) {
    auto id = existing<model::Item>(s, text, "/item");
    if (!id) return id.error();
    const auto& active = s.items.find(*id)->activeTake;
    const auto* take = active ? s.takes.find(*active) : nullptr;
    if (!take || !take->music || !take->source)
        return Error("music.missing", "the active take has no music source", "/item",
                     "activate a generated take or create a new item with music.write");
    return *id;
}

Result<Request> request(EngineApp& host, Args a, Operation op) {
    Request work;
    const bool drawing = a.env || a.automation;
    const bool voice = a.voiceFile || a.fx;
    if (a.target == "fx") {
        if (!a.fx || !a.fxHash)
            return Error("music.target", "revising an instrument needs fx and fx_hash",
                         a.fx ? "/fx_hash" : "/fx",
                         "read the voice with music.check and pass its fx_hash");
        if (a.item)
            return Error("music.target", "an instrument revision does not edit an item", "/item",
                         "use the instrument's fx and its independent source or patch");
    }
    if (a.fxHash && !a.fx)
        return Error("music.instrument", "fx_hash needs an instrument", "/fx_hash",
                     "give fx or omit the hash");
    if (a.fx && (a.voiceFile || drawing || a.library))
        return Error("music.instrument", "choose one source for the voice", "/fx",
                     "give fx without an instrument file, lane or library program");
    if (a.voiceHash && !a.voiceFile)
        return Error("music.voice", "voice_hash needs an instrument file", "/voice_hash",
                     "give voice_file or omit the hash");
    if (a.voiceFile && (drawing || a.library))
        return Error("music.voice", "choose one source for the voice", "/voice_file",
                     "give voice_file without a lane or library program");
    if ((a.target == "file") != a.path.has_value())
        return Error("music.target", "an instrument filename and target=file go together", "/path",
                     "give target=file and a new absolute .instrument path, or omit path");
    bool usePartLength = !a.item && !a.automation && !a.length;
    const bool usePartStart = !a.item && !a.automation && !a.position && !a.bar;
    const bool placing = op == Operation::Write || (a.mix && !drawing);
    if (op == Operation::Trace || a.tap || a.without) {
        if ((!a.event && !a.key) || a.mix || drawing || (a.tap && a.without))
            return Error(
                "music.trace", "choose one dry strike and at most one comparison", "/event",
                "give event or key, with no mix or lane. Listen with tap or without separately");
    }
    if (op == Operation::Preview || op == Operation::Trace) {
        if (!a.key && (a.instrument || a.hold || a.velocity))
            return Error("music.key", "an instrument strike needs a key", "/key",
                         "choose a MIDI key from 0 to 127, or omit instrument, hold and velocity");
        if (a.key && (a.mix || drawing || a.event))
            return Error("music.key", "key is a dry instrument preview", "/key",
                         "give key without event, mix or a lane");
    }
    if (op == Operation::Preview && !a.mix && (a.track || a.newTrack))
        return Error("music.destination", "a track is only heard in the mix", "/mix",
                     "set mix to true or omit the track for a dry preview");
    if ((a.env && a.automation) || (drawing && (a.track || a.newTrack || a.item)) ||
        (!drawing && (a.cover || op == Operation::Automate)))
        return Error("music.destination", "choose one lane or automation item", "/env",
                     "give env for a new drawing or automation_item to revisit one");
    if (a.expectHash && !a.automation && !a.item)
        return Error("music.destination", "expect_hash needs an existing recipe", "/expect_hash",
                     "give item or automation_item, or use library_hash with a library program");
    if (a.automation && (a.length || a.position || a.bar || a.name))
        return Error("music.destination", "the automation item owns its name, start and length",
                     "/automation_item", "move or rename the drawing with autoitem.set");
    if (a.library) {
        if (a.source)
            return Error("music.source", "two music sources", "/library", "give library or source");
        auto entry = music_code::readLibraryScore(host, *a.library);
        if (!entry) return entry.error();
        if (a.libraryHash && *a.libraryHash != entry->hash)
            return Error("music.library.changed", "the saved music program has changed",
                         "/library_hash", "inspect the current program with music.library.get");
        // A part-aware library score follows the selected performance.
        // Other programs keep their own example span, even with a part.
        if (!entry->usesPart) usePartLength = false;
        a.source = std::move(entry->source);
        if (!a.seed) a.seed = entry->seed;
        if (!a.item && !a.automation && !a.length) a.length = entry->length;
        if (!a.item && !a.automation && !a.name) a.name = *a.library;
        work.defaults = std::move(entry->controls);
        work.libraryHash = std::move(entry->hash);
    } else if (a.libraryHash)
        return Error("music.library.name", "library_hash needs a program name", "/library",
                     "give library with its hash, or omit both");
    work.snapshot = host.view();
    auto& s = work.snapshot;
    work.target = renderTarget(host);
    if (a.fx) {
        auto id = existing<model::FxInstance>(s, *a.fx, "/fx");
        if (!id) return id.error();
        auto instrument = music_code::captureInstrument(host, *id);
        if (!instrument) return instrument.error();
        if (a.fxHash && *a.fxHash != instrument->hash)
            return Error("music.stale", "the instrument on the track has changed", "/fx_hash",
                         "inspect the current settings with music.check before revising it");
        work.installed = std::move(*instrument);
    }
    work.projectDir = host.projectDir();
    work.mediaDir = host.mediaDir();
    work.scriptDir = host.scriptDir();
    work.previews = host.rendersDir() / "auditions";
    if (a.newTrack && (a.track || a.item))
        return Error("music.destination", "new_track needs no other destination", "/new_track",
                     "choose new_track, track or item");
    work.newTrack = a.newTrack;
    std::optional<Id> envelope, automation;
    const model::MusicRecipe* prior = nullptr;
    if (a.automation) {
        auto id = music_code::generatedCurve(s, *a.automation);
        if (!id) return id.error();
        automation = *id;
        const auto& ai = *s.autoItems.find(*id);
        prior = &*ai.music;
        envelope = ai.envelope;
        work.name = ai.name;
        work.position = ai.position;
        work.recipe.length = prior->length;
    } else if (a.item) {
        if (a.track || a.position || a.length || a.bar)
            return Error("music.destination",
                         "an existing item supplies its track, start and length", "/item",
                         "give item alone or create another item with track");
        auto id = musicItem(s, *a.item);
        if (!id) return id.error();
        work.item = *id;
        const auto& it = *s.items.find(*id);
        work.track = it.track;
        work.previous = it.activeTake;
        const auto& take = *s.takes.find(*it.activeTake);
        prior = &*take.music;
        // Generate the whole source, including anything hidden by a trim.
        // A loop repeats this period irrespective of the visible item span.
        SUPPLE_TRY(music_code::mapSource(work, it, take));
        work.name = take.name;
    } else {
        if (a.env) {
            auto id = existing<model::Envelope>(s, *a.env, "/env");
            if (!id) return id.error();
            envelope = *id;
        }
        if (!a.source && !voice)
            return Error("music.source", "a score needs a source", "/source",
                         "supply source, library, voice_file, fx or an existing music item");
        if (a.position && a.bar)
            return Error("music.position", "two starts supplied", "/position",
                         "give position or bar");
        work.position = beatsOf(s, a.position, a.bar);
        work.recipe.length = a.length.value_or(4);
        if (placing && !a.newTrack) {
            if (!a.track)
                return Error("music.destination", "a new item needs a channel", "/track",
                             "give an existing channel id from track.list");
            auto id = existing<model::Track>(s, *a.track, "/track");
            if (!id) return id.error();
            work.track = *id;
        }
    }
    if (prior) {
        work.recipeHash = music_code::recipeHash(*prior);
        if (a.expectHash && *a.expectHash != work.recipeHash)
            return Error("music.stale", "the saved recipe has changed", "/expect_hash",
                         "read the current program with music.get before revising it");
        if (prior->language != music::kLanguage)
            return Error("music.language", "cannot run " + prior->language + " in this build",
                         a.automation ? "/automation_item" : "/item",
                         "the saved result still plays. Use music.get to inspect it");
        work.recipe.seed = prior->seed;
        // With explicit code, a voice supplies its recording only. If it
        // has no recording, keep the take's own binding.
        if (!voice || a.source) work.recipe.input = prior->input;
        work.recipe.part = prior->part;
        work.recipe.source = prior->source;
        if (!a.library && (!voice || a.source) && !a.recall &&
            (!a.source || *a.source == prior->source)) {
            for (const auto& c : prior->controls) {
                if (!a.patch)
                    work.controls.emplace(c.name, c.value);
                else if (c.value != c.initial)
                    work.defaults.emplace(c.name, c.value);
            }
        }
    }
    SUPPLE_TRY(music_code::bindPart(work, a.part, usePartStart, usePartLength));
    if (placing && !a.newTrack)
        SUPPLE_TRY(music_code::destination(s, *work.track, work.item, work.previous));
    SUPPLE_TRY(model::checkedBeat(s, work.position, "/position"));
    SUPPLE_TRY(model::checkedBeat(s, work.position + work.recipe.length, "/length"));
    const double visibleLength = work.item    ? model::itemLengthBeats(s, *s.items.find(*work.item))
                                 : automation ? s.autoItems.find(*automation)->length
                                              : work.recipe.length;
    if (a.at && *a.at >= visibleLength)
        return Error("music.timing", "the trace beat lies outside the item", "/at",
                     "give a relative beat from zero up to the item length");
    if (envelope)
        SUPPLE_TRY(
            music_code::bindLane(work, *envelope, automation, op == Operation::Automate, a.cover));
    // An embedded recording can replace a missing take input. Resolve
    // the old one only once the file has been read on the worker.
    if (a.input && a.input->starts_with("sample:")) {
        if (drawing || op == Operation::Automate)
            return Error("music.input", "a drawing needs project audio", "/input",
                         "write a take with the sample first, then choose its saved input");
        work.sampleInput = *a.input;
    } else if (!voice || a.input)
        SUPPLE_TRY(music_code::bindInput(work, a.input));
    if (a.source) work.recipe.source = *a.source;
    if (a.patch && !voice) {
        auto edited = music_code::patch(work.recipe.source, *a.patch);
        if (!edited) return edited.error();
        work.recipe.source = std::move(*edited);
    }
    if (a.seed) work.recipe.seed = *a.seed;
    if (a.name) work.name = *a.name;
    if (a.controls) {
        if (a.controls->size() > 64)
            return Error("music.control", "too many control values", "/controls",
                         "pass at most 64 controls");
        for (const auto& [key, value] : *a.controls) work.controls[key] = value;
    }
    if (a.copyNotes && a.target != "track")
        return Error("music.target", "copy_notes needs a new track", "/target",
                     "set target to track");
    if (a.loop && !a.play)
        return Error("music.preview", "loop requires a device audition", "/loop",
                     "set play to true or omit loop");
    if (op == Operation::Preview && (drawing || a.mix)) {
        if (a.event)
            return Error("music.event", "a solo event is only available in a dry preview", "/event",
                         "omit event to preview the mix");
        SUPPLE_TRY(music_code::prepareMix(host, work));
    }
    if (a.play) {
        if (a.includeAudio.value_or(false))
            return Error("music.preview", "a device audition has no inline audio", "/include_audio",
                         "omit include_audio to listen on the device, or omit play for a file");
        if (!host.engine())
            return Error("engine.stopped", "the engine is not running", "/play",
                         "start the audio engine or omit play to render a file");
        work.deviceRate = host.engine()->config().sampleRate;
        work.auditionFrames = host.options().auditionMaxFrames;
        work.auditionTicket = host.reserveAudition();
    }
    return work;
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
    if (!e.turns.empty()) {
        out["turn"] = Value::object();
        for (const auto& t : e.turns)
            out["turn"][score.controls[t.control].name] = music_code::describeTurn(t);
    }
    if (e.ring > 0) out["ring"] = e.ring;
    if (e.channel) out["channel"] = e.channel;
    if (e.noteIndex >= 0) out["note_index"] = e.noteIndex;
    if (e.releaseVelocity) out["release_velocity"] = e.releaseVelocity;
    if (e.byHand) out["by_hand"] = true;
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
        out["input"] = Value::object({{"hash", range.hash},
                                      {"first_frame", range.firstFrame},
                                      {"frames", range.frames},
                                      {"sample_rate", media.sampleRate},
                                      {"channels", media.channels},
                                      {"seconds", range.frames / media.sampleRate}});
        if (!work.sampleInput.empty()) out["input"]["selector"] = work.sampleInput;
        if (!work.inputNotice.empty()) out["input"]["notice"] = work.inputNotice;
        if (range.firstFrame + range.frames > media.frames) out["input"]["wrap"] = true;
        if (score.hitCount) out["input"]["hits"] = *score.hitCount;
    }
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
        const auto frame = music_code::sourceFrame(work, score, *at);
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

Result<Value> preview(const Request& work, Value report, const audio::AudioData& sound, bool mp3,
                      const std::function<bool()>& cancelled) {
    const auto stop = [&]() -> Status {
        if (cancelled && cancelled())
            return Error("job.cancelled", "music preview cancelled", {}, "retry when ready");
        return {};
    };
    SUPPLE_TRY(stop());
    const auto encode = [&]() -> Result<std::vector<std::uint8_t>> {
        if (!mp3) return audio::encodeWav(sound);
        codecs::Mp3Options options;
        options.bitrateKbps = 160;
        if (sound.sampleRate == 48000) return codecs::encodeMp3(sound, options);
        auto converted = audio::resample(sound, 48000);
        if (!converted) return converted.error();
        SUPPLE_TRY(stop());
        return codecs::encodeMp3(*converted, options);
    };
    auto bytes = encode();
    if (!bytes) return bytes.error();
    SUPPLE_TRY(stop());
    std::error_code ec;
    const auto file =
        fs::absolute(work.previews / ("music-" + sha256Hex(*bytes) + (mp3 ? ".mp3" : ".wav")), ec);
    if (ec) return Error("music.preview", ec.message(), {}, "choose a writable renders folder");
    // The path is owned by this renderer, never taken from the program.
    SUPPLE_TRY(stop());
    SUPPLE_TRY(writeFileAtomic(file, *bytes));
    report["path"] = file.string();
    report["format"] = mp3 ? "mp3" : "wav";
    report["file_sample_rate"] = mp3 ? 48000. : sound.sampleRate;
    return report;
}

Result<Output> evaluate(Request& work, const Args& args, Operation op,
                        const std::function<bool()>& cancelled = {}) {
    const auto& s = work.snapshot;
    const auto& recipe = work.recipe;
    if (args.voiceFile || work.installed) {
        auto file = work.installed
                        ? music_code::readInstrument(*work.voiceCache, *work.installed, cancelled)
                        : music_code::readVoiceFile(*work.voiceCache, *args.voiceFile,
                                                    args.voiceHash, cancelled);
        if (!file) return file.error();
        work.voiceFile = *file;
        if (!args.source) work.recipe.source = (*file)->source;
        if (!args.seed && (!args.item || !args.source)) work.recipe.seed = (*file)->seed;
        if ((*file)->sound && work.installed) {
            const auto selector = music_code::sampleSelector(
                work.installed->script, std::string_view((*file)->media.hash).substr(7));
            if (!args.input || work.sampleInput == selector) {
                work.sampleInput = selector;
                work.recording = *file;
            }
        }
        if (!args.input && (*file)->sound)
            work.recording = *file;
        else if (!args.input)
            SUPPLE_TRY(music_code::bindInput(work, std::nullopt));
        if (args.patch) {
            auto edited = music_code::patch(work.recipe.source, *args.patch);
            if (!edited) return edited.error();
            work.recipe.source = std::move(*edited);
        }
    }
    if (!work.sampleInput.empty() && !work.recording) {
        auto sample =
            music_code::readSample(*work.voiceCache, work.scriptDir, work.sampleInput, cancelled);
        if (!sample) return sample.error();
        work.recording = *sample;
    }
    if (work.recording) {
        const auto& media = work.recording->media;
        work.recipe.input = model::MusicInput{media.hash, 0, static_cast<int>(media.frames)};
    }
    SUPPLE_TRY(music_code::readPart(work, args.expectPartHash));
    std::optional<music::EditedMidi> edits;
    if (args.edits == "keep" || args.expectMidiHash) {
        const auto* take = work.previous ? s.takes.find(*work.previous) : nullptr;
        const auto* source = take && take->source ? s.midi.find(*take->source) : nullptr;
        if (!source)
            return Error("music.edits", "piano-roll edits need an existing generated MIDI take",
                         args.edits ? "/edits" : "/expect_midi_hash",
                         "give item for a MIDI take, or omit the MIDI options");
        const auto hash = music_code::midiHash(*source);
        if (args.expectMidiHash && *args.expectMidiHash != hash)
            return Error("music.stale", "the piano roll has changed", "/expect_midi_hash",
                         "read the current notes and midi_hash before trying again");
        if (args.edits == "keep") {
            const auto* original = music_code::originalMidi(*source, *take->music, hash);
            if (!original)
                return Error("music.edits", "the original generated notes are unavailable",
                             "/edits", "choose leave to keep the edits on the previous take");
            edits.emplace(*original, source->sequence, s.items.find(*work.item)->loop);
            if (args.codeLanes) edits->codeLanes = *args.codeLanes;
        }
    }
    auto input = music_code::loadInput(work, cancelled);
    if (!input) return input.error();
    const music::Context c{
        *s.timeMap,
        [&](double beat) { return model::songNamePlace(s, beat); },
        s.project->sampleRate,
        work.position,
        recipe.length,
        recipe.seed,
        work.controls,
        op == Operation::Check || op == Operation::Instrument || args.event || args.key,
        op == Operation::Instrument || op == Operation::Check || args.key,
        args.recall,
        *input,
        detectTransients,
        work.defaults,
        music_code::laneContext(work),
        edits,
        recipe.part ? &recipe.part->sequence : nullptr};
    auto program = music::compile(recipe.source, c, cancelled);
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
    if (args.patch) {
        // A patch can rename a knob, change its range or take a different
        // branch. Report any saved setting that the new score cannot use.
        for (const auto& [name, value] : work.defaults) {
            if (work.controls.contains(name)) continue;
            const bool retained = std::any_of(
                score.controls.begin(), score.controls.end(),
                [&](const auto& ctl) { return ctl.name == name && ctl.value == value; });
            if (!retained)
                output.dropped.push_back(Value::object({{"name", name}, {"value", value}}));
        }
    }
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
    const auto strike = [&]() -> music::Strike {
        if (args.event) return static_cast<std::size_t>(*args.event - 1);
        return music::KeyPress{*args.key, args.instrument.value_or(""), args.velocity.value_or(1),
                               args.hold.value_or(.35)};
    };
    const auto describeKey = [&](Value& report) {
        report["kind"] = "audio";
        report["key"] = *args.key;
        report["hold"] = args.hold.value_or(.35);
        report["velocity"] = args.velocity.value_or(1);
        const auto& name = args.instrument ? *args.instrument : score.instruments.front();
        report["instrument"] = name;
        report["keyboard"] = music_code::keyboardInfo(score.keyboards.at(name));
    };
    if (op == Operation::Trace) {
        auto path = music::trace(*program, strike(), args.bins, args.seconds, cancelled);
        if (!path) return path.error();
        auto& report = output.result;
        report = music_code::describePath(*path, args.detail, args.first, args.limit);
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
        auto hear = [&]() -> Result<audio::AudioData> {
            if (work.mix) return music_code::mixPreview(work, *program, report, cancelled);
            if (args.tap || args.without) {
                auto heard = music::compare(*program, strike(),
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
            auto sound = music::renderKey(*program, std::get<music::KeyPress>(strike()), cancelled);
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
        auto file = preview(work, std::move(report), *sound, args.preview, cancelled);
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
    music_code::registerCommit(registry);
    music_code::registerRevision(registry);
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
                "Only connected knobs become parameters. by_key maps, formant, resonate, travel "
                "and "
                "stereo signals travel with the voice. A formant band counts as 16 nodes per "
                "channel. Nonzero sample offsets cannot be copied as MIDI. "
                "Echo, room and event pans stay in "
                "the original score. Track creation requires Script Player. A voice reading "
                "sample() reports requires_material. Installation saves the selected interval "
                "beside the script and returns properties.material for the new instance. "
                "Pass sample_input as input to borrow the recording independently. "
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
                "instrument. Give seconds from note-on for sample readings and bins for waveforms. "
                "Stages run from inputs to output. Read the corresponding code in lines. "
                "Set detail true for every operation. "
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
                "and optional velocity and hold, without installing or scheduling it. "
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
                "polyphony. Use play(v,0,60,1,{turn={Ring=.1}}) to add .1 to a voice knob "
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
            if (a.automation) return music_code::readCurve(s, *a.automation);
            auto id = musicItem(s, *a.item);
            if (!id) return id.error();
            const auto& it = *s.items.find(*id);
            const auto& take = *s.takes.find(*it.activeTake);
            const auto* midi = s.midi.find(*take.source);
            const auto* audio = s.media.find(*take.source);
            const auto hash = midi ? music_code::midiHash(*midi) : audio ? audio->hash : "";
            auto result = Value::object({{"item", id->str()},
                                         {"take", it.activeTake->str()},
                                         {"track", it.track.str()},
                                         {"name", take.name},
                                         {"kind", midi ? "midi" : "audio"},
                                         {"position", model::itemSpan(s, it).startBeat},
                                         {"length", model::itemLengthBeats(s, it)},
                                         {"recipe", model::toJson(*take.music)},
                                         {"recipe_hash", music_code::recipeHash(*take.music)},
                                         {"modified", hash != take.music->outputHash}});
            if (take.music->part) result["part"] = music_code::describePart(s, *take.music->part);
            if (midi) {
                result["midi_hash"] = hash;
                result["can_keep_edits"] =
                    music_code::originalMidi(*midi, *take.music, hash) != nullptr;
            }
            return result;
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

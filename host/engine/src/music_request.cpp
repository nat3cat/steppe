// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "music_request.h"

#include <algorithm>
#include <cmath>
#include "music_automation.h"
#include "music_library.h"
#include "music_mix.h"
#include "supple/model/follow.h"
#include "transients.h"

namespace supple::engine::music_code {

music::Strike ScoreArgs::strike() const {
    if (event) return static_cast<std::size_t>(*event - 1);
    return music::KeyPress{*key,
                           instrument.value_or(""),
                           velocity.value_or(1),
                           hold.value_or(.35),
                           word.value_or(""),
                           pressure.value_or(0)};
}

schema::Schema<Replacement> replacementSchema() {
    return schema::object<Replacement>("music_replacement")
        .field("old", &Replacement::before,
               schema::string()
                   .minLength(1)
                   .maxLength(music::kSourceBytes)
                   .doc("Exact text to find once in the original source."))
        .field("new", &Replacement::after,
               schema::string()
                   .maxLength(music::kSourceBytes)
                   .doc("Text to put in its place, empty to delete."))
        .field("line", &Replacement::line,
               schema::integerOf<int>().min(1).doc("Limit the start to this line, from 1."))
        .field("column", &Replacement::column,
               schema::integerOf<int>().min(1).doc(
                   "With line, pin the start to this byte column, from 1."))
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

Result<Request> request(EngineApp& host, ScoreArgs a, Operation op) {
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
    if (a.swap && (a.tap || a.without || a.mix || drawing || (!a.key && !a.event)))
        return Error("music.trace", "changing a stage needs one dry strike", "/swap",
                     "give an event or key without tap, without, mix or a lane");
    if (a.swap && (a.swap->op == "harmonics") != a.swap->levels.has_value())
        return Error("music.harmonics", "levels go with the harmonics operation", "/swap/levels",
                     "give levels for harmonics only, one entry per changed harmonic");
    if (op == Operation::Trace || a.tap || a.without) {
        if ((!a.event && !a.key) || a.mix || drawing || (a.tap && a.without))
            return Error(
                "music.trace", "choose one dry strike and at most one comparison", "/event",
                "give event or key, with no mix or lane. Listen with tap or without separately");
    }
    if (op == Operation::Preview || op == Operation::Trace) {
        if (!a.key && (a.instrument || a.hold || a.velocity || a.pressure || (a.word && !a.event)))
            return Error(
                "music.key", "an instrument strike needs a key", "/key",
                "choose a MIDI key from 0 to 127. To try only a word, give an event instead");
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
        auto entry = readLibraryScore(host, *a.library);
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
        auto instrument = captureInstrument(host, *id);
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
        auto id = generatedCurve(s, *a.automation);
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
        SUPPLE_TRY(mapSource(work, it, take));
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
        work.recipeHash = recipeHash(*prior);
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
                if (!a.patch) {
                    work.controls.emplace(c.name, c.value);
                    if (c.adjusted()) work.adjustments.emplace(c.name, c.value);
                } else if (c.adjusted()) {
                    work.defaults.emplace(c.name, c.value);
                }
            }
        }
    }
    SUPPLE_TRY(bindPart(work, a.part, usePartStart, usePartLength));
    if (placing && !a.newTrack) SUPPLE_TRY(destination(s, *work.track, work.item, work.previous));
    SUPPLE_TRY(model::checkedBeat(s, work.position, "/position"));
    SUPPLE_TRY(model::checkedBeat(s, work.position + work.recipe.length, "/length"));
    const double visibleLength = work.item    ? model::itemLengthBeats(s, *s.items.find(*work.item))
                                 : automation ? s.autoItems.find(*automation)->length
                                              : work.recipe.length;
    if (a.at && *a.at >= visibleLength)
        return Error("music.timing", "the trace beat lies outside the item", "/at",
                     "give a relative beat from zero up to the item length");
    if (envelope)
        SUPPLE_TRY(bindLane(work, *envelope, automation, op == Operation::Automate, a.cover));
    // An embedded recording can replace a missing take input. Resolve
    // the old one only once the file has been read on the worker.
    if (a.refreshInput) {
        if (!work.recipe.input || !work.recipe.input->item)
            return Error("music.input", "no original audio item is known", "/expect_input_hash",
                         "choose an audio item with input before refreshing this score");
        a.input = work.recipe.input->item->str();
    }
    if (a.input && a.input->starts_with("sample:")) {
        if (drawing || op == Operation::Automate)
            return Error("music.input", "a drawing needs project audio", "/input",
                         "write a take with the sample first, then choose its saved input");
        work.sampleInput = *a.input;
    } else if (!voice || a.input)
        SUPPLE_TRY(bindInput(work, a.input));
    if (a.source) work.recipe.source = *a.source;
    if (a.patch && !voice) {
        auto edited = patch(work.recipe.source, *a.patch);
        if (!edited) return edited.error();
        work.recipe.source = std::move(*edited);
    }
    if (a.seed) work.recipe.seed = *a.seed;
    if (a.name) work.name = *a.name;
    work.adjustments.insert(work.defaults.begin(), work.defaults.end());
    if (a.controls) {
        if (a.controls->size() > 64)
            return Error("music.control", "too many control values", "/controls",
                         "pass at most 64 controls");
        for (const auto& [key, value] : *a.controls) {
            work.controls[key] = value;
            // The editor recalls only its overrides. An explicit set to
            // the current default instead lets the code take over again.
            if (a.recall)
                work.adjustments[key] = value;
            else
                work.adjustments.erase(key);
        }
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
        SUPPLE_TRY(prepareMix(host, work));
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

Result<music::Program> compileScore(Request& work, const ScoreArgs& args, Operation op,
                                    const std::function<bool()>& cancelled,
                                    music::StageEdit* stageEdit) {
    const auto& s = work.snapshot;
    const auto& recipe = work.recipe;
    if (args.voiceFile || work.installed) {
        auto file = work.installed ? readInstrument(*work.voiceCache, *work.installed, cancelled)
                                   : readVoiceFile(*work.voiceCache, *args.voiceFile,
                                                   args.voiceHash, cancelled);
        if (!file) return file.error();
        work.voiceFile = *file;
        if (!args.source) work.recipe.source = (*file)->source;
        if (!args.seed && (!args.item || !args.source)) work.recipe.seed = (*file)->seed;
        if ((*file)->sound && work.installed) {
            const auto selector = sampleSelector(work.installed->script,
                                                 std::string_view((*file)->media.hash).substr(7));
            if (!args.input || work.sampleInput == selector) {
                work.sampleInput = selector;
                work.recording = *file;
            }
        }
        if (!args.input && (*file)->sound)
            work.recording = *file;
        else if (!args.input)
            SUPPLE_TRY(bindInput(work, std::nullopt));
        if (args.patch) {
            auto edited = patch(work.recipe.source, *args.patch);
            if (!edited) return edited.error();
            work.recipe.source = std::move(*edited);
        }
    }
    if (!work.sampleInput.empty() && !work.recording) {
        auto sample = readSample(*work.voiceCache, work.scriptDir, work.sampleInput, cancelled);
        if (!sample) return sample.error();
        work.recording = *sample;
    }
    if (work.recording) {
        const auto& media = work.recording->media;
        work.recipe.input = model::MusicInput{media.hash, 0, static_cast<int>(media.frames)};
    }
    if (args.expectInputHash) {
        if (!work.recipe.input)
            return Error("music.input", "there is no recording to check", "/expect_input_hash",
                         "supply input or omit expect_input_hash");
        if (rangeHash(*work.recipe.input) != *args.expectInputHash)
            return Error("music.stale", "the selected audio has changed", "/expect_input_hash",
                         "check the input again and use its new range_hash");
    }
    SUPPLE_TRY(readPart(work, args.expectPartHash));
    std::optional<music::EditedMidi> edits;
    if (args.edits == "keep" || args.expectMidiHash) {
        const auto* take = work.previous ? s.takes.find(*work.previous) : nullptr;
        const auto* source = take && take->source ? s.midi.find(*take->source) : nullptr;
        if (!source)
            return Error("music.edits", "piano-roll edits need an existing generated MIDI take",
                         args.edits ? "/edits" : "/expect_midi_hash",
                         "give item for a MIDI take, or omit the MIDI options");
        const auto hash = midiHash(*source);
        if (args.expectMidiHash && *args.expectMidiHash != hash)
            return Error("music.stale", "the piano roll has changed", "/expect_midi_hash",
                         "read the current notes and midi_hash before trying again");
        if (args.edits == "keep") {
            const auto* original = originalMidi(*source, *take->music, hash);
            if (!original)
                return Error("music.edits", "the original generated notes are unavailable",
                             "/edits", "choose leave to keep the edits on the previous take");
            edits.emplace(*original, source->sequence, s.items.find(*work.item)->loop);
            if (args.codeLanes) edits->codeLanes = *args.codeLanes;
        }
    }
    auto input = loadInput(work, cancelled);
    if (!input) return input.error();
    music::Context c{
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
        laneContext(work),
        edits,
        recipe.part ? &recipe.part->sequence : nullptr};
    if (args.event && args.word)
        c.tryWord =
            music::WordTrial{static_cast<std::size_t>(*args.event - 1), *args.word,
                             op == Operation::Preview && !args.tap && !args.without && !args.swap};
    if (args.swap) {
        auto trial = args.swap->levels
                         ? music::tryHarmonics(recipe.source, c, args.strike(), args.swap->stage,
                                               *args.swap->levels, cancelled)
                         : music::tryStage(recipe.source, c, args.strike(), args.swap->stage,
                                           args.swap->op, cancelled);
        if (!trial) return trial.error();
        if (stageEdit) *stageEdit = std::move(trial->edit);
        return std::move(trial->program);
    }
    return music::compile(recipe.source, c, cancelled);
}

json::Value droppedControls(const Request& work, const music::Score& score) {
    using json::Value;
    auto dropped = Value::array();
    // A patch can rename a knob, change its range or take a different
    // branch. Report any saved setting that the new score cannot use.
    for (const auto& [name, value] : work.defaults) {
        if (work.controls.contains(name)) continue;
        const bool retained =
            std::any_of(score.controls.begin(), score.controls.end(),
                        [&](const auto& ctl) { return ctl.name == name && ctl.value == value; });
        if (!retained) dropped.push_back(Value::object({{"name", name}, {"value", value}}));
    }
    return dropped;
}
}  // namespace supple::engine::music_code

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "music_request.h"

#include <algorithm>
#include <cmath>
#include "music_automation.h"
#include "music_library.h"
#include "music_mix.h"
#include "music_rack_destination.h"
#include "supple/model/follow.h"
#include "transients.h"

namespace supple::engine::music_code {

music::Strike ScoreSpec::traced() const {
    if (const auto* e = event()) return static_cast<std::size_t>(e->event - 1);
    return *key();
}

namespace {
// The members every score command shares, copied as given.
ScoreSpec common(const CodeArgs& a) {
    ScoreSpec s;
    s.patch = a.patch;
    s.expectHash = a.expectHash;
    s.part = a.part;
    s.expectPartHash = a.expectPartHash;
    s.input = a.input;
    s.expectInputHash = a.expectInputHash;
    s.position = a.position;
    s.length = a.length;
    s.bar = a.bar;
    s.seed = a.seed;
    s.controls = a.controls;
    s.recall = a.recall;
    s.job = a.job;
    return s;
}

Status midi(ScoreSpec& s, const MidiArgs& a) {
    if (a.codeLanes && a.edits != "keep")
        return Error("music.edits", "choosing MIDI lanes needs edits=keep", "/code_lanes",
                     "choose keep or omit code_lanes for a clean take");
    s.edits = a.edits;
    s.expectMidiHash = a.expectMidiHash;
    s.codeLanes = a.codeLanes;
    return {};
}

// fx and voice_file each supply a voice. Explicit source then replaces
// its code; a library program or a lane cannot.
Status voice(ScoreSpec& s, const VoiceArgs& a, bool drawing, bool library) {
    if (a.fxHash && !a.fx)
        return Error("music.instrument", "fx_hash needs an instrument", "/fx_hash",
                     "give fx or omit the hash");
    if (a.fx && (a.voiceFile || drawing || library))
        return Error("music.instrument", "choose one source for the voice", "/fx",
                     "give fx without an instrument file, lane or library program");
    if (a.voiceHash && !a.voiceFile)
        return Error("music.voice", "voice_hash needs an instrument file", "/voice_hash",
                     "give voice_file or omit the hash");
    if (a.voiceFile && (drawing || library))
        return Error("music.voice", "choose one source for the voice", "/voice_file",
                     "give voice_file without a lane or library program");
    if (a.fx)
        s.voice = FxVoice{*a.fx, a.fxHash};
    else if (a.voiceFile)
        s.voice = FileVoice{*a.voiceFile, a.voiceHash};
    return {};
}

// A dry strike: event, or key with its touch. word goes with either.
Status strike(ScoreSpec& s, const StrikeArgs& a, bool mix, bool drawing) {
    if (!a.key && (a.instrument || a.hold || a.velocity || a.pressure || (a.word && !a.event)))
        return Error("music.key", "an instrument strike needs a key", "/key",
                     "choose a MIDI key from 0 to 127. To try only a word, give an event instead");
    if (a.key && (mix || drawing || a.event))
        return Error("music.key", "key is a dry instrument preview", "/key",
                     "give key without event, mix or a lane");
    if (a.key)
        s.strike = music::KeyPress{*a.key,
                                   a.instrument.value_or(""),
                                   a.velocity.value_or(1),
                                   a.hold.value_or(.35),
                                   a.word.value_or(""),
                                   a.pressure.value_or(0)};
    else if (a.event)
        s.strike = EventStrike{*a.event, a.word};
    return {};
}

Error noStrike() {
    return Error("music.trace", "choose one dry strike and at most one comparison", "/event",
                 "give event or key, with no mix or lane. Listen with tap or without separately");
}

// At most one of tap, without and swap, inside one dry strike.
Status listen(ScoreSpec& s, const PreviewArgs& a, bool drawing) {
    const bool struck = a.key || a.event;
    if (a.swap && (a.tap || a.without || a.mix || drawing || !struck))
        return Error("music.trace", "changing a stage needs one dry strike", "/swap",
                     "give an event or key without tap, without, mix or a lane");
    if (a.swap && (a.swap->op == "harmonics") != a.swap->levels.has_value())
        return Error("music.harmonics", "levels go with the harmonics operation", "/swap/levels",
                     "give levels for harmonics only, one entry per changed harmonic");
    if ((a.tap || a.without) && (!struck || a.mix || drawing || (a.tap && a.without)))
        return noStrike();
    if (a.swap)
        s.listen = *a.swap;
    else if (a.tap)
        s.listen = Tap{*a.tap};
    else if (a.without)
        s.listen = Without{*a.without};
    return {};
}

// The destination members a command accepts; absent ones stay empty.
struct Places {
    std::optional<std::string> item, track, env, automation, name, rack;
    bool newTrack = false, cover = false;
};

// One of item, track, new_track, env or automation_item. An existing item
// or drawing supplies its own track, start and length.
Status destination(ScoreSpec& s, Operation op, const Places& p, const CodeArgs& a) {
    const bool drawing = p.env || p.automation;
    if (op == Operation::Preview && !s.mix && (p.track || p.newTrack))
        return Error("music.destination", "a track is only heard in the mix", "/mix",
                     "set mix to true or omit the track for a dry preview");
    if ((p.env && p.automation) || (drawing && (p.track || p.newTrack || p.item)) ||
        (!drawing && (p.cover || op == Operation::Automate)))
        return Error("music.destination", "choose one lane or automation item", "/env",
                     "give env for a new drawing or automation_item to revisit one");
    if (a.expectHash && !p.automation && !p.item)
        return Error("music.destination", "expect_hash needs an existing recipe", "/expect_hash",
                     "give item or automation_item, or use library_hash with a library program");
    if (p.automation && (a.length || a.position || a.bar || p.name))
        return Error("music.destination", "the automation item owns its name, start and length",
                     "/automation_item", "move or rename the drawing with autoitem.set");
    if (p.rack && (p.track || p.item))
        return Error("music.destination", "a rack chooses its own channel",
                     p.item ? "/item" : "/track",
                     "give rack alone, with new_track true for a new routed channel, or revise "
                     "the item it wrote with item");
    if (p.newTrack && (p.track || p.item))
        return Error("music.destination", "new_track needs no other destination", "/new_track",
                     "choose new_track, track or item");
    if (p.item && (p.track || a.position || a.length || a.bar))
        return Error("music.destination", "an existing item supplies its track, start and length",
                     "/item", "give item alone or create another item with track");
    if (!p.item && !p.automation && a.position && a.bar)
        return Error("music.position", "two starts supplied", "/position", "give position or bar");
    const bool placing = op == Operation::Write || (s.mix && !drawing);
    if (!p.item && !drawing && placing && !p.newTrack && !p.track && !p.rack)
        return Error("music.destination", "a new item needs a channel", "/track",
                     "give an existing channel id from track.list");
    if (p.automation)
        s.destination = DrawingTarget{*p.automation};
    else if (p.env)
        s.destination = LaneTarget{*p.env};
    else if (p.item)
        s.destination = ItemTarget{*p.item};
    else if (p.rack)
        s.destination = RackTarget{*p.rack, p.newTrack};
    else if (p.newTrack)
        s.destination = NewTrackTarget{};
    else if (p.track)
        s.destination = TrackTarget{*p.track};
    s.cover = p.cover;
    s.name = p.name;
    return {};
}

// A larger profile is for a background check, dry preview or write only. A
// mix, and a lane, which is always mixed, keep the limits their write uses,
// so a drawing's blocked report stays true of music.automate.
Status profile(ScoreSpec& s, const ProfileArgs& a, bool job, bool mix, bool drawing) {
    if (!a.profile) return {};
    s.profileGiven = true;
    if (*a.profile == music::Profile::Interactive) return {};
    if (!job)
        return Error("music.profile", "a background or extended profile runs only as a job",
                     "/profile", "set job true, or omit profile");
    if (drawing)
        return Error("music.profile", "a drawing uses the interactive profile", "/profile",
                     "omit profile; music.automate writes under the interactive limits");
    if (mix)
        return Error("music.profile", "a mix preview uses the interactive profile", "/profile",
                     "omit profile, or preview the score without mix");
    s.profile = *a.profile;
    return {};
}

// A write or revision of an item keeps the profile its take was written
// under unless the caller names one, and like any larger profile it needs a
// job. Other operations use the spec's profile; a drawing is interactive.
Status savedProfile(Request& work, const ScoreSpec& a, Operation op,
                    const model::MusicRecipe& prior, bool drawing) {
    const auto where = drawing ? "/automation_item" : "/item";
    if (drawing) {
        if (op == Operation::Automate && prior.profile != "interactive")
            return Error("music.profile",
                         "the drawing was saved under the " + prior.profile + " profile",
                         "/automation_item",
                         "a drawing uses the interactive profile. Draw it again with env");
        return {};
    }
    if (op != Operation::Write || a.profileGiven) return {};
    const auto saved = music::profileNamed(prior.profile);
    if (!saved)
        return Error("music.profile",
                     "cannot regenerate under the " + prior.profile + " profile in this build",
                     where,
                     "the saved result still plays. Give profile to write it under a known one");
    work.profile = *saved;
    if (*saved != music::Profile::Interactive && !a.job)
        return Error("music.profile",
                     "the take was written under the " + prior.profile +
                         " profile, which runs only as a job",
                     where,
                     "set job true, or give profile interactive to write it within the "
                     "interactive limits");
    return {};
}

// source or library. Without an existing item, a voice can stand in.
Status code(ScoreSpec& s, const CodeArgs& a) {
    if (a.library) {
        if (a.source)
            return Error("music.source", "two music sources", "/library", "give library or source");
        s.code = LibraryCode{*a.library, a.libraryHash};
    } else if (a.libraryHash) {
        return Error("music.library.name", "library_hash needs a program name", "/library",
                     "give library with its hash, or omit both");
    } else if (a.source) {
        s.code = InlineCode{*a.source};
    }
    if (!s.item() && !s.automation() && std::holds_alternative<std::monostate>(s.code) &&
        std::holds_alternative<std::monostate>(s.voice))
        return Error("music.source", "a score needs a source", "/source",
                     "supply source, library, voice_file, fx or an existing music item");
    return {};
}
}  // namespace

Result<ScoreSpec> validate(const CheckArgs& a) {
    auto s = common(a);
    SUPPLE_TRY(midi(s, a));
    SUPPLE_TRY(voice(s, a, a.env || a.automation, a.library.has_value()));
    SUPPLE_TRY(destination(
        s, Operation::Check,
        {.item = a.item, .env = a.env, .automation = a.automation, .cover = a.cover}, a));
    SUPPLE_TRY(code(s, a));
    SUPPLE_TRY(profile(s, a, a.job, false, a.env || a.automation));
    s.at = a.at;
    return s;
}

Result<ScoreSpec> validate(const TraceArgs& a) {
    auto s = common(a);
    SUPPLE_TRY(voice(s, a, false, a.library.has_value()));
    if (!a.event && !a.key) return noStrike();
    SUPPLE_TRY(strike(s, a, false, false));
    SUPPLE_TRY(destination(s, Operation::Trace, {.item = a.item}, a));
    SUPPLE_TRY(code(s, a));
    return s;
}

Result<ScoreSpec> validate(const PreviewArgs& a) {
    auto s = common(a);
    SUPPLE_TRY(midi(s, a));
    if (a.job && a.includeAudio.value_or(false))
        return Error("music.job", "inline audio is available only for a synchronous preview",
                     "/job", "omit job or set include_audio to false");
    const bool drawing = a.env || a.automation;
    s.mix = a.mix;
    SUPPLE_TRY(voice(s, a, drawing, a.library.has_value()));
    SUPPLE_TRY(listen(s, a, drawing));
    SUPPLE_TRY(strike(s, a, a.mix, drawing));
    SUPPLE_TRY(destination(s, Operation::Preview,
                           {.item = a.item,
                            .track = a.track,
                            .env = a.env,
                            .automation = a.automation,
                            .newTrack = a.newTrack,
                            .cover = a.cover},
                           a));
    SUPPLE_TRY(code(s, a));
    if (a.loop && !a.play)
        return Error("music.preview", "loop requires a device audition", "/loop",
                     "set play to true or omit loop");
    if ((drawing || a.mix) && a.event)
        return Error("music.event", "a solo event is only available in a dry preview", "/event",
                     "omit event to preview the mix");
    if (a.play && a.includeAudio.value_or(false))
        return Error("music.preview", "a device audition has no inline audio", "/include_audio",
                     "omit include_audio to listen on the device, or omit play for a file");
    SUPPLE_TRY(profile(s, a, a.job, a.mix, drawing));
    s.play = a.play;
    return s;
}

Result<ScoreSpec> validate(const WriteArgs& a) {
    auto s = common(a);
    SUPPLE_TRY(midi(s, a));
    SUPPLE_TRY(voice(s, a, false, a.library.has_value()));
    SUPPLE_TRY(destination(
        s, Operation::Write,
        {.item = a.item, .track = a.track, .name = a.name, .rack = a.rack, .newTrack = a.newTrack},
        a));
    SUPPLE_TRY(code(s, a));
    SUPPLE_TRY(profile(s, a, a.job, false, false));
    return s;
}

Result<ScoreSpec> validate(const InstrumentArgs& a) {
    auto s = common(a);
    if (a.target == "fx") {
        if (!a.fx || !a.fxHash)
            return Error("music.target", "revising an instrument needs fx and fx_hash",
                         a.fx ? "/fx_hash" : "/fx",
                         "read the voice with music.check and pass its fx_hash");
        if (a.item)
            return Error("music.target", "an instrument revision does not edit an item", "/item",
                         "use the instrument's fx and its independent source or patch");
    }
    SUPPLE_TRY(voice(s, a, false, a.library.has_value()));
    if ((a.target == "file") != a.path.has_value())
        return Error("music.target", "an instrument filename and target=file go together", "/path",
                     "give target=file and a new absolute .instrument path, or omit path");
    SUPPLE_TRY(destination(s, Operation::Instrument, {.item = a.item}, a));
    SUPPLE_TRY(code(s, a));
    if (a.copyNotes && a.target != "track")
        return Error("music.target", "copy_notes needs a new track", "/target",
                     "set target to track");
    // A rack instrument is one named voice in one existing rack.
    if ((a.target == "rack") != a.rack.has_value())
        return Error("music.target", "a rack and target=rack go together",
                     a.rack ? "/rack" : "/target",
                     a.rack ? "set target to rack, or omit rack"
                            : "give the rack (rack.list) that receives the instrument");
    if (a.target == "rack" && !a.instrument)
        return Error("music.target", "a rack instrument needs its voice name", "/instrument",
                     "name the instrument(...) voice to install in the rack");
    return s;
}

Result<ScoreSpec> validate(const AutomateArgs& a) {
    auto s = common(a);
    SUPPLE_TRY(destination(
        s, Operation::Automate,
        {.env = a.env, .automation = a.automation, .name = a.name, .cover = a.cover}, a));
    SUPPLE_TRY(code(s, a));
    return s;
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

Result<Request> request(EngineApp& host, const ScoreSpec& a, Operation op) {
    Request work;
    work.profile = a.profile;
    const auto* item = a.item();
    const auto* drawn = a.automation();
    const auto* lane = std::get_if<LaneTarget>(&a.destination);
    const auto* track = std::get_if<TrackTarget>(&a.destination);
    const bool newTrack = std::holds_alternative<NewTrackTarget>(a.destination);
    const bool drawing = a.drawing();
    const bool voice = !std::holds_alternative<std::monostate>(a.voice);
    const auto* library = std::get_if<LibraryCode>(&a.code);
    std::optional<std::string> source, name = a.name, input = a.input;
    if (const auto* text = std::get_if<InlineCode>(&a.code)) source = text->text;
    std::optional<int> seed = a.seed;
    std::optional<double> length = a.length;
    bool usePartLength = !item && !drawn && !length;
    const bool usePartStart = !item && !drawn && !a.position && !a.bar;
    const bool placing = op == Operation::Write || (a.mix && !drawing);
    if (library) {
        auto entry = readLibraryScore(host, library->name);
        if (!entry) return entry.error();
        if (library->hash && *library->hash != entry->hash)
            return Error("music.library.changed", "the saved music program has changed",
                         "/library_hash", "inspect the current program with music.library.get");
        // A part-aware library score follows the selected performance.
        // Other programs keep their own example span, even with a part.
        if (!entry->usesPart) usePartLength = false;
        source = std::move(entry->source);
        if (!seed) seed = entry->seed;
        if (!item && !drawn && !length) length = entry->length;
        if (!item && !drawn && !name) name = library->name;
        work.defaults = std::move(entry->controls);
        work.libraryHash = std::move(entry->hash);
    }
    work.snapshot = host.view();
    auto& s = work.snapshot;
    work.target = renderTarget(host);
    if (const auto* fx = std::get_if<FxVoice>(&a.voice)) {
        auto id = existing<model::FxInstance>(s, fx->fx, "/fx");
        if (!id) return id.error();
        auto instrument = captureInstrument(host, *id);
        if (!instrument) return instrument.error();
        if (fx->hash && *fx->hash != instrument->hash)
            return Error("music.stale", "the instrument on the track has changed", "/fx_hash",
                         "inspect the current settings with music.check before revising it");
        work.installed = std::move(*instrument);
    }
    work.projectDir = host.projectDir();
    work.mediaDir = host.mediaDir();
    work.scriptDir = host.scriptDir();
    work.previews = host.rendersDir() / "auditions";
    work.newTrack = newTrack;
    std::optional<Id> envelope, automation;
    const model::MusicRecipe* prior = nullptr;
    if (drawn) {
        auto id = generatedCurve(s, drawn->automation);
        if (!id) return id.error();
        automation = *id;
        const auto& ai = *s.autoItems.find(*id);
        prior = &*ai.music;
        envelope = ai.envelope;
        work.name = ai.name;
        work.position = ai.position;
        work.recipe.length = prior->length;
    } else if (item) {
        auto id = musicItem(s, item->item);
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
        if (lane) {
            auto id = existing<model::Envelope>(s, lane->env, "/env");
            if (!id) return id.error();
            envelope = *id;
        }
        work.position = beatsOf(s, a.position, a.bar);
        work.recipe.length = length.value_or(4);
        if (track) {
            auto id = existing<model::Track>(s, track->track, "/track");
            if (!id) return id.error();
            work.track = *id;
        }
        if (const auto* rack = a.rack()) SUPPLE_TRY(bindRack(work, rack->rack, rack->newTrack));
    }
    if (prior) {
        work.recipeHash = recipeHash(*prior);
        if (a.expectHash && *a.expectHash != work.recipeHash)
            return Error("music.stale", "the saved recipe has changed", "/expect_hash",
                         "read the current program with music.get before revising it");
        if (prior->language != music::kLanguage)
            return Error("music.language", "cannot run " + prior->language + " in this build",
                         drawn ? "/automation_item" : "/item",
                         "the saved result still plays. Use music.get to inspect it");
        SUPPLE_TRY(savedProfile(work, a, op, *prior, drawn != nullptr));
        work.recipe.seed = prior->seed;
        // With explicit code, a voice supplies its recording only. If it
        // has no recording, keep the take's own binding.
        if (!voice || source) work.recipe.input = prior->input;
        work.recipe.part = prior->part;
        work.recipe.source = prior->source;
        if (!library && (!voice || source) && !a.recall && (!source || *source == prior->source)) {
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
    if (placing && !work.newTrack)
        SUPPLE_TRY(destination(s, *work.track, work.item, work.previous));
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
        input = work.recipe.input->item->str();
    }
    if (input && input->starts_with("sample:")) {
        if (drawing || op == Operation::Automate)
            return Error("music.input", "a drawing needs project audio", "/input",
                         "write a take with the sample first, then choose its saved input");
        work.sampleInput = *input;
    } else if (!voice || input)
        SUPPLE_TRY(bindInput(work, input));
    if (source) work.recipe.source = *source;
    if (a.patch && !voice) {
        auto edited = patch(work.recipe.source, *a.patch);
        if (!edited) return edited.error();
        work.recipe.source = std::move(*edited);
    }
    if (seed) work.recipe.seed = *seed;
    if (name) work.name = *name;
    // A take records the limits that accepted it, so it regenerates under them.
    if (op == Operation::Write) work.recipe.profile = std::string(music::profileName(work.profile));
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
    if (op == Operation::Preview && (drawing || a.mix)) SUPPLE_TRY(prepareMix(host, work));
    if (a.play) {
        if (!host.engine())
            return Error("engine.stopped", "the engine is not running", "/play",
                         "start the audio engine or omit play to render a file");
        work.deviceRate = host.engine()->config().sampleRate;
        work.auditionFrames = host.options().auditionMaxFrames;
        work.auditionTicket = host.reserveAudition();
    }
    return work;
}

Result<music::Program> compileScore(Request& work, const ScoreSpec& args, Operation op,
                                    const std::function<bool()>& cancelled,
                                    music::StageEdit* stageEdit, std::optional<Error>* refusal) {
    const auto& s = work.snapshot;
    const auto& recipe = work.recipe;
    const auto* voiceFile = std::get_if<FileVoice>(&args.voice);
    const bool explicitCode = std::holds_alternative<InlineCode>(args.code);
    if (voiceFile || work.installed) {
        auto file = work.installed ? readInstrument(*work.voiceCache, *work.installed, cancelled)
                                   : readVoiceFile(*work.voiceCache, voiceFile->path,
                                                   voiceFile->hash, cancelled);
        if (!file) return file.error();
        work.voiceFile = *file;
        if (!explicitCode) work.recipe.source = (*file)->source;
        if (!args.seed && (!args.item() || !explicitCode)) work.recipe.seed = (*file)->seed;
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
        op == Operation::Check || op == Operation::Instrument || args.strike.has_value(),
        op == Operation::Instrument || op == Operation::Check || args.key() != nullptr,
        args.recall,
        *input,
        detectTransients,
        work.defaults,
        laneContext(work),
        edits,
        recipe.part ? &recipe.part->sequence : nullptr};
    c.profile = work.profile;
    if (const auto* event = args.event(); event && event->word)
        c.tryWord = music::WordTrial{
            static_cast<std::size_t>(event->event - 1), *event->word,
            op == Operation::Preview && std::holds_alternative<std::monostate>(args.listen)};
    if (const auto* swap = std::get_if<StageSwap>(&args.listen)) {
        auto trial = swap->levels ? music::tryHarmonics(recipe.source, c, args.traced(),
                                                        swap->stage, *swap->levels, cancelled)
                                  : music::tryStage(recipe.source, c, args.traced(), swap->stage,
                                                    swap->op, cancelled);
        if (!trial) return trial.error();
        if (stageEdit) *stageEdit = std::move(trial->edit);
        return std::move(trial->program);
    }
    auto program = music::compile(recipe.source, c, cancelled);
    if (program && refusal && c.profile != music::Profile::Interactive) {
        // Within Interactive's own limits, so this costs at most one
        // interactive evaluation; the sound would be the same.
        c.profile = music::Profile::Interactive;
        auto plain = music::compile(recipe.source, c, cancelled);
        if (!plain && plain.error().code == "job.cancelled") return plain.error();
        if (!plain) *refusal = std::move(plain).error();
    }
    return program;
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

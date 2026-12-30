// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// clip.*: what the launcher's cells hold (ADR-0097). Launching is launch.*.
#include <algorithm>
#include <cmath>

#include "commands/command_helpers.h"
#include "commands/owner_args.h"
#include "launcher/clip_checks.h"
#include "launcher/clip_context.h"
#include "launcher/clip_conversion.h"
#include "launcher/launcher_args.h"
#include "project/media_import.h"
#include "supple/model/active_take.h"
#include "supple/model/context.h"
#include "supple/model/follow.h"
#include "supple/model/launcher.h"
#include "supple/model/schemas.h"
#include "supple/model/take_copy.h"

namespace supple::engine {
namespace {

// A place in the project to read the context from (clip.add, clip.set): a bar, or beats.
struct ContextAtArg {
    std::optional<std::int64_t> bar;
    std::optional<double> at;
};

struct ClipAddArgs {
    std::string track, scene;
    std::optional<std::string> notation, audioFile, midiFile, item, name;
    std::optional<int> midiTrack, midiChannel;  // the part of midiFile
    bool pooled = false;
    std::optional<std::string> context;
    std::optional<ContextAtArg> contextAt;
    std::optional<model::ClipFollow> follow;
    std::optional<model::MediaSource> media;  // what the file held (ImportedFile)
    std::optional<std::string> midiData;
};

struct ClipAddResult {
    std::string clip;
    std::vector<std::string> takes;
    std::optional<std::string> source;
    std::string kind;
    double length = 0;
    std::optional<std::vector<std::string>> warnings;
};

struct LoopArg {
    bool on = false;
    std::optional<double> start, length;
};

struct ClipSetArgs {
    std::string clip;
    std::optional<std::string> name, color;
    std::optional<bool> mute;
    std::optional<double> gainDb, length, fadeIn, fadeOut;
    std::optional<model::FadeShape> fadeInShape, fadeOutShape;
    std::optional<LoopArg> loop;
    std::optional<model::ClipMode> mode;
    schema::Clearable<model::LaunchQuantize> quantize;  // null: the project's
    std::optional<std::string> context;
    std::optional<ContextAtArg> contextAt;
    std::optional<model::ClipFollow> follow;
};

struct ClipRef {
    std::string clip;
};

struct ClipMoveArgs {
    std::string clip;
    std::optional<std::string> track, scene;
};

struct ClipDuplicateArgs {
    std::string clip;
    std::optional<std::string> track, scene;
    bool pooled = false;
};

schema::Schema<model::ClipFollow> clipFollowArgSchema() {
    return model::schemaOf<model::ClipFollow>().doc(
        "How the clip's notes are mapped when it is laid on the timeline: "
        "none (default), key or chords. Needs a MIDI clip with a key at its start.");
}

schema::Schema<ContextAtArg> contextAtSchema() {
    return schema::object<ContextAtArg>("context_at")
        .field("bar", &ContextAtArg::bar, schema::integer().range(1, 1000000))
        .field("at", &ContextAtArg::at, schema::number().min(0))
        .build()
        .doc(
            "A place in the project, by bar or in beats: the clip takes the key and chords "
            "holding there, and the changes up to its length after it.");
}

schema::Schema<ClipAddArgs> clipAddArgsSchema() {
    return schema::object<ClipAddArgs>("clip_add_args")
        .field("track", &ClipAddArgs::track, idArg("tr", "Track"))
        .field("scene", &ClipAddArgs::scene, idArg("sc", "Scene"))
        .field("notation", &ClipAddArgs::notation)
        .field("audio_file", &ClipAddArgs::audioFile)
        .field("midi_file", &ClipAddArgs::midiFile)
        .field("midi_track", &ClipAddArgs::midiTrack, midiTrackArg())
        .field("midi_channel", &ClipAddArgs::midiChannel, midiChannelArg())
        .field("item", &ClipAddArgs::item, idArg("it", "Item"))
        .field("pooled", &ClipAddArgs::pooled)
        .defaultValue(false)
        .field("name", &ClipAddArgs::name)
        .field("context", &ClipAddArgs::context,
               schema::string().doc("The key and chords the clip was written against, as a lead "
                                    "sheet in clip bars (bar 1 is the clip's start): "
                                    "\"1: key D minor {Dm}:w\". \"\" is none."))
        .field("context_at", &ClipAddArgs::contextAt, contextAtSchema())
        .field("follow", &ClipAddArgs::follow, clipFollowArgSchema())
        .field("media", &ClipAddArgs::media, importedMediaArg())
        .field("midi_data", &ClipAddArgs::midiData, importedMidiArg())
        .build();
}

schema::Schema<ClipSetArgs> clipSetArgsSchema() {
    auto loop = schema::object<LoopArg>("clip_loop_arg")
                    .field("on", &LoopArg::on)
                    .field("start", &LoopArg::start, schema::number().min(0))
                    .field("length", &LoopArg::length)
                    .build();
    return schema::object<ClipSetArgs>("clip_set_args")
        .field("clip", &ClipSetArgs::clip, idArg("cl", "Clip"))
        .field("name", &ClipSetArgs::name)
        .field("color", &ClipSetArgs::color)
        .field("mute", &ClipSetArgs::mute)
        .field("gain_db", &ClipSetArgs::gainDb, contentGainArg())
        .field("fade_in", &ClipSetArgs::fadeIn,
               schema::number().min(0).doc("Seconds of take time, from each pass's start."))
        .field("fade_in_shape", &ClipSetArgs::fadeInShape, model::schemaOf<model::FadeShape>())
        .field("fade_out", &ClipSetArgs::fadeOut,
               schema::number().min(0).doc("Seconds of take time, to each pass's end."))
        .field("fade_out_shape", &ClipSetArgs::fadeOutShape, model::schemaOf<model::FadeShape>())
        .field("length", &ClipSetArgs::length)
        .field("loop", &ClipSetArgs::loop, loop)
        .field("mode", &ClipSetArgs::mode, model::schemaOf<model::ClipMode>())
        .field("quantize", &ClipSetArgs::quantize, schema::clearable(model::launchQuantizeSchema()))
        .field("context", &ClipSetArgs::context,
               schema::string().doc("As clip.add's: the lead sheet in clip bars; \"\" clears the "
                                    "context."))
        .field("context_at", &ClipSetArgs::contextAt, contextAtSchema())
        .field("follow", &ClipSetArgs::follow, clipFollowArgSchema())
        .build();
}

Status checkClipLength(double length, const std::string& path) {
    if (!(std::isfinite(length) && length > 0))
        return Error("clip.length", "a clip's length must be above 0", path,
                     "give a positive length in the clip's unit (beats for MIDI, seconds for "
                     "audio)");
    return {};
}

double roundUpToBars(const model::Session& s, double beats) {
    const double bar = firstBarBeats(s);
    const double bars = std::max(1.0, std::ceil(beats / bar - 1e-9));
    return bars * bar;
}

// The beat a context_at names: a bar of the project, or beats; exactly one.
Result<double> contextPlace(const model::Session& s, const ContextAtArg& at,
                            const std::string& path) {
    if (at.bar.has_value() == at.at.has_value())
        return Error("clip.context_args", "context_at takes bar or at, one of them", path,
                     "e.g. {\"bar\": 9}, or {\"at\": 32} in beats");
    return beatsOf(s, at.at, at.bar);
}

// The context a command states for a clip of `kind` and `length`: its `context` text, the
// project's context under `at`, or (clip.add {item}) under the item. `text` is what
// history records for the resolved arguments. Nothing stated: nullopt.
struct Stated {
    std::optional<std::vector<model::ContextPoint>> points;
    std::string text;
};

Result<Stated> statedContext(Context& ctx, const model::Session& s, model::ClipKind kind,
                             double length, const std::optional<std::string>& text,
                             const std::optional<ContextAtArg>& at,
                             std::optional<std::pair<double, double>> underItem) {
    if (text && at)
        return Error("clip.context_args", "give context or context_at, not both", "/context_at",
                     "context is the lead sheet text; context_at reads the project's context");
    Stated out;
    const bool audio = kind == model::ClipKind::Audio;
    if (text) {
        auto points = detail::clipContextFromText(s, *text, kind, length, "/context");
        if (!points) return std::move(points).error();
        out.points = std::move(*points);
    } else if (at || underItem) {
        double from = 0, span = length;
        if (at) {
            auto place = contextPlace(s, *at, "/context_at");
            if (!place) return std::move(place).error();
            from = *place;
        } else {
            from = underItem->first;
            span = underItem->second;
        }
        auto taken = detail::contextUnder(s, from, span, audio);
        for (const auto& n : detail::unreadableNotes(taken, at ? "/context_at" : "/item"))
            ctx.warn(n.code, n.message, n.path);
        if (at && !taken.key)
            ctx.warn("context.no_key",
                     "no key holds at " + std::string("bar ") +
                         std::to_string(s.timeMap->barBeat(from).bar) +
                         ": the clip has no key and cannot follow",
                     "/context_at");
        out.points = std::move(taken.points);
    } else {
        return out;
    }
    model::Clip shape;  // the text history records is of the points as the clip keeps them
    shape.kind = kind;
    shape.length = length;
    shape.context = *out.points;
    model::fitClipContext(shape);
    out.text = detail::clipContextText(s, shape);
    return out;
}

void warnNotes(Context& ctx, const std::vector<detail::ClipNote>& notes) {
    for (const auto& n : notes) ctx.warn(n.code, n.message, n.path);
}

void warnFit(Context& ctx, const std::vector<model::ClipContextNote>& notes) {
    for (const auto& n : notes)
        ctx.warn(n.code, n.message, n.code == "clip.follow_reset" ? "/follow" : "/context");
}

// `follow` as given for a clip with this context: the refusals of clip.add and clip.set.
Status checkFollow(const model::Clip& clip, model::ClipFollow follow) {
    if (follow == model::ClipFollow::None) return {};
    if (clip.kind == model::ClipKind::Audio)
        return Error("clip.follow_audio", "an audio clip cannot follow the context", "/follow",
                     "follow applies to MIDI clips; leave it out for audio");
    if (!model::keyAt(clip, 0))
        return Error("clip.no_key", "follow needs a key at the clip's start", "/follow",
                     "give the clip a context with a key at its start: clip.set {context: \"1: key "
                     "D minor ~:w\"} or {context_at}");
    return {};
}

class ClipAdder {
  public:
    ClipAdder(const ClipAddArgs& args, Context& ctx)
        : args_(args),
          ctx_(ctx),
          app_(app(ctx)),
          txn_(app_.txn()),
          s_(app_.view()),
          kept_{args.media, args.midiData} {}

    Result<ClipAddResult> run() {
        SUPPLE_TRY(checkPlace());
        SUPPLE_TRY(checkSource());
        SUPPLE_TRY(args_.item ? readItem() : args_.audioFile ? readAudio() : readMidi());
        SUPPLE_TRY(applyContext());
        record();
        const Id id = txn_.create(clip_);
        const model::Session after = txn_.preview();
        result_.clip = id.str();
        result_.takes = idStrings(clip_.takes);
        if (const model::Take* take = model::activeTake(after, &clip_); take && take->source)
            result_.source = take->source->str();
        result_.kind = std::string(model::clipKindName(clip_.kind));
        result_.length = clip_.length;
        return std::move(result_);
    }

  private:
    Status checkPlace() {
        auto track = existing<model::Track>(s_, args_.track, "/track");
        if (!track) return std::move(track).error();
        SUPPLE_TRY(checkClipTrack(s_, *track, "/track"));
        auto scene = sceneArg(s_, args_.scene, "/scene");
        if (!scene) return std::move(scene).error();
        SUPPLE_TRY(checkCellFree(s_, *track, *scene, "/scene"));
        if (s_.clips.size() >= model::kMaxClips)
            return Error("clip.limit",
                         "the project has " + std::to_string(model::kMaxClips) + " clips", {},
                         "remove clips first (clip.remove)");
        clip_.track = *track;
        clip_.scene = *scene;
        clip_.name = args_.name.value_or("");
        return {};
    }
    Status checkSource() const {
        const int sources = int(args_.notation.has_value()) + int(args_.audioFile.has_value()) +
                            int(args_.midiFile.has_value()) + int(args_.item.has_value());
        if (sources > 1)
            return Error("clip.source", "give one source at most", {},
                         "give one of notation, audio_file, midi_file or item");
        if ((args_.midiTrack || args_.midiChannel) && !args_.midiFile)
            return Error("clip.source", "a MIDI track or channel is one of a midi_file",
                         args_.midiTrack ? "/midi_track" : "/midi_channel", "give midi_file too");
        if ((args_.media && !args_.audioFile) || (args_.midiData && !args_.midiFile))
            return Error("clip.source", "what a file held goes with the file",
                         args_.media && !args_.audioFile ? "/media" : "/midi_data",
                         "leave it out, or give audio_file or midi_file too");
        if (args_.pooled && !args_.item)
            return Error("clip.source", "pooled applies to a copy of an item", "/pooled",
                         "give item with pooled, or leave pooled out");
        return {};
    }

    Status readItem() {
        auto id = existing<model::Item>(s_, *args_.item, "/item");
        if (!id) return std::move(id).error();
        bool truncated = false;
        auto made =
            clipFromItem(txn_, s_, *id, args_.pooled, "/item", scalesOf(app_, s_), &truncated);
        if (!made) return std::move(made).error();
        if (truncated)
            ctx_.warn("clip.context_dropped",
                      "the item's context is longer than a clip holds: the clip has the first "
                      "points of it",
                      "/item");
        made->track = clip_.track;
        made->scene = clip_.scene;
        if (args_.name) made->name = *args_.name;  // else the item's
        clip_ = std::move(*made);
        // An item whose take follows keeps that take's context (clipFromItem); any
        // other takes the project's under it.
        if (clip_.follow == model::ClipFollow::None) {
            const model::Item& item = *s_.items.find(*id);
            under_ = {model::itemSpan(s_, item).startBeat, model::itemLengthBeats(s_, item)};
        } else {
            takeContext_ = clip_.context;
            takeFollow_ = clip_.follow;
        }
        return {};
    }

    Status readAudio() {
        auto imported = importAudioFile(app_, txn_, s_, *args_.audioFile, kept_);
        if (!imported) return std::move(imported).error().at("/audio_file");
        clip_.kind = model::ClipKind::Audio;
        clip_.length = imported->seconds;
        SUPPLE_TRY(checkClipLength(clip_.length, "/audio_file"));
        setTake(imported->source);
        return {};
    }

    // From notation, a file, or an empty bar.
    Status readMidi() {
        model::MidiSource source;
        double beats = 0;
        if (args_.notation) {
            auto compiled = compileNotationFull(s_, *args_.notation, 0);
            if (!compiled) return std::move(compiled).error();
            source = std::move(compiled->source);
            beats = compiled->beats;
            symbols_ = std::move(compiled->chords);
        } else if (args_.midiFile) {
            auto file = readMidiFile(app_, s_, *args_.midiFile, {},
                                     midiPart(args_.midiTrack, args_.midiChannel), kept_);
            if (!file)
                return std::move(file).error().at(
                    file.error().code == "midi.track_range" ? "/midi_track" : "/midi_file");
            source = std::move(file->source);
            beats = file->beats;
            if (!file->warnings.empty()) result_.warnings = std::move(file->warnings);
        }
        clip_.kind = model::ClipKind::Midi;
        clip_.length = roundUpToBars(s_, beats);
        if (!args_.notation && !args_.midiFile) {
            source.sequence.ppq = s_.project->ppq;
            source.sequence.length =
                static_cast<std::int64_t>(std::llround(clip_.length * s_.project->ppq));
        }
        setTake(txn_.create(std::move(source)));
        return {};
    }
    void setTake(Id source) {
        model::Take take;
        take.source = source;
        clip_.takes = {txn_.create(std::move(take))};
        clip_.activeTake = clip_.takes.front();
    }

    // The context the clip was written against, and its follow.
    Status applyContext() {
        auto stated = statedContext(ctx_, s_, clip_.kind, clip_.length, args_.context,
                                    args_.contextAt, under_);
        if (!stated) return std::move(stated).error();
        if (!stated->points) stated->points = std::move(takeContext_);
        std::vector<detail::ClipNote> notes;
        detail::SymbolChords chords;
        if (!symbols_.empty())
            chords =
                detail::chordsFromSymbols(s_, symbols_, s_.project->ppq, 0.0, 1.0, clip_.length);
        clip_.context = detail::composeContext(std::move(stated->points), std::move(chords), notes);
        // A following take's follow is the default only for the context it brought.
        const bool given = args_.context || args_.contextAt;
        const auto follow = args_.follow.value_or(given ? model::ClipFollow::None : takeFollow_);
        SUPPLE_TRY(checkFollow(clip_, follow));
        clip_.follow = follow;
        warnNotes(ctx_, notes);
        warnFit(ctx_, model::fitClipContext(clip_));
        if (args_.contextAt) contextThere_ = stated->text;
        return {};
    }
    // History replays what the user saw: the text that context_at read, and what a file held. An
    // item is re-read, notes and context together.
    void record() {
        if (!contextThere_ && !args_.audioFile && !args_.midiFile) return;
        ClipAddArgs resolved = args_;
        if (contextThere_) {
            resolved.contextAt.reset();
            resolved.context = contextThere_;
        }
        resolved.media = kept_.media;
        resolved.midiData = kept_.midi;
        ctx_.setResolvedArgs(clipAddArgsSchema().encode(resolved));
    }

    const ClipAddArgs& args_;
    Context& ctx_;
    EngineApp& app_;
    model::EditTxn& txn_;
    const model::Session s_;
    model::Clip clip_;
    ClipAddResult result_;
    std::vector<notation::ChordSymbol> symbols_;                   // the notation's {SYMBOL} chords
    std::optional<std::pair<double, double>> under_;               // the item's start and length
    std::optional<std::vector<model::ContextPoint>> takeContext_;  // a following take's
    model::ClipFollow takeFollow_ = model::ClipFollow::None;
    ImportedFile kept_;
    std::optional<std::string> contextThere_;  // that context_at read
};

void addClipAdd(cmd::Registry& registry) {
    Command<ClipAddArgs, ClipAddResult> c("clip.add", Kind::Edit);
    c.summary = "Add a clip to a scene's cell: from notation, a file or an item.";
    c.description =
        "One source at most: notation (as item.add's), midi_file, audio_file, or item (a "
        "copy of that item's takes; pooled shares its MIDI instead). Without one, an empty "
        "MIDI clip of one bar. A MIDI clip is measured in beats, as long as its notes "
        "rounded up to whole bars; an audio clip in seconds of take time, as long as the "
        "file. From an item, the length, loop and take envelopes convert at the tempo where "
        "the item sits; the clip is named as the item is (its active take's name) "
        "unless name is given. Clips live on channels, one per (track, scene). A clip keeps "
        "the key and chords it was written against (context): as a lead sheet in clip bars "
        "(\"1: key D minor {Dm}:w\"), read from the project at a place (context_at), under "
        "the item it copies, or from the {SYMBOL} chords of its notation (a stated context "
        "holding chords wins over them; clip.chords_ignored warns when they differ from it). "
        "follow (none, key or chords) "
        "needs a MIDI clip with a key at its start (clip.no_key, clip.follow_audio); laying "
        "the clip (item.add {clip}, scene.insert, arrangement.build) lays its notes as "
        "written, the take carrying the clip's context and the follow (their follow "
        "argument), so they sound as the key or chords under them say; a launched clip "
        "follows them live.";
    c.tags = {"clip launcher", "clip"};
    c.args = clipAddArgsSchema();
    c.result = schema::object<ClipAddResult>("clip_add")
                   .field("clip", &ClipAddResult::clip)
                   .field("takes", &ClipAddResult::takes)
                   .field("source", &ClipAddResult::source)
                   .field("kind", &ClipAddResult::kind)
                   .field("length", &ClipAddResult::length)
                   .field("warnings", &ClipAddResult::warnings)
                   .build();
    c.errors = withImportErrors(
        {{"clip.track", "the track is not a channel", "put clips on a channel"},
         {"scene.unknown", "no such scene", "see scene.list, or add one with scene.add"},
         {"clip.occupied", "the cell holds a clip", "choose an empty cell"},
         {"clip.source", "more than one source",
          "give one of notation, audio_file, "
          "midi_file or item"},
         {"media.changed", "a file is not what media or midi_data says",
          "leave them out, to import what is there"},
         {"clip.mixed", "the item holds MIDI and audio takes", "copy one kind"},
         {"clip.unsupported", "a take's or its effect's envelope has automation items",
          "remove its automation items (autoitem.remove) first"},
         {"clip.limit", "the project has 16384 clips", "remove clips first"},
         {"clip.context_args", "context and context_at together",
          "give one: the text, or a place to read"},
         {"clip.context_syntax", "the context text does not read",
          "write a lead sheet in clip bars: 1: key D minor {Dm}:w"},
         {"clip.context_range", "a context point at or past the clip's end",
          "move it earlier or lengthen the clip"},
         {"clip.context_audio", "a chord, or a key after the start, on an audio clip",
          "an audio clip's context is a key at the start of bar 1"},
         {"clip.no_key", "follow without a key at the clip's start",
          "give the clip a context with a key at its start"},
         {"clip.follow_audio", "follow on an audio clip", "follow is for MIDI clips"}});
    c.examples = {
        {"A chorus bass line",
         j(R"({"track": "tr_1", "scene": "sc_2", "notation": "voice bass; 1: C2:h G2:h"})"),
         j(R"({"clip": "cl_2", "takes": ["tk_3"], "source": "mi_3", "kind": "midi", "length": 4.0})"),
         "song_with_clip"},
        {"A bass line written in D minor, following the key when laid",
         j(R"({"track": "tr_1", "scene": "sc_2", "notation": "voice bass; 1: D2:h A1:h", "context": "1: key D minor {Dm}:w", "follow": "key"})"),
         j(R"({"clip": "cl_2", "takes": ["tk_3"], "source": "mi_3", "kind": "midi", "length": 4.0})"),
         "song_with_clip"}};
    c.run = [](const ClipAddArgs& a, Context& ctx) { return ClipAdder(a, ctx).run(); };
    addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Allow, .copies = "item"});
}

Result<Empty> clipSet(const ClipSetArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const model::Session s = app.view();
    auto id = clipArg(s, a.clip, "/clip");
    if (!id) return std::move(id).error();
    model::Clip clip = *s.clips.find(*id);
    if (a.length) {
        SUPPLE_TRY(checkClipLength(*a.length, "/length"));
        clip.length = *a.length;
    }
    if (a.loop) {
        clip.loop.on = a.loop->on;
        if (a.loop->start) clip.loop.start = *a.loop->start;
        if (a.loop->length) clip.loop.length = *a.loop->length;
        if (clip.loop.on) SUPPLE_TRY(checkClipLength(clip.loop.length, "/loop/length"));
    }
    if (a.name) clip.name = *a.name;
    if (a.color) clip.color = *a.color;
    if (a.mute) clip.mute = *a.mute;
    if (a.gainDb) clip.gainDb = *a.gainDb;
    if (clip.kind == model::ClipKind::Midi)
        for (const auto& [given, name] :
             {std::pair{a.fadeIn.has_value() || a.fadeInShape.has_value(), "fade_in"},
              std::pair{a.fadeOut.has_value() || a.fadeOutShape.has_value(), "fade_out"}})
            if (given)
                return Error("clip.unsupported", "a MIDI clip has no fades",
                             std::string("/") + name,
                             "MIDI clips play no fades, as MIDI items play none: fade "
                             "an audio clip");
    if (a.fadeIn) clip.fadeIn.length = *a.fadeIn;
    if (a.fadeOut) clip.fadeOut.length = *a.fadeOut;
    if (a.fadeInShape) clip.fadeIn.shape = *a.fadeInShape;
    if (a.fadeOutShape) clip.fadeOut.shape = *a.fadeOutShape;
    if (a.mode) clip.mode = *a.mode;
    // The clip's context and follow: stated against the clip as it will be.
    auto stated =
        statedContext(ctx, s, clip.kind, clip.length, a.context, a.contextAt, std::nullopt);
    if (!stated) return std::move(stated).error();
    if (stated->points) clip.context = std::move(*stated->points);
    if (a.follow) {
        SUPPLE_TRY(checkFollow(clip, *a.follow));
        clip.follow = *a.follow;
    }
    warnFit(ctx, model::fitClipContext(clip));
    if (a.contextAt) {
        ClipSetArgs resolved = a;
        resolved.contextAt.reset();
        resolved.context = stated->text;
        ctx.setResolvedArgs(clipSetArgsSchema().encode(resolved));
    }
    if (a.quantize) clip.quantize = *a.quantize;
    app.txn().modify<model::Clip>(*id, [&](model::Clip& c2) { c2 = clip; });
    return Empty{};
}

void addClipSet(cmd::Registry& registry) {
    Command<ClipSetArgs, Empty> c("clip.set", Kind::Edit);
    c.summary = "Set a clip's name, colour, mute, gain, fades, length, loop, mode or quantize.";
    c.description =
        "length and loop are in the clip's unit: beats for MIDI, seconds of take time for "
        "audio. loop: {on, start?, length?}, the window that repeats inside the clip from "
        "the take's start. mode loop repeats every length; once plays it once. quantize "
        "(bar, beat, 1/2 … 1/32, none) overrides the project's launch_quantize; null "
        "returns to it. context (a lead sheet in clip bars; \"\" clears it) or context_at "
        "(read from the project at a bar or beat) sets the key and chords the clip was "
        "written against, and follow (none, key, chords) how it is mapped when laid; "
        "shortening a clip drops the points past its end (clip.context_dropped), and a "
        "context left with no key at the start resets follow to none (clip.follow_reset). "
        "fade_in and fade_out (audio clips) shape each pass of the period, as an item's "
        "fades shape the item: in from the pass's start, out to its end.";
    c.tags = {"clip launcher", "clip"};
    c.args = clipSetArgsSchema();
    c.errors = {{"clip.length", "a length or loop length not above 0",
                 "give a positive length in the clip's unit"},
                {"clip.context_args", "context and context_at together",
                 "give one: the text, or a place to read"},
                {"clip.context_syntax", "the context text does not read",
                 "write a lead sheet in clip bars: 1: key D minor {Dm}:w"},
                {"clip.context_range", "a context point at or past the clip's end",
                 "move it earlier or lengthen the clip"},
                {"clip.context_audio", "a chord, or a key after the start, on an audio clip",
                 "an audio clip's context is a key at the start of bar 1"},
                {"clip.no_key", "follow without a key at the clip's start",
                 "give the clip a context with a key at its start"},
                {"clip.follow_audio", "follow on an audio clip", "follow is for MIDI clips"},
                {"clip.unsupported", "a fade on a MIDI clip",
                 "MIDI clips play no fades, as MIDI items play none"}};
    c.examples = {{"Play once, on the beat",
                   j(R"({"clip": "cl_1", "mode": "once", "quantize": "beat"})"), j("{}"),
                   "song_with_clip"}};
    c.sets = cmd::Sets::Values;
    c.run = clipSet;
    addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Allow});
}

void addClipRemove(cmd::Registry& registry) {
    Command<ClipRef, Empty> c("clip.remove", Kind::Edit);
    c.summary = "Remove a clip with its takes (unpooled sources go too).";
    c.tags = {"clip launcher", "clip"};
    c.args = schema::object<ClipRef>("clip_ref").field("clip", &ClipRef::clip, clipIdArg()).build();
    c.examples = {{"Remove", j(R"({"clip": "cl_1"})"), j("{}"), "song_with_clip"}};
    c.run = [](const ClipRef& a, Context& ctx) -> Result<Empty> {
        EngineApp& app = engine::app(ctx);
        const model::Session s = app.view();
        auto id = clipArg(s, a.clip, "/clip");
        if (!id) return std::move(id).error();
        SUPPLE_TRY(checkTakesLeave(s, s.clips.find(*id)->takes, "/clip"));
        model::removeClip(app.txn(), *id);
        return Empty{};
    };
    addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Allow});
}

Result<Empty> clipMove(const ClipMoveArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const model::Session s = app.view();
    auto id = clipArg(s, a.clip, "/clip");
    if (!id) return std::move(id).error();
    const model::Clip& clip = *s.clips.find(*id);
    Id track = clip.track, scene = clip.scene;
    if (a.track) {
        auto tr = existing<model::Track>(s, *a.track, "/track");
        if (!tr) return std::move(tr).error();
        SUPPLE_TRY(checkClipTrack(s, *tr, "/track"));
        track = *tr;
    }
    if (a.scene) {
        auto sc = sceneArg(s, *a.scene, "/scene");
        if (!sc) return std::move(sc).error();
        scene = *sc;
    }
    SUPPLE_TRY(checkCellFree(s, track, scene, a.scene ? "/scene" : "/track", *id));
    app.txn().modify<model::Clip>(*id, [&](model::Clip& c2) {
        c2.track = track;
        c2.scene = scene;
    });
    return Empty{};
}

void addClipMove(cmd::Registry& registry) {
    Command<ClipMoveArgs, Empty> c("clip.move", Kind::Edit);
    c.summary = "Move a clip to an empty cell in another scene, channel or both.";
    c.tags = {"clip launcher", "clip"};
    c.args = schema::object<ClipMoveArgs>("clip_move_args")
                 .field("clip", &ClipMoveArgs::clip, clipIdArg())
                 .field("track", &ClipMoveArgs::track, idArg("tr", "Track"))
                 .field("scene", &ClipMoveArgs::scene, sceneIdArg())
                 .build();
    c.errors = {{"clip.occupied", "the cell holds a clip", "choose an empty cell"},
                {"clip.track", "the track is not a channel", "choose a channel"}};
    c.examples = {
        {"To the chorus", j(R"({"clip": "cl_1", "scene": "sc_2"})"), j("{}"), "song_with_clip"}};
    c.sets = cmd::Sets::Values;
    c.run = clipMove;
    addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Allow});
}

Result<IdResult> clipDuplicate(const ClipDuplicateArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const model::Session s = app.view();
    auto id = clipArg(s, a.clip, "/clip");
    if (!id) return std::move(id).error();
    model::Clip copy = *s.clips.find(*id);
    if (a.track) {
        auto tr = existing<model::Track>(s, *a.track, "/track");
        if (!tr) return std::move(tr).error();
        SUPPLE_TRY(checkClipTrack(s, *tr, "/track"));
        copy.track = *tr;
    }
    if (a.scene) {
        auto sc = sceneArg(s, *a.scene, "/scene");
        if (!sc) return std::move(sc).error();
        copy.scene = *sc;
    }
    SUPPLE_TRY(checkCellFree(s, copy.track, copy.scene, a.scene ? "/scene" : "/track"));
    if (s.clips.size() >= model::kMaxClips)
        return Error("clip.limit", "the project has " + std::to_string(model::kMaxClips) + " clips",
                     {}, "remove clips first (clip.remove)");
    model::EditTxn& t = app.txn();
    const model::Clip& original = *s.clips.find(*id);
    auto copied = copyTakesFor(t, s, original.takes, a.pooled, {}, "/clip");
    if (!copied) return std::move(copied).error();
    copy.takes = *copied;
    copy.activeTake.reset();
    for (std::size_t k = 0; k < original.takes.size(); ++k)
        if (original.activeTake == original.takes[k]) copy.activeTake = copy.takes[k];
    const Id fresh = t.create(std::move(copy));
    return IdResult{fresh.str()};
}

void addClipDuplicate(cmd::Registry& registry) {
    Command<ClipDuplicateArgs, IdResult> c("clip.duplicate", Kind::Edit);
    c.summary = "Copy a clip and its takes to an empty cell.";
    c.description =
        "The copy's MIDI is its own unless pooled, which shares it (both clips then edit "
        "the same notes).";
    c.tags = {"clip launcher", "clip"};
    c.args = schema::object<ClipDuplicateArgs>("clip_duplicate_args")
                 .field("clip", &ClipDuplicateArgs::clip, clipIdArg())
                 .field("track", &ClipDuplicateArgs::track, idArg("tr", "Track"))
                 .field("scene", &ClipDuplicateArgs::scene, sceneIdArg())
                 .field("pooled", &ClipDuplicateArgs::pooled)
                 .defaultValue(false)
                 .build();
    c.result = idResultSchema();
    c.errors = {{"clip.occupied", "the cell holds a clip", "choose an empty cell"},
                {"clip.limit", "the project has 16384 clips", "remove clips first"}};
    c.examples = {{"Into the chorus", j(R"({"clip": "cl_1", "scene": "sc_2"})"),
                   j(R"({"id": "cl_2"})"), "song_with_clip"}};
    c.run = clipDuplicate;
    addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Allow, .copies = "clip"});
}

}  // namespace

void registerClipCommands(cmd::Registry& registry) {
    addClipAdd(registry);
    addClipSet(registry);
    addClipRemove(registry);
    addClipMove(registry);
    addClipDuplicate(registry);
}

}  // namespace supple::engine

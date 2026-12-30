// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// item.add, remove, move, set, duplicate and split.
#include <limits>
#include <set>

#include "commands/command_helpers.h"
#include "commands/owner_args.h"
#include "items/zero_crossing.h"
#include "launcher/clip_conversion.h"
#include "launcher/clip_follow.h"
#include "project/media_import.h"
#include "supple/model/active_take.h"
#include "supple/model/audio_warp.h"
#include "supple/model/follow.h"
#include "supple/model/note_gain.h"
#include "supple/model/numeric.h"
#include "supple/model/schemas.h"
#include "supple/model/take_copy.h"

namespace supple::engine {

namespace {

struct ItemAddArgs {
    std::string track;
    std::optional<double> position;  // beats
    std::optional<std::int64_t> bar;
    std::optional<double> length;  // beats
    std::optional<std::string> notation, audioFile, midiFile;
    std::optional<int> midiTrack, midiChannel;  // the part of midiFile
    std::optional<std::string> clip;            // a copy of a clip's takes
    std::optional<model::ClipFollow> follow;    // how the clip's notes follow the context
    std::optional<std::string> name;
    std::optional<model::MediaSource> media;  // what the file held (ImportedFile)
    std::optional<std::string> midiData;
};

struct ItemAddResult {
    std::string item, take;
    std::optional<std::string> source;
    double position = 0, length = 0;
    std::optional<std::vector<std::string>> warnings;
    std::optional<detail::FollowedInfo> followed;  // a clip's copy: what following did
    std::optional<std::vector<std::string>> items;
};

struct ItemRef {
    bool bypassGroups = false;
    std::string item;
};

struct ItemMoveArgs {
    bool bypassGroups = false;
    std::string item;
    std::optional<double> position;
    std::optional<std::int64_t> bar;
    std::optional<std::string> track;
};

struct ItemSetArgs {
    bool bypassGroups = false;
    std::string item;
    std::optional<double> position, length, gainDb, fadeIn, fadeOut;
    std::optional<model::FadeShape> fadeInShape, fadeOutShape;
    std::optional<std::int64_t> bar;
    std::optional<bool> mute, loop, locked;
    std::optional<std::string> name, color;
    std::optional<model::ItemTimebase> timebase;
};

struct ItemDuplicateResult {
    std::string id;
    std::vector<std::string> linked;
};

struct ItemDuplicateArgs {
    bool bypassGroups = false;
    std::string item;
    std::optional<double> to;
    std::optional<std::string> track;
    std::optional<double> fadeIn, fadeOut;
};

struct ItemSplitArgs {
    bool bypassGroups = false;
    std::string item;
    double at = 0;
    std::string snap = "none";
};

struct SplitResult {
    std::string left, right;
    std::vector<std::string> linkedLeft, linkedRight;
};

// item.add {clip}: a new item from a copy of the clip's takes, converted
// at the tempo where it lands (ADR-0097).
Result<ItemAddResult> addItemFromClip(Context& ctx, const model::Session& s, model::EditTxn& t,
                                      Id track, double pos, const std::string& text,
                                      std::optional<model::ClipFollow> follow) {
    auto id = existing<model::Clip>(s, text, "/clip");
    if (!id) return std::move(id).error();
    const model::Clip& clip = *s.clips.find(*id);
    if (clip.takes.empty() || !clip.activeTake)
        return Error("item.source", text + " has no take to lay on the timeline", "/clip",
                     "give the clip a take first (take.add), or remove it");
    SUPPLE_TRY(checkItemTrack(s, track, clip.takes, "/track"));
    const model::Take* active = s.takes.find(*clip.activeTake);
    if (!active)
        return Error("item.take", clip.activeTake->str() + " is missing", "/clip",
                     "use a current take id from take.list");
    const double end = clip.kind == model::ClipKind::Audio
                           ? s.timeMap->beatAt(s.timeMap->secondsAt(pos) + clip.length)
                           : pos + clip.length;
    auto laid =
        layClipOnTimeline(t, s, *id, track, pos, end, false, "/clip", scalesOf(app(ctx), s));
    if (!laid) return std::move(laid).error();
    // The laid takes carry the clip's context and follow: the notes sound as the key (or chords)
    // under the item says when asked to; otherwise as written, and context.mismatch says when the
    // clip's key is not the project's.
    ItemAddResult r;
    std::set<std::string> given;  // one note of a kind, however many items it makes
    for (const ItemOfClip& item : *laid) {
        std::vector<detail::ClipNote> notes;
        auto followed = detail::followPlacedItem(s, t, *id, clip, item, follow, "/clip", notes);
        if (!followed) return std::move(followed).error();
        for (const auto& n : notes)
            if (given.insert(n.code).second) ctx.warn(n.code, n.message, n.path);
        if (r.followed)
            detail::addFollowed(*r.followed, std::move(*followed));
        else
            r.followed = std::move(*followed);
    }
    const model::Session now = t.preview();
    const model::Item& first = *now.items.find(laid->front().item);
    r.item = laid->front().item.str();
    r.take = first.activeTake->str();
    if (const model::Take* tk = now.takes.find(*first.activeTake); tk && tk->source)
        r.source = tk->source->str();
    r.position = pos;
    r.length = laid->size() > 1 ? model::itemEndBeat(now, *now.items.find(laid->back().item)) - pos
                                : model::itemLengthBeats(now, first);
    r.items = furtherItems(*laid);
    return r;
}

schema::Schema<ItemAddArgs> itemAddArgsSchema() {
    return schema::object<ItemAddArgs>("item_add_args")
        .field("track", &ItemAddArgs::track, idArg("tr", "Track"))
        .field("position", &ItemAddArgs::position, schema::number().min(0).doc("Beats."))
        .field("bar", &ItemAddArgs::bar,
               schema::integer()
                   .range(1, std::numeric_limits<int>::max())
                   .doc("Start at this bar (1-based)."))
        .field("length", &ItemAddArgs::length, schema::number().exclusiveMin(0).doc("Beats."))
        .field("notation", &ItemAddArgs::notation)
        .field("audio_file", &ItemAddArgs::audioFile)
        .field("midi_file", &ItemAddArgs::midiFile)
        .field("midi_track", &ItemAddArgs::midiTrack, midiTrackArg())
        .field("midi_channel", &ItemAddArgs::midiChannel, midiChannelArg())
        .field("clip", &ItemAddArgs::clip,
               schema::string()
                   .pattern("^cl_[0-9]+$", "clip id")
                   .doc("Lay a copy of this clip's takes here, as long as the clip: one item, or "
                        "one for each pass of a loop that repeats a part of the content."))
        .field("follow", &ItemAddArgs::follow, detail::followArgSchema())
        .field("name", &ItemAddArgs::name)
        .field("media", &ItemAddArgs::media, importedMediaArg())
        .field("midi_data", &ItemAddArgs::midiData, importedMidiArg())
        .build();
}

Result<ItemAddResult> itemAdd(const ItemAddArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const model::Session s = app.view();
    auto track = existing<model::Track>(s, a.track, "/track");
    if (!track) return std::move(track).error();
    SUPPLE_TRY(checkItemTrack(s, *track, {}, "/track"));
    if ((a.notation || a.midiFile) && s.tracks.find(*track)->type == model::StripType::Master)
        return Error("track.strip_type", "a master holds audio items only",
                     a.notation ? "/notation" : "/midi_file",
                     "give audio_file for a master, or put the MIDI on a channel "
                     "with an instrument");
    if ((a.notation ? 1 : 0) + (a.audioFile ? 1 : 0) + (a.midiFile ? 1 : 0) + (a.clip ? 1 : 0) > 1)
        return Error("item.source", "give one of notation, audio_file, midi_file or clip", {},
                     "provide exactly one source for the item");
    if ((a.midiTrack || a.midiChannel) && !a.midiFile)
        return Error("item.source", "a MIDI track or channel is one of a midi_file",
                     a.midiTrack ? "/midi_track" : "/midi_channel", "give midi_file too");
    if ((a.media && !a.audioFile) || (a.midiData && !a.midiFile))
        return Error("item.source", "what a file held goes with the file",
                     a.media && !a.audioFile ? "/media" : "/midi_data",
                     "leave it out, or give audio_file or midi_file too");
    if (a.follow && !a.clip)
        return Error("item.follow", "follow applies to a clip's copy", "/follow",
                     "give clip, or leave follow out");
    if (a.clip && a.length)
        return Error("item.source", "an item from a clip is as long as the clip", "/length",
                     "leave length out, or set it after with item.set");
    const double pos = beatsOf(s, a.position, a.bar);
    SUPPLE_TRY(model::checkedBeat(s, pos, a.bar ? "/bar" : "/position"));
    if (a.length) SUPPLE_TRY(model::checkedBeat(s, pos + *a.length, "/length"));
    model::EditTxn& t = app.txn();
    model::Take take;
    take.name = a.name.value_or("");
    double length = a.length.value_or(4.0);
    ItemAddResult r;
    ImportedFile kept{a.media, a.midiData};
    if (a.clip) return addItemFromClip(ctx, s, t, *track, pos, *a.clip, a.follow);
    if (a.notation) {
        auto compiled = compileNotation(s, *a.notation, pos);
        if (!compiled) return std::move(compiled).error();
        if (!a.length) length = compiled->second;
        const Id mi = t.create(std::move(compiled->first));
        take.source = mi;
        r.source = mi.str();
    } else if (a.midiFile) {
        auto file =
            readMidiFile(app, s, *a.midiFile, pos, midiPart(a.midiTrack, a.midiChannel), kept);
        if (!file)
            return std::move(file).error().at(
                file.error().code == "midi.track_range" ? "/midi_track" : "/midi_file");
        for (auto& w : file->warnings) {
            if (!r.warnings) r.warnings.emplace();
            r.warnings->push_back(std::move(w));
        }
        if (!a.length && file->beats > 0) length = file->beats;
        const Id mi = t.create(std::move(file->source));
        take.source = mi;
        r.source = mi.str();
    } else if (a.audioFile) {
        auto imported = importAudioFile(app, t, s, *a.audioFile, kept);
        if (!imported) return std::move(imported).error().at("/audio_file");
        if (!a.length && imported->seconds > 0)
            length = s.timeMap->beatAt(s.timeMap->secondsAt(pos) + imported->seconds) - pos;
        take.source = imported->source;
        r.source = imported->source.str();
    }
    if (a.audioFile || a.midiFile) {
        ItemAddArgs recorded = a;
        recorded.media = std::move(kept.media);
        recorded.midiData = std::move(kept.midi);
        ctx.setResolvedArgs(itemAddArgsSchema().encode(recorded));
    }
    const Id tk = t.create(std::move(take));
    model::Item item;
    item.track = *track;
    model::placeItem(s, item, pos, length);  // in the track's timebase
    item.takes = {tk};
    item.activeTake = tk;
    const Id it = t.create(std::move(item));
    r.item = it.str();
    r.take = tk.str();
    r.position = pos;
    r.length = length;
    return r;
}

void addItemAdd(cmd::Registry& registry) {
    Command<ItemAddArgs, ItemAddResult> c("item.add", Kind::Edit, cmd::Exposure::McpTool);
    c.summary = "Add an item on a track: notation, a MIDI or audio file, or a clip's copy.";
    c.mcpHint =
        "Position and length use quarter beats. Bars start at 1. Fill each bar of notation, "
        "e.g. in 4/4 \"voice bass; 1: C2:q r:q C2:q r:q\".";
    c.description =
        "position in beats (quarter notes from the start) or bar (1-based). notation: e.g. "
        "\"voice bass; 1: C2:q r:q C2:q r:q | F2:h G2:h\" — every bar must add up; the item "
        "is as long as the written bars unless length (beats) is given. audio_file: a path at "
        "the project's sample rate; with the app's copy-imports setting on, the project "
        "keeps its own copy in its media folder. It is read before the command returns: for a "
        "long one, or the microphones of one recording, use item.import. midi_file: a Standard "
        "MIDI File (type 0 or 1, "
        "every track merged, channels kept, or only midi_track or midi_channel of it: midi.file "
        "lists them); its notes keep their beats and follow the "
        "project's tempo (the file's tempo and meter are not applied; a warning says when they "
        "differ), and the item is as long as the file unless length is given. clip: a copy of "
        "that clip's takes, as long as the clip, its loop and take envelopes converted at "
        "the tempo where the item lands; the item is named as the clip is (its "
        "active take's name) when the clip has a name. follow (none, key or chords; default: "
        "the clip's own) is set on the laid MIDI takes with the clip's context, so the notes "
        "sound as the key or chords under the item say, mapped from those they were written "
        "against: the notes stay as written, a context edit "
        "moves them, take.bake writes the sounding pitches, and notes on channel 10 and clips "
        "that cannot follow sound as written. The answer's followed says how they sound, by "
        "bar. With none context.mismatch warns when the clip's key, or in the same key its "
        "chord, is not the project's under the item. A master holds "
        "audio items only (prints, played after its fader); busses hold none.";
    c.tags = {"item", "midi"};
    c.args = itemAddArgsSchema();
    c.result = schema::object<ItemAddResult>("item_add")
                   .field("item", &ItemAddResult::item)
                   .field("take", &ItemAddResult::take)
                   .field("source", &ItemAddResult::source)
                   .field("position", &ItemAddResult::position)
                   .field("length", &ItemAddResult::length)
                   .field("warnings", &ItemAddResult::warnings)
                   .field("followed", &ItemAddResult::followed, detail::followedSchema())
                   .field("items", &ItemAddResult::items, furtherItemsSchema())
                   .build();
    c.errors = withImportErrors(
        {{"notation.*", "the notation does not compile", "line:col and a hint in the error"},
         {"item.source",
          "more than one source, a length with a clip, or a MIDI track or channel without a file",
          "give one of notation, audio_file, midi_file or clip"},
         {"media.changed", "a file is not what media or midi_data says",
          "leave them out, to import what is there"},
         {"item.follow", "follow with a source other than clip",
          "follow applies to a clip's copy: give clip, or leave follow out"},
         {"clip.passes", "a clip repeats a part of its content more often than there may be items",
          "give it a longer loop, or a shorter length, with clip.set"},
         {"track.unknown", "no such track", "see track.list"},
         {"track.strip_type", "the track is a buss, or MIDI goes to a master",
          "name a channel; a master takes audio only"}});
    c.examples = {
        {"A bass line at bar 1",
         j(R"({"track": "tr_1", "bar": 1, "notation": "voice bass; 1: C2:q r:q C2:q r:q"})"),
         j(R"({"item": "it_1", "take": "tk_1", "source": "mi_1", "position": 0.0, "length": 4.0})"),
         "song"}};
    c.run = itemAdd;
    addChecked(registry, std::move(c), {.copies = "clip"});
}

Result<Empty> itemRemove(const ItemRef& a, Context& ctx) {
    SUPPLE_TRY(refuseClip(a.item, "/item", "remove a clip with clip.remove"));
    EngineApp& app = engine::app(ctx);
    const model::Session s = app.view();
    auto id = existing<model::Item>(s, a.item, "/item");
    if (!id) return std::move(id).error();
    SUPPLE_TRY(checkUnlocked(s, *id));
    model::EditTxn& t = app.txn();
    SUPPLE_TRY(checkTakesLeave(s, s.items.find(*id)->takes, "/item"));
    model::removeItem(t, *id);
    return Empty{};
}

void addItemRemove(cmd::Registry& registry) {
    Command<ItemRef, Empty> c("item.remove", Kind::Edit, cmd::Exposure::McpTool);
    c.summary = "Remove an item with its takes (unpooled sources go too).";
    c.tags = {"item"};
    c.args = schema::object<ItemRef>("item_ref")
                 .field("bypass_groups", &ItemRef::bypassGroups)
                 .defaultValue(false)
                 .field("item", &ItemRef::item, timelineItemArg())
                 .build();
    c.examples = {{"Remove", j(R"({"item": "it_1"})"), j("{}"), "song_with_item"}};
    c.run = itemRemove;
    addChecked(registry, std::move(c), {.linked = EditPolicy::Linked{}});
}

Result<Empty> itemMove(const ItemMoveArgs& a, Context& ctx) {
    SUPPLE_TRY(refuseClip(a.item, "/item", "move a clip to another cell with clip.move"));
    EngineApp& app = engine::app(ctx);
    const model::Session s = app.view();
    auto id = existing<model::Item>(s, a.item, "/item");
    if (!id) return std::move(id).error();
    SUPPLE_TRY(checkUnlocked(s, *id));
    std::optional<Id> track;
    if (a.track) {
        auto tr = existing<model::Track>(s, *a.track, "/track");
        if (!tr) return std::move(tr).error();
        SUPPLE_TRY(checkItemTrack(s, *tr, s.items.find(*id)->takes, "/track"));
        track = *tr;
    }
    const model::Item& item = *s.items.find(*id);
    const double start =
        a.position || a.bar ? beatsOf(s, a.position, a.bar) : model::itemSpan(s, item).startBeat;
    carryTakeLanes(app, s, item, item.takes, start);
    app.txn().modify<model::Item>(
        *id, [&](model::Item& it) { model::moveItem(s, it, track.value_or(it.track), start); });
    return Empty{};
}

void addItemMove(cmd::Registry& registry) {
    Command<ItemMoveArgs, Empty> c("item.move", Kind::Edit);
    c.summary = "Move an item in time (position in beats or bar) and/or to another track.";
    c.description =
        "Automation on the item's takes and their plug-ins goes along. What the track, its sends "
        "and its plug-ins play stays where it is: env.move takes that along too.";
    c.tags = {"item"};
    c.args = schema::object<ItemMoveArgs>("item_move_args")
                 .field("bypass_groups", &ItemMoveArgs::bypassGroups)
                 .defaultValue(false)
                 .field("item", &ItemMoveArgs::item, timelineItemArg())
                 .field("position", &ItemMoveArgs::position, schema::number().min(0))
                 .field("bar", &ItemMoveArgs::bar,
                        schema::integer().range(1, std::numeric_limits<int>::max()))
                 .field("track", &ItemMoveArgs::track, idArg("tr", "Track"))
                 .build();
    c.examples = {
        {"Two bars later", j(R"({"item": "it_1", "bar": 3})"), j("{}"), "song_with_item"}};
    c.sets = cmd::Sets::Values;
    c.run = itemMove;
    addChecked(registry, std::move(c), {.linked = EditPolicy::Linked{.own = {"track"}}});
}

Result<Empty> itemSet(const ItemSetArgs& a, Context& ctx) {
    SUPPLE_TRY(refuseClip(a.item, "/item", "set a clip's fields with clip.set"));
    const auto s = app(ctx).view();
    auto id = existing<model::Item>(s, a.item, "/item");
    if (!id) return std::move(id).error();
    const auto& original = *s.items.find(*id);
    // A locked item refuses edits; unlocking it is the one exception.
    const bool unlocking = a.locked && !*a.locked;
    if (!unlocking) SUPPLE_TRY(checkUnlocked(s, *id));
    if (a.position && a.bar)
        return Error("item.position", "give position or bar, not both", "/position",
                     "remove one of them");
    if (a.length && !(*a.length > 0))
        return Error("item.length", "length must be greater than 0", "/length",
                     "give a positive length, or remove the item");
    model::Item it = original;
    if (a.timebase) {  // first: the rest is placed in the new domain
        const model::Timebase from = model::itemTimebase(s, it);
        it.timebase = *a.timebase;
        model::retimeItem(s, it, from, model::itemTimebase(s, it));
    }
    if (a.position || a.bar || a.length) {
        const double start =
            a.position || a.bar ? beatsOf(s, a.position, a.bar) : model::itemSpan(s, it).startBeat;
        if (a.length)
            model::placeItem(s, it, start, *a.length);
        else
            model::moveItem(s, it, it.track, start);
        // Only an item that moves whole takes them along: a new start with a new length trims it.
        if (!a.length) carryTakeLanes(app(ctx), s, original, original.takes, start);
    }
    if (a.mute) it.mute = *a.mute;
    if (a.loop) it.loop = *a.loop;
    if (a.locked) it.locked = *a.locked;
    if (a.gainDb) it.gainDb = *a.gainDb;
    if (a.fadeIn) it.fadeIn.length = *a.fadeIn;
    if (a.fadeOut) it.fadeOut.length = *a.fadeOut;
    if (a.fadeInShape) it.fadeIn.shape = *a.fadeInShape;
    if (a.fadeOutShape) it.fadeOut.shape = *a.fadeOutShape;
    if ((a.fadeIn.value_or(0) > 0 || a.fadeOut.value_or(0) > 0) &&
        !model::playsFades(model::activeTake(s, &it)))
        ctx.warn("item.midi_fade", id->str() + " plays MIDI, which has no fades",
                 a.fadeIn.value_or(0) > 0 ? "/fade_in" : "/fade_out");
    if (a.color) it.color = *a.color;
    if (a.name && !it.activeTake)
        return Error("item.no_take", "item has no active take to name", "/name",
                     "select an existing take with take.activate before setting name, or "
                     "add a take to the item");
    auto& t = app(ctx).txn();
    if (original.loop && !it.loop)
        for (const model::Id take : it.takes)
            t.modify<model::Take>(take, [&](model::Take& tk) {
                const auto* midi = tk.source ? s.midi.find(*tk.source) : nullptr;
                const auto* seq = midi ? &midi->sequence : nullptr;
                const double beats = seq ? static_cast<double>(seq->length) / seq->ppq : 0;
                if (!seq)
                    model::leaveLoop(tk, model::loopSeconds(s, original, tk));
                else if (tk.startOffset >= beats)
                    model::wrapStartOffset(tk, beats);
            });
    if (a.name) t.modify<model::Take>(*it.activeTake, [&](model::Take& tk) { tk.name = *a.name; });
    t.put<model::Item>(*id, std::move(it));
    return Empty{};
}

void addItemSet(cmd::Registry& registry) {
    Command<ItemSetArgs, Empty> c("item.set", Kind::Edit, cmd::Exposure::McpTool);
    c.summary = "Set an item's position, length, playback, fades, name, color, or lock.";
    c.mcpHint = "Positions and lengths are in beats. Fades are in seconds.";
    c.description =
        "Positions and lengths are in beats; fades are in seconds, and MIDI has none. Name is the "
        "active take's name. A locked item refuses every edit except {\"locked\": false}. "
        "timebase: what "
        "the item follows when the tempo changes — beats (moves and stretches with it), "
        "time (stays at its seconds), beats_position (its start follows the beat, its "
        "length stays in seconds) or track (inherit); the item keeps its place now.";
    c.tags = {"item"};
    c.args =
        schema::object<ItemSetArgs>("item_set_args")
            .field("bypass_groups", &ItemSetArgs::bypassGroups)
            .defaultValue(false)
            .field("item", &ItemSetArgs::item, timelineItemArg())
            .field("position", &ItemSetArgs::position, schema::number().min(0))
            .field("bar", &ItemSetArgs::bar,
                   schema::integer().range(1, std::numeric_limits<int>::max()))
            .field("length", &ItemSetArgs::length, schema::number().min(0))
            .field("mute", &ItemSetArgs::mute)
            .field("loop", &ItemSetArgs::loop)
            .field("locked", &ItemSetArgs::locked,
                   schema::boolean().doc("The arrange view marks locked items."))
            .field("gain_db", &ItemSetArgs::gainDb, contentGainArg())
            .field("fade_in", &ItemSetArgs::fadeIn, schema::number().min(0))
            .field("fade_in_shape", &ItemSetArgs::fadeInShape, model::schemaOf<model::FadeShape>())
            .field("fade_out_shape", &ItemSetArgs::fadeOutShape,
                   model::schemaOf<model::FadeShape>())
            .field("fade_out", &ItemSetArgs::fadeOut, schema::number().min(0))
            .field("name", &ItemSetArgs::name)
            .field("color", &ItemSetArgs::color)
            .field("timebase", &ItemSetArgs::timebase, model::itemTimebaseSchema())
            .build();
    c.examples = {
        {"Lower an item", j(R"({"item":"it_1","gain_db":"-3 dB"})"), j("{}"), "song_with_item"},
        {"Keep an item at its time when the tempo changes",
         j(R"({"item":"it_1","timebase":"time"})"), j("{}"), "song_with_item"}};
    c.sets = cmd::Sets::Values;
    c.run = itemSet;
    addChecked(registry, std::move(c),
               {.linked = EditPolicy::Linked{
                    .when = {"position", "bar", "length", "mute", "fade_in", "fade_out",
                             "fade_in_shape", "fade_out_shape"},
                    .own = {"name", "color", "locked", "gain_db", "loop", "timebase"}}});
}

Result<ItemDuplicateResult> itemDuplicate(const ItemDuplicateArgs& a, Context& ctx) {
    SUPPLE_TRY(refuseClip(
        a.item, "/item",
        "copy a clip with clip.duplicate, or lay it on the timeline with item.add {clip}"));
    const auto s = app(ctx).view();
    auto id = existing<model::Item>(s, a.item, "/item");
    if (!id) return std::move(id).error();
    model::Item copy = *s.items.find(*id);
    const double end = model::itemSpan(s, copy).startBeat + model::itemLengthBeats(s, copy);
    const double to = a.to.value_or(end);
    Id track = copy.track;
    if (a.track) {
        auto other = existing<model::Track>(s, *a.track, "/track");
        if (!other) return std::move(other).error();
        SUPPLE_TRY(checkItemTrack(s, *other, copy.takes, "/track"));
        track = *other;
    }
    model::moveItem(s, copy, track, to);
    if (a.fadeIn) copy.fadeIn.length = *a.fadeIn;
    if (a.fadeOut) copy.fadeOut.length = *a.fadeOut;
    copy.takes.clear();
    auto& txn = app(ctx).txn();
    for (Id oldId : s.items.find(*id)->takes) {
        auto old = dangling<model::Take>(s, oldId, "/item");
        if (!old) return std::move(old).error();
        model::Take tk = **old;
        unpoolCopiedSource(tk, s, txn);
        auto cloned = copyTake(s, txn, oldId, std::move(tk));
        if (!cloned) return std::move(cloned).error();
        const Id fresh = *cloned;
        copy.takes.push_back(fresh);
        if (s.items.find(*id)->activeTake == oldId) copy.activeTake = fresh;
    }
    carryTakeLanes(app(ctx), s, *s.items.find(*id), copy.takes, to);
    return ItemDuplicateResult{txn.create(std::move(copy), *id).str(), {}};
}

void addItemDuplicate(cmd::Registry& registry) {
    Command<ItemDuplicateArgs, ItemDuplicateResult> c("item.duplicate", Kind::Edit);
    c.summary = "Copy an item and its takes to a new position (default: right after).";
    c.description =
        "track puts the copy on another track. A copy of a locked item is locked as well, so where "
        "it goes and how it fades is said here.";
    c.tags = {"item"};
    c.args = schema::object<ItemDuplicateArgs>("item_duplicate_args")
                 .field("bypass_groups", &ItemDuplicateArgs::bypassGroups)
                 .defaultValue(false)
                 .field("item", &ItemDuplicateArgs::item, timelineItemArg())
                 .field("to", &ItemDuplicateArgs::to, schema::number().min(0))
                 .field("track", &ItemDuplicateArgs::track, idArg("tr", "Track"))
                 .field("fade_in", &ItemDuplicateArgs::fadeIn,
                        schema::number().min(0).doc("Seconds, in place of the item's own."))
                 .field("fade_out", &ItemDuplicateArgs::fadeOut,
                        schema::number().min(0).doc("Seconds, in place of the item's own."))
                 .build();
    c.result = schema::object<ItemDuplicateResult>("item_duplicate_result")
                   .field("id", &ItemDuplicateResult::id)
                   .field("linked", &ItemDuplicateResult::linked)
                   .defaultValue(std::vector<std::string>{})
                   .omitIfDefault()
                   .build();
    c.examples = {{"Repeat", j(R"({"item":"it_1"})"), j(R"({"id":"it_2"})"), "song_with_item"}};
    c.run = itemDuplicate;
    addChecked(
        registry, std::move(c),
        {.copies = "item", .linked = EditPolicy::Linked{.own = {"track"}, .changes = false}});
}

Result<SplitResult> itemSplit(const ItemSplitArgs& a, Context& ctx) {
    SUPPLE_TRY(refuseClip(a.item, "/item",
                          "a clip does not split; lay it on the timeline first (item.add {clip})"));
    const auto s = app(ctx).view();
    auto id = existing<model::Item>(s, a.item, "/item");
    if (!id) return std::move(id).error();
    SUPPLE_TRY(checkUnlocked(s, *id));
    auto parts = model::splitItem(app(ctx).txn(), *id, a.at);
    if (!parts) return std::move(parts).error();
    return SplitResult{parts->first.str(), parts->second.str(), {}, {}};
}

void addItemSplit(cmd::Registry& registry) {
    Command<ItemSplitArgs, SplitResult> c("item.split", Kind::Edit);
    c.summary = "Split an item at a beat, optionally at the prior audio zero crossing.";
    c.description =
        "snap defaults to none. zero_crossing searches the active take's prepared playback "
        "source up to 100 ms before at, before FX/fades/gain. After channel mode, use the "
        "louder stereo channel by window energy (left on ties), never a stereo sum unless "
        "MonoMix is selected. Choose the latest exact zero or sign-change sample boundary; "
        "never search forward or outside the item. Without a crossing, split at at. MIDI "
        "and empty takes refuse zero_crossing; the GUI skips them. Current prepared audio "
        "must be available; start the engine and retry after preparation. Linked items use "
        "the initiating item's resolved split time. History records that time for replay.";
    c.tags = {"item"};
    c.args = schema::object<ItemSplitArgs>("item_split_args")
                 .field("bypass_groups", &ItemSplitArgs::bypassGroups)
                 .defaultValue(false)
                 .field("item", &ItemSplitArgs::item, timelineItemArg())
                 .field("at", &ItemSplitArgs::at, schema::number().min(0))
                 .field("snap", &ItemSplitArgs::snap,
                        schema::enumeration<std::string>(
                            {{"none", "none"}, {"zero_crossing", "zero_crossing"}}))
                 .defaultValue(std::string("none"))
                 .build();
    c.result = schema::object<SplitResult>("item_split_result")
                   .field("left", &SplitResult::left)
                   .field("right", &SplitResult::right)
                   .field("linked_left", &SplitResult::linkedLeft)
                   .defaultValue(std::vector<std::string>{})
                   .omitIfDefault()
                   .field("linked_right", &SplitResult::linkedRight)
                   .defaultValue(std::vector<std::string>{})
                   .omitIfDefault()
                   .build();
    c.errors = {{"item.split_range", "the cursor is outside the item's interior",
                 "choose a beat strictly after the start and before the end"},
                {"item.split_not_audio", "zero_crossing needs an active audio take",
                 "use snap none to split MIDI or empty items at the cursor"},
                {"item.split_source_pending", "current source audio is not prepared",
                 "start the engine, wait for source preparation and retry"},
                {"item.split_source", "the audio source could not be prepared",
                 "relink or repair the audio source and retry"}};
    c.examples = {{"Split halfway", j(R"({"item":"it_1","at":2})"),
                   j(R"({"left":"it_1","right":"it_2"})"), "song_with_item"},
                  {"Split at a prior audio zero crossing",
                   j(R"({"item":"it_1","at":2,"snap":"zero_crossing"})"),
                   j(R"({"left":"it_1","right":"it_2"})"), "song_with_prepared_audio"}};
    c.resolve = [](ItemSplitArgs& a, Context& ctx) -> Status {
        if (a.snap != "zero_crossing") return {};
        const auto s = app(ctx).view();
        auto id = existing<model::Item>(s, a.item, "/item");
        if (!id) return id.error();
        SUPPLE_TRY(checkUnlocked(s, *id));
        auto at = priorZeroCrossing(app(ctx), s, *s.items.find(*id), s.timeMap->secondsAt(a.at));
        if (!at) return at.error();
        a.at = s.timeMap->beatAt(*at);
        a.snap = "none";  // the bus logs the resolved beat for linked edits and replay
        return {};
    };
    c.run = itemSplit;
    addChecked(registry, std::move(c), {.copies = "item", .linked = EditPolicy::Linked{}});
}

}  // namespace

void registerItemCommands(cmd::Registry& registry) {
    addItemAdd(registry);
    addItemRemove(registry);
    addItemMove(registry);
    addItemSet(registry);
    addItemDuplicate(registry);
    addItemSplit(registry);
}

}  // namespace supple::engine

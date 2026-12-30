// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// take.*: an item's or a clip's takes, and item.explode-takes, which spreads an
// item's takes onto tracks or one after another.
#include <algorithm>
#include <cmath>
#include <set>

#include "commands/command_helpers.h"
#include "commands/owner_args.h"
#include "items/audio_args.h"
#include "items/take_curves.h"
#include "launcher/clip_context.h"
#include "launcher/clip_conversion.h"
#include "launcher/clip_follow.h"
#include "supple/model/audio_warp.h"
#include "supple/model/follow.h"
#include "supple/model/numeric.h"
#include "supple/model/schemas.h"
#include "supple/model/stretched_together.h"
#include "supple/model/take_copy.h"
#include "supple/model/take_owner.h"

namespace supple::engine {
namespace {

struct TakeRef {
    std::string take;
};

struct TakeRemoveResult {
    std::string item;
    bool itemRemoved = false;
};

struct TakeExtractArgs {
    std::string take;
    std::optional<std::string> track;
    std::optional<double> position;
};

struct ItemResult {
    std::string item;
    std::optional<std::vector<std::string>> items;
};

struct ExplodeArgs {
    std::string item, mode = "tracks";
};

struct ExplodeResult {
    std::vector<std::string> items, tracks;
};

struct TakeActivateArgs {
    std::string item;
    std::optional<std::string> take;
    std::optional<std::int64_t> index;  // 0-based, in the item's take order
};

struct ItemQuery {
    std::string item;
};

struct TakeAddArgs {
    std::string item;
    std::optional<std::string> from;
};

struct TakeSetArgs {
    std::string take;
    std::optional<double> gainDb, pan, startOffset, playrate, pitch, rebaseSeconds;
    std::optional<model::ChannelMode> channelMode;
    std::optional<std::string> name, pitchMode;
    std::optional<bool> preservePitch;
    std::optional<std::string> context;       // lead-sheet text in the take's bars; "" clears
    std::optional<model::ClipFollow> follow;  // none | key | chords
};

struct TakeEntry {
    std::string id, name, source;
    bool active = false;
    double gainDb = 0, pan = 0, startOffset = 0;
    double playrate = 1, pitch = 0;
    bool preservePitch = true;
    std::string pitchMode;
    json::Value markers = json::Value::array(), hits = json::Value(), peers = json::Value::array();
    bool hitsStale = false;
};

struct TakeList {
    std::vector<TakeEntry> takes;
};

// The item or clip holding `take` (model::takeOwner).
Result<Id> ownerOfTake(const model::Session& s, Id take, const std::string& path) {
    if (const auto owner = model::takeOwner(s, take)) return *owner;
    return Error("take.orphan", take.str() + " belongs to no item or clip", path,
                 "use a take from take.list");
}

// A track that may hold an item with `takes` (ADR-0056: channels, or masters for audio).
Result<Id> itemTrack(const model::Session& s, const std::string& text, const std::string& path,
                     const std::vector<Id>& takes) {
    auto track = existing<model::Track>(s, text, path);
    if (!track) return track;
    SUPPLE_TRY(checkItemTrack(s, *track, takes, path));
    return track;
}

// `takes` without `take`; when it was the one heard, the next is heard, else the
// one before.
void dropTake(std::vector<Id>& takes, std::optional<Id>& active, Id take) {
    const auto at = std::find(takes.begin(), takes.end(), take);
    if (at == takes.end()) return;
    const auto index = static_cast<std::size_t>(at - takes.begin());
    takes.erase(at);
    if (active != take) return;
    active.reset();
    if (!takes.empty()) active = takes[std::min(index, takes.size() - 1)];
}

// A one-take item like `like` (fades, gain, timebase, colour…) on `track` at
// `startBeat`, holding `take`.
model::Item itemWith(const model::Session& s, const model::Item& like, Id take, Id track,
                     double startBeat) {
    model::Item copy = like;
    copy.takes = {take};
    copy.activeTake = take;
    copy.group.reset();
    copy.lane.reset();
    model::moveItem(s, copy, track, startBeat);
    return copy;
}

Result<IdResult> takeAdd(const TakeAddArgs& a, Context& ctx) {
    const auto s = app(ctx).view();
    auto item = existingOwner(s, a.item, "/item");
    if (!item) return std::move(item).error();
    SUPPLE_TRY(checkUnlocked(s, *item));
    auto& txn = app(ctx).txn();
    Id fresh;
    if (a.from) {
        auto source = existing<model::Take>(s, *a.from, "/from");
        if (!source) return std::move(source).error();
        const auto& takes = *model::ownerTakes(s, *item);
        if (std::find(takes.begin(), takes.end(), *source) == takes.end())
            return Error("take.not_in_item", *a.from + " does not belong to " + a.item, "/from",
                         "choose a from take in the destination item; take.list lists its takes");
        auto takeSource = dangling<model::Take>(s, *source, "/from");
        if (!takeSource) return std::move(takeSource).error();
        for (Id fx : (*takeSource)->chain) {
            auto chained = dangling<model::FxInstance>(s, fx, "/takes");
            if (!chained) return std::move(chained).error();
        }
        model::Take copy = **takeSource;
        // A clip holds the context and follow itself (ADR-0098).
        if (item->kind == model::Kind::Clip) model::fitTakeContext(copy, model::TakeHome::Clip);
        unpoolCopiedSource(copy, s, txn);
        auto made = copyTake(s, txn, *source, std::move(copy));
        if (!made) return std::move(made).error();
        fresh = *made;
    } else {
        fresh = txn.create(model::Take{});
    }
    modifyOwnerTakes(txn, *item, [&](std::vector<Id>& takes, std::optional<Id>& active) {
        takes.push_back(fresh);
        if (!active) active = fresh;
    });
    return IdResult{fresh.str()};
}

void addTakeAdd(cmd::Registry& registry) {
    Command<TakeAddArgs, IdResult> c("take.add", Kind::Edit);
    c.summary = "Add a take to an item or clip, optionally copied from one of its takes.";
    c.description =
        "from: copy that take of the same item or clip as every take copy is made: its FX, "
        "the envelopes on the take and on its FX (with their automation items) and the "
        "modulation routes into its FX, in the same undo step; the copy is in no warp bundle.";
    c.tags = {"take"};
    c.args = schema::object<TakeAddArgs>("take_add_args")
                 .field("item", &TakeAddArgs::item, ownerIdArg())
                 .field("from", &TakeAddArgs::from, idArg("tk", "Take"))
                 .build();
    c.result = idResultSchema();
    c.examples = {{"Copy a take", j(R"({"item":"it_1","from":"tk_1"})"), j(R"({"id":"tk_2"})"),
                   "song_with_item"}};
    c.run = takeAdd;
    addChecked(registry, std::move(c), {.copies = "from"});
}

const schema::Schema<TakeActivateArgs>& takeActivateSchema() {
    static const auto value =
        schema::object<TakeActivateArgs>("take_activate_args")
            .field("item", &TakeActivateArgs::item, ownerIdArg())
            .field("take", &TakeActivateArgs::take, idArg("tk", "Take"))
            .field("index", &TakeActivateArgs::index, schema::integer().min(0))
            .build();
    return value;
}

Result<Empty> takeActivate(const TakeActivateArgs& a, Context& ctx) {
    const auto s = app(ctx).view();
    auto item = existingOwner(s, a.item, "/item");
    if (!item) return std::move(item).error();
    SUPPLE_TRY(checkUnlocked(s, *item));
    const auto& takes = *model::ownerTakes(s, *item);
    if (a.take.has_value() == a.index.has_value())
        return Error("take.choice", "give take or index", "", "take: \"tk_2\" or index: 1");
    std::optional<Id> take;
    if (a.index) {
        if (*a.index >= static_cast<std::int64_t>(takes.size()))
            return Error("take.index", a.item + " has " + std::to_string(takes.size()) + " takes",
                         "/index", "use take.list for this item");
        take = takes[static_cast<std::size_t>(*a.index)];
    } else {
        auto found = existing<model::Take>(s, *a.take, "/take");
        if (!found) return std::move(found).error();
        take = *found;
        if (std::find(takes.begin(), takes.end(), *take) == takes.end())
            return Error("take.not_in_item", *a.take + " does not belong to " + a.item, "/take",
                         "use take.list for this item");
    }
    modifyOwnerTakes(app(ctx).txn(), *item,
                     [&](std::vector<Id>&, std::optional<Id>& active) { active = *take; });
    // Another take may have that place on a branch that this is merged into.
    if (a.index) ctx.setResolvedArgs(takeActivateSchema().encode({a.item, take->str(), {}}));
    return Empty{};
}

void addTakeActivate(cmd::Registry& registry) {
    Command<TakeActivateArgs, Empty> c("take.activate", Kind::Edit);
    c.summary = "Choose the take heard from an item or clip.";
    c.description =
        "take (its id) or index (0-based in the item's take order — the same position "
        "after item.split, which copies the takes in order: comping splits an item and "
        "picks a take by index on the piece).";
    c.tags = {"take"};
    c.args = takeActivateSchema();
    c.examples = {{"Activate", j(R"({"item":"it_1","take":"tk_1"})"), j("{}"), "song_with_item"}};
    c.sets = cmd::Sets::Together;
    c.run = takeActivate;
    addChecked(registry, std::move(c));
}

// The take with the context and follow take.set asks for, and what had to give
// for them to fit.
struct TakeContext {
    model::Take take;
    std::vector<model::ClipContextNote> notes;
};
Result<TakeContext> takeContext(const model::Session& s, const TakeSetArgs& a, Id id) {
    const char* field = a.context ? "/context" : "/follow";
    TakeContext out{*s.takes.find(id), {}};
    model::Take& take = out.take;
    const auto owner = model::takeOwner(s, id);
    if (owner && owner->kind == model::Kind::Clip)
        return Error("take.in_clip", a.take + " belongs to a clip, which holds no context", field,
                     "a clip's context and follow are the clip's: clip.set {context, follow}");
    if (!model::takeIsMidi(take))
        return Error("take.follow_audio",
                     a.take + " is not a MIDI take, so it holds no context or follow", field,
                     "context and follow apply to MIDI takes");
    if (a.context) {
        std::optional<double> start;
        if (owner) start = model::itemSpan(s, *s.items.find(*owner)).startBeat;
        auto points = detail::takeContextFromText(detail::takeBarMap(s, start), *a.context,
                                                  take.contextPeriod, field);
        if (!points) return std::move(points).error();
        take.context = std::move(*points);
        // The text's bar 1 is the item's start: the context beat there is 0, so the
        // phase cancels the offset (a part cut from a longer take starts inside it).
        take.contextPhase = -a.startOffset.value_or(take.startOffset);
        if (take.context.empty()) {
            take.contextPeriod.reset();
            take.contextPhase = 0;
        }
    }
    if (a.follow) {
        take.follow = *a.follow;
        if (take.follow != model::ClipFollow::None && !model::takeCanFollow(take))
            return Error("take.no_key", a.take + " has no readable key to follow", "/follow",
                         "give the take a context with a key: take.set {context: "
                         "\"1: key D minor ~:w\"}");
    }
    out.notes = model::fitTakeContext(take, model::TakeHome::Item);
    return out;
}

// `take` was slipped: those that it is warped with know where they are read.
void tellSlip(model::EditTxn& txn, const model::Session& before, Id take) {
    const model::Take& was = *before.takes.find(take);
    if (!model::activeWarp(was) || was.startOffset == txn.get<model::Take>(take)->startOffset)
        return;
    const auto with = model::StretchedTogether(before).with(std::set<Id>{take});
    if (std::ranges::any_of(with, [&](Id each) {
            const model::Take& other = *before.takes.find(each);
            return !other.warpPeers.empty() || !other.warpedWith.empty();
        }))
        model::keepWarpedWith(txn, with, &before);
}

Result<Empty> takeSet(const TakeSetArgs& a, Context& ctx) {
    auto id = existing<model::Take>(app(ctx).view(), a.take, "/take");
    if (!id) return std::move(id).error();
    SUPPLE_TRY(checkUnlockedTake(app(ctx).view(), *id, "/take"));
    if (a.rebaseSeconds && a.startOffset)
        return Error("take.offset", "choose one source-position edit", "/rebase_seconds",
                     "supply rebase_seconds or start_offset, not both");
    const auto* original = app(ctx).view().takes.find(*id);
    std::optional<TakeContext> context;  // before any change, so a refusal leaves none
    if (a.context || a.follow) {
        auto made = takeContext(app(ctx).view(), a, *id);
        if (!made) return std::move(made).error();
        context = std::move(*made);
    }
    const auto before = app(ctx).view();
    const auto owner = model::takeOwner(before, *id);
    const double loop = owner ? audioSpan(before, *owner, *original).loop : 0;
    const bool validWarp =
        !original->stretchMarkers.empty() && static_cast<bool>(model::validateWarpMap(*original));
    if (a.rebaseSeconds) {
        app(ctx).txn().modify<model::Take>(
            *id, [&](model::Take& tk) { model::rebaseAudioTake(tk, *a.rebaseSeconds, loop); });
        if (const auto* item = owner ? before.items.find(*owner) : nullptr) {
            const double start = model::itemSpan(before, *item).startSec;
            shiftTakeCurves(app(ctx), *id, start - *a.rebaseSeconds, start);
        } else {
            shiftTakeCurves(app(ctx), *id, 0, *a.rebaseSeconds);
        }
    }
    const auto rebased = app(ctx).view();
    app(ctx).txn().modify<model::Take>(*id, [&](model::Take& tk) {
        if (a.gainDb) tk.gainDb = *a.gainDb;
        if (a.pan) tk.pan = *a.pan;
        if (a.channelMode) tk.channelMode = *a.channelMode;
        if (a.name) tk.name = *a.name;
        if (a.startOffset) model::slipAudioTake(tk, *a.startOffset - tk.startOffset);
        if (a.playrate) model::rateAudioTake(tk, *a.playrate);
        if (a.preservePitch) tk.preservePitch = *a.preservePitch;
        if (a.pitch) tk.pitch = *a.pitch;
        if (a.pitchMode) tk.pitchMode = *a.pitchMode;
        if (context) {
            tk.context = context->take.context;
            tk.contextPeriod = context->take.contextPeriod;
            tk.contextPhase = context->take.contextPhase;
            tk.follow = context->take.follow;
        }
    });
    carryTakeCurves(app(ctx), rebased, *id);
    if (context)
        for (const auto& n : context->notes)
            ctx.warn(n.code, n.message, n.code == "take.follow_reset" ? "/follow" : "/context");
    if (validWarp) SUPPLE_TRY(model::validateWarpMap(*app(ctx).view().takes.find(*id), "/take"));
    if (a.startOffset) tellSlip(app(ctx).txn(), before, *id);
    return Empty{};
}

void addTakeSet(cmd::Registry& registry) {
    Command<TakeSetArgs, Empty> c("take.set", Kind::Edit);
    c.summary = "Set a take's gain, pan, name, rate, pitch, context, follow and more.";
    c.tags = {"take"};
    c.args =
        schema::object<TakeSetArgs>("take_set_args")
            .field("take", &TakeSetArgs::take, idArg("tk", "Take"))
            .field("gain_db", &TakeSetArgs::gainDb, contentGainArg())
            .field("pan", &TakeSetArgs::pan,
                   schema::number().range(-100, 100).unit(units::Unit::percent))
            .field("channel_mode", &TakeSetArgs::channelMode, model::schemaOf<model::ChannelMode>())
            .field("name", &TakeSetArgs::name)
            .field("rebase_seconds", &TakeSetArgs::rebaseSeconds,
                   schema::number().doc("Rebase an audio take after trimming its item start; "
                                        "preserves the warp map."))
            .field("start_offset", &TakeSetArgs::startOffset,
                   schema::number().doc(
                       "Source position at the item start; negative for a late first pass."))
            .field("playrate", &TakeSetArgs::playrate,
                   schema::number()
                       .range(0.01, 100)
                       .unit(units::Unit::x)
                       .doc("Playback speed: 2 plays the source twice as fast. Its length in "
                            "seconds is the item's, so the take runs out sooner or loops."))
            .field("preserve_pitch", &TakeSetArgs::preservePitch,
                   schema::boolean().doc(
                       "Keep the source's pitch when the playrate changes (the default). "
                       "With pitch_mode \"resample\" the pitch follows the speed."))
            .field("pitch", &TakeSetArgs::pitch,
                   schema::number()
                       .range(-48, 48)
                       .unit(units::Unit::st)
                       .doc("Pitch offset in semitones. Stretched when the pitch is preserved, "
                            "otherwise a further speed factor of 2^(pitch/12)."))
            .field("pitch_mode", &TakeSetArgs::pitchMode,
                   schema::enumeration<std::string>(
                       {{"resample", "resample"}, {"signalsmith", "signalsmith"}})
                       .doc("Time-stretch algorithm: \"signalsmith\" (pitch-preserving, "
                            "the default) or \"resample\" (varispeed)."))
            .field("context", &TakeSetArgs::context,
                   schema::string().doc(
                       "A MIDI take's lead sheet, as context.write's text: bars of the meter "
                       "at its item's position, bar 1 at context beat 0, in context beats (the "
                       "take's playrate does not scale them); \"\" clears it. A point at or "
                       "past the context's period is take.context_range."))
            .field("follow", &TakeSetArgs::follow,
                   model::schemaOf<model::ClipFollow>().doc(
                       "How the take's notes sound against the project's context: "
                       "none plays them as written, key or chords "
                       "maps them as they play. Needs a MIDI take with a readable key in "
                       "its context. The notes stay as written; take.bake writes them."))
            .build();
    c.examples = {
        {"Lower a take", j(R"({"take":"tk_1","gain_db":"-3 dB"})"), j("{}"), "song_with_item"},
        {"Twice as fast, pitch and all",
         j(R"({"take":"tk_1","playrate":2,"preserve_pitch":false})"), j("{}"), "song_with_item"},
        {"Half speed, pitch kept", j(R"({"take":"tk_1","playrate":0.5})"), j("{}"),
         "song_with_item"},
        {"An octave up, same tempo", j(R"({"take":"tk_1","pitch":12})"), j("{}"), "song_with_item"},
        {"Follow the project's key, the take written in A minor",
         j(R"({"take":"tk_1","context":"1: key A minor ~:w","follow":"key"})"), j("{}"),
         "song_with_item"}};
    c.errors = {
        {"take.no_key", "follow needs a key in the take's context",
         "give the take a context with a key: take.set {context: \"1: key D minor ~:w\"}"},
        {"take.follow_audio", "a take that is not MIDI holds no context or follow",
         "set context and follow on a MIDI take (take.list shows each take's source), or leave "
         "them out"},
        {"take.in_clip", "a clip's take holds no context or follow",
         "the clip's context and follow are the clip's: clip.set {context, follow}"},
        {"take.context_syntax",
         "the lead sheet text could not be read (syntax, bar order, bar length or length)",
         "write bars as context.write does, e.g. \"1: key A minor {Am}:w\""},
        {"take.context_range", "a point lies at or past the context's period",
         "move it earlier, inside the period"}};
    c.sets = cmd::Sets::Values;
    c.run = takeSet;
    addChecked(registry, std::move(c));
}

Result<TakeList> takeList(const ItemQuery& a, Context& ctx) {
    const auto s = app(ctx).view();
    auto id = existingOwner(s, a.item, "/item");
    if (!id) return std::move(id).error();
    TakeList out;
    const auto heard = ownerActiveTake(s, *id);
    for (Id takeId : *model::ownerTakes(s, *id)) {
        auto found = dangling<model::Take>(s, takeId, "/item");
        if (!found) return std::move(found).error();
        const auto& tk = **found;
        out.takes.push_back({takeId.str(), tk.name, tk.source ? tk.source->str() : "",
                             heard == takeId, tk.gainDb, tk.pan, tk.startOffset, tk.playrate,
                             tk.pitch, tk.preservePitch, tk.pitchMode});
        auto encoded = model::toJson(tk);
        auto& listedTake = out.takes.back();
        if (const auto* v = encoded.find("stretch_markers")) listedTake.markers = *v;
        if (const auto* v = encoded.find("transients")) listedTake.hits = *v;
        if (const auto* v = encoded.find("warp_peers")) listedTake.peers = *v;
        const auto* md = tk.source ? s.media.find(*tk.source) : nullptr;
        listedTake.hitsStale = tk.transients && (!md || !model::hitsFit(tk, *md));
    }
    return out;
}

void addTakeList(cmd::Registry& registry) {
    Command<ItemQuery, TakeList> c("take.list", Kind::Query);
    c.summary = "List the takes of an item or clip and identify its active take.";
    c.tags = {"take"};
    c.args = schema::object<ItemQuery>("take_list_args")
                 .field("item", &ItemQuery::item, ownerIdArg())
                 .build();
    auto entry = schema::object<TakeEntry>("take_entry")
                     .field("id", &TakeEntry::id)
                     .field("name", &TakeEntry::name)
                     .field("source", &TakeEntry::source)
                     .field("active", &TakeEntry::active)
                     .field("gain_db", &TakeEntry::gainDb)
                     .field("pan", &TakeEntry::pan)
                     .field("start_offset", &TakeEntry::startOffset)
                     .field("playrate", &TakeEntry::playrate, schema::number().unit(units::Unit::x))
                     .field("preserve_pitch", &TakeEntry::preservePitch)
                     .field("pitch", &TakeEntry::pitch, schema::number().unit(units::Unit::st))
                     .field("pitch_mode", &TakeEntry::pitchMode)
                     .field("stretch_markers", &TakeEntry::markers)
                     .field("transients", &TakeEntry::hits)
                     .field("warp_peers", &TakeEntry::peers)
                     .field("hits_stale", &TakeEntry::hitsStale)
                     .build();
    c.result = schema::object<TakeList>("take_list")
                   .field("takes", &TakeList::takes, schema::arrayOf(entry))
                   .build();
    c.examples = {{"List", j(R"({"item":"it_1"})"), j(R"({"takes":"<any>"})"), "song_with_item"}};
    c.run = takeList;
    addChecked(registry, std::move(c));
}

Result<TakeRemoveResult> takeRemove(const TakeRef& a, Context& ctx) {
    const model::Session s = app(ctx).view();
    auto take = existing<model::Take>(s, a.take, "/take");
    if (!take) return std::move(take).error();
    auto item = ownerOfTake(s, *take, "/take");
    if (!item) return std::move(item).error();
    SUPPLE_TRY(checkUnlocked(s, *item, "/take"));
    SUPPLE_TRY(checkTakesLeave(s, {&*take, 1}, "/take"));
    model::EditTxn& t = app(ctx).txn();
    if (model::ownerTakes(s, *item)->size() == 1) {
        if (item->kind == model::Kind::Clip)
            model::removeClip(t, *item);
        else
            model::removeItem(t, *item);
        return TakeRemoveResult{item->str(), true};
    }
    model::removeTakes(t, {&*take, 1});
    modifyOwnerTakes(t, *item, [&](std::vector<Id>& takes, std::optional<Id>& active) {
        dropTake(takes, active, *take);
    });
    return TakeRemoveResult{item->str(), false};
}

void addTakeRemove(cmd::Registry& registry) {
    Command<TakeRef, TakeRemoveResult> c("take.remove", Kind::Edit);
    c.summary = "Delete a take from its item or clip (which goes with its last take).";
    c.description =
        "The take's FX, envelopes and unshared MIDI go with it. When it was the heard take, "
        "the next take is heard (else the previous one). item: the item or clip that held "
        "it; item_removed: it was the only take, so that item or clip was removed too.";
    c.tags = {"take"};
    c.args = schema::object<TakeRef>("take_remove_args")
                 .field("take", &TakeRef::take, idArg("tk", "Take"))
                 .build();
    c.result = schema::object<TakeRemoveResult>("take_remove_result")
                   .field("item", &TakeRemoveResult::item)
                   .field("item_removed", &TakeRemoveResult::itemRemoved)
                   .build();
    c.examples = {{"Delete the second take", j(R"({"take":"tk_2"})"),
                   j(R"({"item":"it_1","item_removed":false})"), "song_with_takes"}};
    c.run = takeRemove;
    addChecked(registry, std::move(c));
}

// take.extract from a clip: the take moves onto the timeline as an item at
// `position` (required), shaped by the conversion rule, its own envelopes
// converted in place; the clip goes with its last take.
Result<ItemResult> extractFromClip(EngineApp& app, const model::Session& s,
                                   const TakeExtractArgs& a, Id take, Id clipId, Context& ctx) {
    if (!a.position)
        return Error("take.position", "a clip's take needs a position on the timeline", "/position",
                     "give position in beats, e.g. {\"position\": 16}");
    const model::Clip& clip = *s.clips.find(clipId);
    auto track = itemTrack(s, a.track.value_or(clip.track.str()), "/track", {take});
    if (!track) return std::move(track).error();
    SUPPLE_TRY(model::checkedBeat(s, *a.position, "/position"));
    model::EditTxn& t = app.txn();
    auto laid =
        moveTakeToTimeline(t, s, clipId, take, *track, *a.position, "/take", scalesOf(app, s));
    if (!laid) return std::move(laid).error();
    // The take gets the clip's context in its own beats and the clip's follow, as when a clip
    // is laid; a clip with none leaves the take's as they are.
    if (clip.kind == model::ClipKind::Midi && !clip.context.empty())
        for (const ItemOfClip& item : *laid) {
            const Id played = *t.preview().items.find(item.item)->activeTake;
            t.modify<model::Take>(played, [&](model::Take& k) {
                const auto notes = model::takeContextFromClip(k, clip, item.phase, clip.follow);
                if (item.phase > 0) return;  // what was said of the first
                for (const auto& n : notes) ctx.warn(n.code, n.message, "/take");
            });
        }
    if (clip.takes.size() == 1)
        t.remove<model::Clip>(clipId);
    else
        t.modify<model::Clip>(clipId,
                              [&](model::Clip& c) { dropTake(c.takes, c.activeTake, take); });
    return ItemResult{laid->front().item.str(), furtherItems(*laid)};
}

Result<ItemResult> takeExtract(const TakeExtractArgs& a, Context& ctx) {
    const model::Session s = app(ctx).view();
    auto take = existing<model::Take>(s, a.take, "/take");
    if (!take) return std::move(take).error();
    auto item = ownerOfTake(s, *take, "/take");
    if (!item) return std::move(item).error();
    SUPPLE_TRY(checkUnlocked(s, *item, "/take"));
    if (item->kind == model::Kind::Clip) return extractFromClip(app(ctx), s, a, *take, *item, ctx);
    auto track =
        itemTrack(s, a.track.value_or(s.items.find(*item)->track.str()), "/track", {*take});
    if (!track) return std::move(track).error();
    const model::Item& from = *s.items.find(*item);
    const double at = a.position.value_or(model::itemSpan(s, from).startBeat);
    SUPPLE_TRY(model::checkedBeat(s, at, "/position"));
    model::EditTxn& t = app(ctx).txn();
    carryTakeLanes(app(ctx), s, from, {*take}, at);
    // A merge does what its branch did, where the item may have had more takes, or fewer.
    bool stays = from.takes.size() > 1;
    if (const model::RecordedTxn* step = app(ctx).history().merged()) {
        // The item that has the take after the step tells it too, unless it went on from there.
        const auto after = ownerOfTake(*step->to, step->original(*take), "/take");
        if (after && !step->home) stays = *after != step->original(*item);
        stays = step->makes(t.created(), model::Kind::Item).value_or(stays);
    }
    if (!stays) {
        t.modify<model::Item>(*item, [&](model::Item& it) {
            it.group.reset();
            model::moveItem(s, it, *track, at);
        });
        return ItemResult{item->str(), {}};
    }
    const Id made = t.create(itemWith(s, from, *take, *track, at));
    if (from.takes.size() == 1)
        t.remove<model::Item>(*item);
    else
        t.modify<model::Item>(*item,
                              [&](model::Item& it) { dropTake(it.takes, it.activeTake, *take); });
    return ItemResult{made.str(), {}};
}

void addTakeExtract(cmd::Registry& registry) {
    Command<TakeExtractArgs, ItemResult> c("take.extract", Kind::Edit);
    c.summary = "Take a take out of its item or clip into an item of its own on any channel.";
    c.description =
        "The new item copies the old one's length, fades, gain and timebase and starts at "
        "position (beats; default: where the item starts). The take keeps its FX and "
        "envelopes. The only take of an item moves the item itself. From a clip, position "
        "is required (a clip has no place in time), track defaults to the clip's, the item "
        "is as long as the clip, and its loop and take envelopes convert at the tempo where "
        "it lands. A loop that repeats a part of the content becomes an item for each pass, "
        "with copies of the take behind the first. The clip goes with its last take.";
    c.tags = {"take", "item"};
    c.args =
        schema::object<TakeExtractArgs>("take_extract_args")
            .field("take", &TakeExtractArgs::take, idArg("tk", "Take"))
            .field("track", &TakeExtractArgs::track,
                   idArg("tr", "Track").doc("Default: the item's or clip's track."))
            .field("position", &TakeExtractArgs::position, schema::number().min(0).doc("Beats."))
            .build();
    c.result = schema::object<ItemResult>("take_extract_result")
                   .field("item", &ItemResult::item)
                   .field("items", &ItemResult::items, furtherItemsSchema())
                   .build();
    c.errors = {{"clip.passes",
                 "a clip repeats a part of its content more often than there may be items",
                 "give it a longer loop, or a shorter length, with clip.set"}};
    c.examples = {{"Move take 2 to beat 8", j(R"({"take":"tk_2","track":"tr_1","position":8})"),
                   j(R"({"item":"it_2"})"), "song_with_takes"}};
    c.run = takeExtract;
    addChecked(registry, std::move(c));
}

Result<ExplodeResult> itemExplodeTakes(const ExplodeArgs& a, Context& ctx) {
    SUPPLE_TRY(refuseClip(a.item, "/item",
                          "a clip's takes stay in the clip; take.extract "
                          "lays one on the timeline"));
    const model::Session s = app(ctx).view();
    auto item = existing<model::Item>(s, a.item, "/item");
    if (!item) return std::move(item).error();
    SUPPLE_TRY(checkUnlocked(s, *item));
    const model::Item from = *s.items.find(*item);
    // (A branch had more when it did this. The one that a merge finds stays where it is.)
    if (from.takes.size() < 2 && !app(ctx).history().merged())
        return Error("take.single", a.item + " has only one take", "/item",
                     "record or add more takes first (take.add)");
    const model::Track& home = *s.tracks.find(from.track);
    const double start = model::itemSpan(s, from).startBeat;
    const double length = model::itemEndBeat(s, from) - start;
    const Id parent = home.parent.value_or(model::kMaster);
    const auto& siblings = s.tracks.find(parent)->children;
    const auto place = std::find(siblings.begin(), siblings.end(), from.track);
    const std::int64_t index = place == siblings.end() ? 0 : place - siblings.begin();
    model::EditTxn& t = app(ctx).txn();
    ExplodeResult out;
    out.items.push_back(item->str());
    for (std::size_t k = 1; k < from.takes.size(); ++k) {
        const Id take = from.takes[k];
        Id track = from.track;
        double at = start + static_cast<double>(k) * length;
        if (a.mode == "tracks") {
            model::Track lane = newStrip(app(ctx));
            lane.name = s.takes.find(take)->name;
            if (lane.name.empty()) lane.name = home.name + " take " + std::to_string(k + 1);
            lane.channels = home.channels;
            lane.parent = parent;
            track = model::addTrack(t, std::move(lane), index + static_cast<std::int64_t>(k), take);
            out.tracks.push_back(track.str());
            at = start;
        }
        out.items.push_back(t.create(itemWith(app(ctx).view(), from, take, track, at), take).str());
    }
    t.modify<model::Item>(*item, [&](model::Item& it) {
        it.takes = {from.takes.front()};
        it.activeTake = from.takes.front();
    });
    return out;
}

void addItemExplodeTakes(cmd::Registry& registry) {
    Command<ExplodeArgs, ExplodeResult> c("item.explode-takes", Kind::Edit);
    c.summary = "Spread an item's takes onto new tracks, or in turn on its track.";
    c.description =
        "In recording order. mode tracks: the first take stays on the item's track and each "
        "other take gets a new channel right below it (named after the take) at the same "
        "time. mode serial: the takes follow each other on the item's own track, each as "
        "long as the item. Every take becomes a one-take item with its FX and envelopes.";
    c.tags = {"take", "item"};
    c.args = schema::object<ExplodeArgs>("item_explode_takes_args")
                 .field("item", &ExplodeArgs::item, timelineItemArg())
                 .field("mode", &ExplodeArgs::mode,
                        schema::string().pattern("^(tracks|serial)$", "tracks or serial"))
                 .defaultValue(std::string("tracks"))
                 .build();
    c.result = schema::object<ExplodeResult>("item_explode_takes_result")
                   .field("items", &ExplodeResult::items)
                   .field("tracks", &ExplodeResult::tracks)
                   .build();
    c.examples = {
        {"Takes onto tracks", j(R"({"item":"it_1"})"),
         j(R"({"items":["it_1","<any>","<any>"],"tracks":["<any>","<any>"]})"), "song_with_takes"},
        {"Takes one after another", j(R"({"item":"it_1","mode":"serial"})"),
         j(R"({"items":["it_1","<any>","<any>"],"tracks":[]})"), "song_with_takes"}};
    c.run = itemExplodeTakes;
    addChecked(registry, std::move(c));
}

}  // namespace

void registerTakeCommands(cmd::Registry& registry) {
    addTakeAdd(registry);
    addTakeActivate(registry);
    addTakeSet(registry);
    addTakeList(registry);
    addTakeRemove(registry);
    addTakeExtract(registry);
    addItemExplodeTakes(registry);
}

}  // namespace supple::engine

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// item.mix-to-track: the selected items through their channels' full strips,
// summed and decoded as a fresh neutral buss would hear them, rendered in a
// background job onto a new muted channel (one undo step).
#include <functional>
#include <set>

#include "app/background_job.h"
#include "commands/command_helpers.h"
#include "commands/owner_args.h"
#include "project/new_media.h"
#include "project/spliced_takes.h"
#include "render/made_from.h"
#include "render/render_view.h"
#include "supple/model/active_take.h"
#include "supple/model/item_edits.h"
#include "supple/model/schemas.h"

namespace supple::engine {
namespace {
struct Args {
    std::vector<Id> items;
};
struct Commit {
    std::vector<Id> items;
    std::string expected;
    double start = 0, end = 0;
    model::MediaSource media;
};
auto argsSchema() {
    return schema::object<Args>("item_mix_to_track_args")
        .field("items", &Args::items, schema::arrayOf(model::idSchema()).minItems(1))
        .build();
}
auto commitSchema() {
    return schema::object<Commit>("item_mix_to_track_commit")
        .field("items", &Commit::items, schema::arrayOf(model::idSchema()).minItems(1))
        .field("expected", &Commit::expected)
        .field("start", &Commit::start)
        .field("end", &Commit::end)
        .field("media", &Commit::media, model::schemaOf<model::MediaSource>())
        .build();
}
Error stale() {
    return Error("item.mix_stale",
                 "the selected items, or what the mix read (a route's source, a track feeding "
                 "a source channel), changed during the mix",
                 "/items", "run item.mix-to-track again with the current selection");
}

struct Plan {
    std::set<Id> tracks;  // the source channels
    double start = 0, end = 0;
};
// The selection's channels and span; every item must be on a channel, not
// frozen, and at least one must have material.
Result<Plan> planMix(const model::Session& s, const std::vector<Id>& items) {
    Plan plan;
    bool first = true, material = false;
    const model::FrozenObjects frozen(s);
    for (std::size_t i = 0; i < items.size(); ++i) {
        const std::string path = "/items/" + std::to_string(i);
        const model::Item* it = s.items.find(items[i]);
        if (!it)
            return Error(
                "item.unknown", "no " + items[i].str(), path,
                "use item ids from session.describe (items are listed under their tracks)");
        const model::Track* track = s.tracks.find(it->track);
        if (!track || track->type != model::StripType::Channel)
            return Error("item.mix_not_channel", items[i].str() + " is not on a channel", path,
                         "select items on channels only");
        if (const auto owner = frozen.owner(items[i])) return model::frozenError(s, *owner, path);
        const model::Take* take = model::activeTake(s, it);
        material = material || (take && take->source && !it->mute);
        const auto span = model::itemSpan(s, *it);
        plan.start = first ? span.startSec : std::min(plan.start, span.startSec);
        plan.end = first ? span.endSec : std::max(plan.end, span.endSec);
        first = false;
        plan.tracks.insert(it->track);
    }
    if (!material)
        return Error("item.mix_empty", "none of the selected items plays any material", "/items",
                     "select items with an unmuted take that has audio or MIDI");
    if (!(plan.end > plan.start))
        return Error("item.mix_empty", "the selected items span no time", "/items",
                     "select items with a length");
    return plan;
}

// One source channel names the result after itself; several make "Mix".
std::string mixName(const model::Session& s, const Plan& plan) {
    return plan.tracks.size() == 1 ? model::trackLabel(s, *plan.tracks.begin()) + " mix" : "Mix";
}

// The session as the mix hears it: a fresh neutral buss under the main master
// is every source channel's parent; no mute switch or solo anywhere (VCA ones
// included); only the selected items are heard. Its pre-FX tap is the decoded sum.
struct View {
    model::Session session;
    Id buss;
    std::set<Id> leftOut;  // of its items (OfflineSettings)
};
Result<View> mixView(const model::Session& s, const Plan& plan, const std::set<Id>& selected) {
    model::EditTxn view(s, s.version);
    model::Track buss;
    buss.type = model::StripType::Buss;
    buss.name = "mix";
    buss.parent = model::kMaster;
    buss.children.assign(plan.tracks.begin(), plan.tracks.end());
    const Id bussId = view.create(std::move(buss));
    view.modify<model::Track>(model::kMaster,
                              [&](model::Track& t) { t.children.push_back(bussId); });
    for (const Id id : plan.tracks) {
        const Id parent = *s.tracks.find(id)->parent;
        view.modify<model::Track>(parent, [&](model::Track& t) {
            t.children.erase(std::remove(t.children.begin(), t.children.end(), id),
                             t.children.end());
        });
        view.modify<model::Track>(id, [&](model::Track& t) {
            t.parent = bussId;
            t.parentSend.enabled = true;
        });
    }
    for (const auto& e : s.tracks)
        if (e.value->mute || e.value->solo != model::Solo::Off)
            view.modify<model::Track>(e.id, [](model::Track& t) {
                t.mute = false;
                t.solo = model::Solo::Off;
            });
    for (const auto& e : s.groups)
        if (e.value->vca && (e.value->vca->mute || e.value->vca->solo))
            view.modify<model::TrackGroup>(
                e.id, [](model::TrackGroup& g) { g.vca->mute = g.vca->solo = false; });
    auto snapshot = view.commit();
    if (!snapshot) return snapshot.error();
    std::set<Id> others;
    for (const auto& e : snapshot->items)
        if (!selected.contains(e.id)) others.insert(e.id);
    return View{std::move(*snapshot), bussId, std::move(others)};
}

// What the result was made from: the selected items, and everything the render
// reads up to its buss, so an edit to a route's source or to a track feeding a
// source channel makes the result stale.
std::string bakeFingerprint(const model::Session& s, const std::vector<Id>& items) {
    std::string out = model::itemEditFingerprint(s, items);
    auto plan = planMix(s, items);
    if (!plan) return out + ";" + plan.error().code;
    auto view = mixView(s, *plan, std::set<Id>(items.begin(), items.end()));
    if (!view) return out + ";" + view.error().code;
    return out + ";" + upstreamFingerprint(view->session, view->buss, view->leftOut);
}

// Where the new channel goes: after the last source in arrange order, under
// their common parent, else under the main master after the top-level strip
// holding the last source (at its end when that is under another master).
std::pair<Id, std::size_t> placement(const model::Session& s, const std::set<Id>& sources) {
    std::vector<Id> order;
    std::function<void(Id)> walk = [&](Id id) {
        order.push_back(id);
        for (Id child : s.tracks.find(id)->children) walk(child);
    };
    for (Id master : s.project->masters) walk(master);
    Id last = *sources.begin();
    for (Id id : order)
        if (sources.contains(id)) last = id;
    std::set<Id> parents;
    for (Id id : sources) parents.insert(*s.tracks.find(id)->parent);
    auto after = [&](Id parent, Id child) {
        const auto& kids = s.tracks.find(parent)->children;
        return std::pair{parent,
                         static_cast<std::size_t>(std::find(kids.begin(), kids.end(), child) -
                                                  kids.begin() + 1)};
    };
    if (parents.size() == 1) return after(*parents.begin(), last);
    for (Id up = last; s.tracks.find(up)->parent;) {
        const Id parent = *s.tracks.find(up)->parent;
        if (parent == model::kMaster) return after(model::kMaster, up);
        up = parent;
    }
    return {model::kMaster, s.tracks.find(model::kMaster)->children.size()};
}
Result<json::Value> itemMixToTrackCommit(const Commit& a, cmd::Context& ctx) {
    auto& app = ctx.service<EngineApp>();
    const auto s = app.view();
    auto plan = planMix(s, a.items);
    if (!plan) return plan.error();
    if (!stillAsRendered(app, a.expected, a.items, bakeFingerprint)) return stale();
    model::MediaSource media = a.media;
    const auto frames = time::samplesAt(a.end, s.project->sampleRate) -
                        time::samplesAt(a.start, s.project->sampleRate);
    if (media.sampleRate != s.project->sampleRate || media.channels != 2 || media.frames != frames)
        return Error("item.mix_media", "media does not cover the selected span", "/media",
                     "run item.mix-to-track again");
    auto path = checkedMedia(app, media);
    if (!path) return path.error();
    // Back in one of their rows it is one of these items for the ones beside it.
    std::vector<Id> takes;
    for (const Id id : a.items)
        if (const auto& take = s.items.find(id)->activeTake) takes.push_back(*take);
    const model::TakeOwners owners(s);
    media.prints =
        detail::SplicedTakes(s, owners, s.project->sampleRate).printsOf(takes, a.start, true);
    const std::string name = mixName(s, *plan);
    const auto [parent, index] = placement(s, plan->tracks);
    model::Track channel = newStrip(app);
    channel.name = name;
    channel.parent = parent;
    channel.mute = true;
    const Id track =
        model::addTrack(app.txn(), std::move(channel), static_cast<std::int64_t>(index));
    const auto now = app.view();
    model::Take take;
    take.name = name;
    take.source = app.txn().create(std::move(media));
    const Id fresh = app.txn().create(std::move(take));
    model::Item item;
    item.track = track;
    item.takes = {fresh};
    item.activeTake = fresh;
    model::placeItemSeconds(now, item, a.start, a.end);
    const Id made = app.txn().create(std::move(item));
    return json::Value::object(
        {{"track", track.str()}, {"item", made.str()}, {"file", path->string()}});
}

Result<json::Value> itemMixToTrack(const Args& a, cmd::Context& ctx) {
    SUPPLE_TRY(
        refuseClipIds(a.items, "/items", "lay the clip on the timeline first (item.add {clip})"));
    auto& app = ctx.service<EngineApp>();
    const auto s = app.view();
    auto plan = planMix(s, a.items);
    if (!plan) return plan.error();
    auto view = mixView(s, *plan, std::set<Id>(a.items.begin(), a.items.end()));
    if (!view) return view.error();
    auto host = RenderHost::of(app, !view->session.fx.empty());
    if (!host) return host.error();
    OfflineSettings settings;
    settings.applyMasterPlayrate = false;  // the result plays under the master rate itself
    settings.track = view->buss;
    settings.leftOut = std::move(view->leftOut);
    settings.tap = model::Tap::PreFx;
    settings.startSeconds = plan->start;
    settings.endSeconds = plan->end;
    MadeFrom from(
        s, [items = a.items](const model::Session& read) { return bakeFingerprint(read, items); });
    Commit commit{a.items, {}, plan->start, plan->end, {}};
    auto work = [host = std::move(*host), snapshot = std::move(view->session), settings,
                 name = mixName(s, *plan),
                 media = NewMedia(app)](const JobRun& run) mutable -> Result<NewMedia> {
        run.follow(settings, "Mixing items");
        auto rendered = host.render(snapshot, settings, media, name);
        if (!rendered) return rendered.error();
        if (const auto lack = warningOfLack(rendered->warnings))
            return Error("item.mix_render", *lack, "/items",
                         "repair missing media or plug-ins on the source channels, then retry");
        return std::move(media);
    };
    auto publish = [&app, &dispatcher = ctx.service<cmd::Dispatcher>(), origin = ctx.origin(),
                    from = std::move(from),
                    commit = std::move(commit)](NewMedia media) mutable -> Result<json::Value> {
        const auto expected = from.in(app.view());
        if (!expected) return stale();
        commit.expected = *expected;
        return media.attach(app, [&](std::vector<model::MediaSource> made) {
            commit.media = std::move(made.front());
            return dispatcher.execute(
                {"item.mix-to-track.commit", commitSchema().encode(commit), origin});
        });
    };
    return json::Value::object(
        {{"job", startJob(ctx, std::move(work), std::move(publish), stale())}});
}

}  // namespace

void registerMixCommands(cmd::Registry& registry) {
    cmd::Command<Commit, json::Value> commit("item.mix-to-track.commit", cmd::Kind::Edit,
                                             cmd::Exposure::Internal);
    commit.summary = "Put a finished item mix on a new muted channel as one replayable edit.";
    commit.args = commitSchema();
    commit.errors = {{"item.mix_stale",
                      "the selection, or what its mix read, changed since the job began",
                      "mix again once the edits are done"}};
    commit.run = itemMixToTrackCommit;
    addChecked(registry, std::move(commit));

    cmd::Command<Args, json::Value> command("item.mix-to-track", cmd::Kind::Action);
    command.summary = "Mix the selected items through their tracks onto a new muted channel.";
    command.description =
        "Background job. Only the given items sound; each plays through its channel in full "
        "(take FX, item gain/fades, track FX, automation, fader, pan, console encode), and the "
        "sum is decoded by a neutral buss with the project's console decode, as a fresh buss fed "
        "by those channels hears it. Sends, parent busses, mute switches and solo are ignored. "
        "Span: earliest item start "
        "to latest end, no tail. Result: a project-rate stereo float WAV in the media folder on a "
        "new muted channel after the last source (under their common parent, else the main "
        "master), one item at the span's start. Source items stay. One undo step; job.get "
        "returns track, item and file.";
    command.args = argsSchema();
    command.errors = {
        {"item.mix_not_channel", "an item is not on a channel", "select items on channels only"},
        {"item.mix_empty", "nothing selected plays material", "select items with audio or MIDI"},
        {"track.frozen", "an item is on a frozen channel", "unfreeze the channel first"},
        {"item.mix_stale",
         "the selection, or what its mix read (a route's source, a track it hears), changed",
         "mix again once the edits are done"},
        {"item.mix_*", "stale selection, failed render or media", "repair and retry the mix"}};
    command.examples = {{"Mix an audio item to a new channel",
                         *json::parse(R"({"items":["it_1"]})"), *json::parse(R"({"job":"<any>"})"),
                         "song_with_audio"}};
    command.run = itemMixToTrack;
    registry.add(std::move(command));
}
}  // namespace supple::engine

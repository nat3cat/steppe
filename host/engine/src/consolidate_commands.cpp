// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <set>

#include "background_job.h"
#include "clip_launcher.h"
#include "command_validation.h"
#include "heard_midi.h"
#include "new_media.h"
#include "supple/model/item_edits.h"
#include "supple/model/schemas.h"
#include "supple/model/session_edits.h"

namespace supple::engine {
namespace {
using model::Id;
struct Args {
    std::vector<Id> items;
};
struct Media {
    Id item;
    model::MediaSource source;
};
struct Commit {
    std::vector<Id> items;
    std::string expected;
    std::vector<Media> media;
};
auto argsSchema() {
    return schema::object<Args>("item_consolidate_args")
        .field("items", &Args::items, schema::arrayOf(model::idSchema()).minItems(1))
        .build();
}
auto commitSchema() {
    auto media = schema::object<Media>("consolidated_media")
                     .field("item", &Media::item, model::idSchema())
                     .field("source", &Media::source, model::schemaOf<model::MediaSource>())
                     .build();
    return schema::object<Commit>("item_consolidate_commit")
        .field("items", &Commit::items, schema::arrayOf(model::idSchema()).minItems(1))
        .field("expected", &Commit::expected)
        .field("media", &Commit::media, schema::arrayOf(media))
        .build();
}
Error stale() {
    return Error("item.consolidate_stale",
                 "selected material, or what its render read (a route's source, a track "
                 "feeding it), changed during consolidation",
                 "/items", "retry consolidation with the current selection");
}
// The audio takes a consolidation plays. An inactive peer still influences its
// bundle's phase preparation.
std::set<Id> playedTakes(const model::Session& s, const std::vector<model::ItemEditGroup>& groups) {
    std::set<Id> takes;
    for (const auto& group : groups) {
        if (!group.audio) continue;
        for (Id id : group.items) {
            const Id active = *s.items.find(id)->activeTake;
            const auto& peers = s.takes.find(active)->warpPeers;
            takes.insert(active);
            takes.insert(peers.begin(), peers.end());
        }
    }
    return takes;
}

// What a group's render hears: its track's take processing alone (the
// pre-fader tap becomes a source-only capture: no track chain, input chain,
// external input, mute or solo) and only the selected items on that track.
Result<model::Session> captureView(const model::Session& source,
                                   const model::ItemEditGroup& group) {
    model::EditTxn capture(source, source.version);
    const std::set<Id> selected(group.items.begin(), group.items.end());
    // The ordinary pre-fader tap becomes a source-only capture: all take
    // processing remains, while track processing and external inputs do not.
    capture.modify<model::Track>(group.track, [](auto& track) {
        track.chain.clear();
        track.inputChain.clear();
        track.record = {};
        track.phaseInvert = track.mono = track.mute = false;
        track.solo = model::Solo::Off;
    });
    const auto& originalTrack = *source.tracks.find(group.track);
    for (const auto* chain : {&originalTrack.chain, &originalTrack.inputChain})
        for (Id fx : *chain) capture.remove<model::FxInstance>(fx);
    capture.removeWhere<model::Route>(
        [&](const model::Route& route) { return route.to.track == group.track; });
    auto snapshot = capture.commit();
    if (!snapshot) return snapshot.error();
    // Like the renderer's upstream-track projection, this private view can
    // omit items without deleting their owned objects from the project.
    model::IdMap<model::Item>::Builder items(snapshot->items);
    for (const auto& entry : snapshot->items)
        if (entry.value->track == group.track && !selected.contains(entry.id))
            items.erase(entry.id);
    snapshot->items = items.build();
    return std::move(*snapshot);
}
// What the commit checks against the start (round 192 F4): the selected
// items as before (itemEditFingerprint), and for each audio group everything
// its render reads (upstreamFingerprint of its capture view), so an edit to
// a route's source, or to what feeds it, makes the result stale.
std::string bakeFingerprint(const model::Session& s, const std::vector<Id>& items) {
    std::string out = model::itemEditFingerprint(s, items);
    auto groups = model::consolidationGroups(s, items);
    if (!groups) return out + ";" + groups.error().code;
    for (const auto& group : *groups) {
        if (!group.audio) continue;
        auto view = captureView(s, group);
        if (!view) return out + ";" + view.error().code;
        out += ";" + upstreamFingerprint(*view, group.track);
    }
    return out;
}
struct Made {
    NewMedia media;
    InputFiles inputs;
};
// The worker's part: a file for each audio group, in their order.
Result<Made> render(const RenderHost& host, const model::Session& s,
                    const std::vector<model::ItemEditGroup>& groups, NewMedia media,
                    const JobRun& run) {
    auto inputs = InputFiles::read(s, playedTakes(s, groups), host.projectDir,
                                   [&run] { return run.cancelled(); });
    if (!inputs) return inputs.error();
    for (const auto& group : groups) {
        if (!group.audio) continue;
        auto snapshot = captureView(s, group);
        if (!snapshot) return snapshot.error();
        OfflineSettings settings;
        settings.applyMasterPlayrate = false;
        settings.track = group.track;
        settings.tap = model::Tap::PreFader;
        settings.startSeconds = group.start;
        settings.endSeconds = group.end;
        settings.threads = 1;
        run.follow(settings, "Consolidating items");
        auto audio = host.render(*snapshot, settings);
        if (!audio) return audio.error();
        if (!audio->warnings.empty())
            return Error("item.consolidate_render", audio->warnings.front(), "/items",
                         "repair missing media/plugins or unsupported source modes, then retry");
        SUPPLE_TRY(media.add(audio->audio, model::trackLabel(s, group.track) + " consolidated"));
    }
    if (!inputs->unchanged()) return stale();
    return Made{std::move(media), std::move(*inputs)};
}
}  // namespace

void registerConsolidateCommands(cmd::Registry& registry) {
    cmd::Command<Commit, json::Value> commit("item.consolidate.commit", cmd::Kind::Edit,
                                             cmd::Exposure::Internal);
    commit.summary = "Attach consolidated audio and merge MIDI as one replayable edit.";
    commit.args = commitSchema();
    commit.errors = {{"item.consolidate_stale",
                      "the selection, or what its render read, changed since the job began",
                      "consolidate again once the edits are done"}};
    commit.run = [](const Commit& a, cmd::Context& ctx) -> Result<json::Value> {
        auto& app = ctx.service<EngineApp>();
        const auto s = app.view();
        auto groups = model::consolidationGroups(s, a.items);
        if (!groups) return groups.error();
        if (bakeFingerprint(s, a.items) != a.expected) return stale();
        auto out =
            json::Value::object({{"items", json::Value::array()}, {"files", json::Value::array()}});
        for (const auto& group : *groups) {
            const Id base = group.items.front();
            if (!group.audio) {
                if (group.items.size() > 1 || group.layerTakes)
                    SUPPLE_TRY(detail::mergeMidi(app.view(), app.txn(), group.items));
                out["items"].push_back(base.str());
                continue;
            }
            const auto found = std::find_if(a.media.begin(), a.media.end(),
                                            [&](const auto& value) { return value.item == base; });
            if (found == a.media.end())
                return Error("item.consolidate_media", "missing consolidated media", "/media",
                             "run item.consolidate again");
            const auto& media = found->source;
            const auto frames = time::samplesAt(group.end, s.project->sampleRate) -
                                time::samplesAt(group.start, s.project->sampleRate);
            if (media.sampleRate != s.project->sampleRate || media.channels != 2 ||
                media.frames != frames)
                return Error("item.consolidate_media", "media does not cover the selected span",
                             "/media", "run item.consolidate again");
            auto path = checkedMedia(app, media);
            if (!path) return path.error();
            auto item = *s.items.find(base);
            for (Id id : group.items) {
                const auto now = app.view();
                const auto& takes = now.items.find(id)->takes;
                SUPPLE_TRY(checkTakesLeave(now, takes, "/items"));
                if (id == base)
                    model::removeTakes(app.txn(), takes);
                else
                    model::removeItem(app.txn(), id);
            }
            model::Take take;
            take.source = app.txn().create(media);
            const Id fresh = app.txn().create(std::move(take));
            item.takes = {fresh};
            item.activeTake = fresh;
            item.loop = item.mute = false;
            item.gainDb = 0;
            item.fadeIn = {};
            item.fadeOut = {};
            model::placeItemSeconds(s, item, group.start, group.end);
            app.txn().put(base, std::move(item));
            out["items"].push_back(base.str());
            out["files"].push_back(path->string());
        }
        return out;
    };
    addChecked(registry, std::move(commit), {.copies = "items"});

    cmd::Command<Args, json::Value> command("item.consolidate", cmd::Kind::Action);
    command.summary = "Consolidate selected audio and MIDI per track in a background job.";
    command.description =
        "Partitions by track and active source kind. Audio bakes active takes, item controls, "
        "warp and take FX/automation to float WAV; track processing remains live. MIDI items "
        "on a track become one item (each item's heard take, gaps empty, overlaps layered); a "
        "lone MIDI item with several MIDI takes layers them into one take; other lone MIDI "
        "stays unchanged. Select complete linked/warp bundles on "
        "matching lanes/groups. One undo step after successful job publication. No item-count "
        "cap; existing render/source sample budgets apply. job.get returns resulting items/files.";
    command.args = argsSchema();
    command.errors = {
        {"item.consolidate_stale",
         "the selection, or what its render read (a route's source, a track it hears), changed",
         "consolidate again once the edits are done"},
        // Its job's commit answers the route limit (addChecked, ADR-0096 M5).
        {"modulation.limit", "the consolidated takes' routes would pass the route limit",
         "remove routes first (modulation.list), for instance the copied chain's"},
        {"item.consolidate_*", "invalid material, stale inputs or failed capture",
         "repair the selected sources/layout and retry consolidation"},
        {"item.follow_merge", "merging following MIDI takes would change how a note sounds",
         "take.bake the following takes first, then consolidate"},
        {"item.selection", "selection omits linked peers",
         "select the full group or suspend its edit link"},
        {"warp.peers", "incomplete or invalid warp bundle",
         "select every bundle owner or detach it first"}};
    command.examples = {{"Consolidate the active audio take", *json::parse(R"({"items":["it_1"]})"),
                         *json::parse(R"({"job":"<any>"})"), "song_with_audio"}};
    command.run = [](const Args& a, cmd::Context& ctx) -> Result<json::Value> {
        SUPPLE_TRY(refuseClipIds(a.items, "/items",
                                 "lay the clip on the timeline first (item.add {clip})"));
        auto& app = ctx.service<EngineApp>();
        auto groups = model::consolidationGroups(app.view(), a.items);
        if (!groups) return groups.error();
        auto host = RenderHost::of(app);
        if (!host) return host.error();
        const auto s = app.view();
        Commit commit{a.items, bakeFingerprint(s, a.items), {}};
        for (const auto& group : *groups)
            if (group.audio) commit.media.push_back({group.items.front(), {}});
        auto work = [host = std::move(*host), s, groups = std::move(*groups),
                     media = NewMedia(app)](const JobRun& run) mutable {
            return render(host, s, groups, std::move(media), run);
        };
        auto publish = [&app, &dispatcher = ctx.service<cmd::Dispatcher>(), origin = ctx.origin(),
                        commit = std::move(commit)](Made made) mutable -> Result<json::Value> {
            if (bakeFingerprint(app.view(), commit.items) != commit.expected) return stale();
            SUPPLE_TRY(model::completeItemSelection(app.view(), commit.items));
            if (!made.inputs.unchanged()) return stale();
            return made.media.attach(app, [&](std::vector<model::MediaSource> files) {
                for (std::size_t i = 0; i < files.size(); ++i)
                    commit.media[i].source = std::move(files[i]);
                return dispatcher.execute(
                    {"item.consolidate.commit", commitSchema().encode(commit), origin});
            });
        };
        return json::Value::object(
            {{"job", startJob(ctx, std::move(work), std::move(publish), stale())}});
    };
    registry.add(std::move(command));
}
}  // namespace supple::engine

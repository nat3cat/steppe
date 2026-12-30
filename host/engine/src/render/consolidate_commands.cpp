// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <algorithm>
#include <set>
#include <utility>

#include "app/background_job.h"
#include "commands/command_validation.h"
#include "commands/owner_args.h"
#include "midi/heard_midi.h"
#include "project/new_media.h"
#include "project/spliced_takes.h"
#include "render/made_from.h"
#include "render/render_view.h"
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
// The audio takes a consolidation plays.
std::set<Id> playedTakes(const model::Session& s, const std::vector<model::ItemEditGroup>& groups) {
    std::set<Id> takes;
    for (const auto& group : groups) {
        if (!group.audio) continue;
        for (Id id : group.items) takes.insert(*s.items.find(id)->activeTake);
    }
    return takes;
}

// What the file of a group is a print of.
std::vector<model::PrintedAudio> printsOf(const model::Session& s,
                                          const detail::SplicedTakes& takes,
                                          const model::ItemEditGroup& group) {
    std::vector<Id> played;
    for (const Id id : group.items) played.push_back(*s.items.find(id)->activeTake);
    return takes.printsOf(played, group.start, true);
}

struct View {
    model::Session session;
    std::set<Id> leftOut;  // of its items (OfflineSettings)
};
// The ordinary pre-fader tap becomes a source-only capture: all take
// processing remains, while track processing (its chains, mute and solo) and
// external inputs do not.
void captureTakes(model::EditTxn& capture, Id track) {
    std::vector<Id> chains;
    capture.modify<model::Track>(track, [&](model::Track& t) {
        chains = std::exchange(t.chain, {});
        chains.insert(chains.end(), t.inputChain.begin(), t.inputChain.end());
        t.inputChain.clear();
        t.record = {};
        t.phaseInvert = t.mono = t.mute = false;
        t.solo = model::Solo::Off;
    });
    for (const Id fx : chains) capture.remove<model::FxInstance>(fx);
    capture.removeWhere<model::Route>(
        [&](const model::Route& route) { return route.to.track == track; });
}
// What a group's render hears: its track's take processing alone and only the selected items on
// that track.
Result<View> captureView(const model::Session& source, const model::ItemEditGroup& group) {
    model::EditTxn capture(source, source.version);
    const std::set<Id> selected(group.items.begin(), group.items.end());
    captureTakes(capture, group.track);
    auto snapshot = capture.commit();
    if (!snapshot) return snapshot.error();
    std::set<Id> others;
    for (const auto& entry : snapshot->items)
        if (entry.value->track == group.track && !selected.contains(entry.id))
            others.insert(entry.id);
    return View{std::move(*snapshot), std::move(others)};
}
// What the result was made from: the selected items, and everything each audio
// group's render reads, so an edit to a route's source, or to what feeds it, makes
// the result stale.
std::string bakeFingerprint(const model::Session& s, const std::vector<Id>& items) {
    std::string out = model::itemEditFingerprint(s, items);
    auto groups = model::consolidationGroups(s, items);
    if (!groups) return out + ";" + groups.error().code;
    std::vector<PrintedItem> prints;
    for (const auto& group : *groups)
        for (const Id id : group.items)
            if (group.audio) prints.push_back({id, *s.items.find(id)->activeTake});
    if (prints.empty()) return out;
    const model::TakeOwners owners(s);
    const detail::SplicedTakes spliced(s, owners, s.project->sampleRate);
    return out + ";" +
           printsFingerprint(
               s, prints, [&](const PrintedItem&) -> auto& { return spliced; }, captureTakes);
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
    std::size_t part = 0;
    const auto parts = static_cast<std::size_t>(
        std::ranges::count_if(groups, [](const auto& group) { return group.audio; }));
    for (const auto& group : groups) {
        if (!group.audio) continue;
        auto view = captureView(s, group);
        if (!view) return view.error();
        OfflineSettings settings;
        settings.leftOut = std::move(view->leftOut);
        settings.applyMasterPlayrate = false;
        settings.track = group.track;
        settings.tap = model::Tap::PreFader;
        settings.startSeconds = group.start;
        settings.endSeconds = group.end;
        settings.threads = 1;
        run.follow(settings, "Consolidating items", part++, parts);
        auto rendered = host.render(view->session, settings, media,
                                    model::trackLabel(s, group.track) + " consolidated");
        if (!rendered) return rendered.error();
        if (const auto lack = warningOfLack(rendered->warnings))
            return Error("item.consolidate_render", *lack, "/items",
                         "repair missing media/plugins or unsupported source modes, then retry");
    }
    if (!inputs->unchanged()) return stale();
    return Made{std::move(media), std::move(*inputs)};
}
Result<json::Value> itemConsolidateCommit(const Commit& a, cmd::Context& ctx) {
    auto& app = ctx.service<EngineApp>();
    const auto s = app.view();
    auto groups = model::consolidationGroups(s, a.items);
    if (!groups) return groups.error();
    if (!stillAsRendered(app, a.expected, a.items, bakeFingerprint)) return stale();
    auto out =
        json::Value::object({{"items", json::Value::array()}, {"files", json::Value::array()}});
    const model::TakeOwners owners(s);
    const detail::SplicedTakes spliced(s, owners, s.project->sampleRate);
    std::vector<Id> leaving;
    for (const auto& group : *groups)
        for (const Id id : group.items) {
            const auto& takes = s.items.find(id)->takes;
            if (group.audio) leaving.insert(leaving.end(), takes.begin(), takes.end());
        }
    SUPPLE_TRY(checkTakesLeave(s, leaving, "/items"));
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
        model::MediaSource media = found->source;
        const auto frames = time::samplesAt(group.end, s.project->sampleRate) -
                            time::samplesAt(group.start, s.project->sampleRate);
        if (media.sampleRate != s.project->sampleRate || media.channels != 2 ||
            media.frames != frames)
            return Error("item.consolidate_media", "media does not cover the selected span",
                         "/media", "run item.consolidate again");
        auto path = checkedMedia(app, media);
        if (!path) return path.error();
        media.prints = printsOf(s, spliced, group);
        auto item = *s.items.find(base);
        for (Id id : group.items) {
            const auto& takes = s.items.find(id)->takes;
            if (id == base)
                model::removeTakes(app.txn(), takes);
            else
                model::removeItem(app.txn(), id);
        }
        model::Take take;
        take.source = app.txn().create(std::move(media));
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
}

Result<json::Value> itemConsolidate(const Args& a, cmd::Context& ctx) {
    SUPPLE_TRY(
        refuseClipIds(a.items, "/items", "lay the clip on the timeline first (item.add {clip})"));
    auto& app = ctx.service<EngineApp>();
    auto groups = model::consolidationGroups(app.view(), a.items);
    if (!groups) return groups.error();
    const auto s = app.view();
    auto host = RenderHost::of(app, !s.fx.empty());
    if (!host) return host.error();
    MadeFrom from(
        s, [items = a.items](const model::Session& read) { return bakeFingerprint(read, items); });
    Commit commit{a.items, {}, {}};
    for (const auto& group : *groups)
        if (group.audio) commit.media.push_back({group.items.front(), {}});
    auto work = [host = std::move(*host), s, groups = std::move(*groups),
                 media = NewMedia(app)](const JobRun& run) mutable {
        return render(host, s, groups, std::move(media), run);
    };
    auto publish = [&app, &dispatcher = ctx.service<cmd::Dispatcher>(), origin = ctx.origin(),
                    from = std::move(from),
                    commit = std::move(commit)](Made made) mutable -> Result<json::Value> {
        const auto expected = from.in(app.view());
        if (!expected) return stale();
        commit.expected = *expected;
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
    commit.run = itemConsolidateCommit;
    addChecked(registry, std::move(commit), {.copies = "items"});

    cmd::Command<Args, json::Value> command("item.consolidate", cmd::Kind::Action);
    command.summary = "Consolidate selected audio and MIDI per track in a background job.";
    command.description =
        "Partitions by track and active source kind. Audio bakes active takes, item controls, "
        "warp and take FX/automation to float WAV; track processing remains live. MIDI items "
        "on a track become one item (each item's heard take, gaps empty, overlaps layered); a "
        "lone MIDI item with several MIDI takes layers them into one take; other lone MIDI "
        "stays unchanged. Select complete linked/warp bundles on "
        "matching lanes/groups. One undo step after successful job publication. "
        "job.get returns resulting items/files.";
    command.args = argsSchema();
    command.errors = {
        {"item.consolidate_stale",
         "the selection, or what its render read (a route's source, a track it hears), changed",
         "consolidate again once the edits are done"},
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
    command.run = itemConsolidate;
    registry.add(std::move(command));
}
}  // namespace supple::engine

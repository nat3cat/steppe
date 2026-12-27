// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// take.stretch.* and audio.warp.*: an audio take's stretch markers, which its warp
// peers share.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "commands/command_helpers.h"
#include "commands/owner_args.h"
#include "items/audio_args.h"
#include "items/take_curves.h"
#include "supple/model/audio_warp.h"
#include "supple/model/schemas.h"
#include "supple/model/take_owner.h"

namespace supple::engine {
namespace {

struct MarkerArgs {
    std::string take;
    std::optional<double> sourcePos;
    double itemPos = 0;
    std::uint64_t index = 0;
};

struct ItemsArgs {
    std::vector<std::string> items;
};

Status checkInterior(const model::Take& take, std::uint64_t index) {
    if (index > 0 && index + 1 < take.stretchMarkers.size()) return {};
    return Error("warp.index", "not an interior anchor", "/index",
                 "use an interior index from take.list; reset removes all warping");
}

struct Warped {
    AudioSpan span;
    // Where in the map a time of the item or clip is: an edit in one pass of a loop is
    // one of them all.
    double placeOf(const model::Take& take, double itemPos) const {
        return model::AudioWarpMap(take, span.loop).inMarkedPass(itemPos);
    }
};

// Edits the map of a take and of its warp peers alike: `edit` gets each take, with a map,
// the take that was named, and the times of its item or clip.
template <class Edit>
Result<json::Value> editMarkers(const std::string& text, Context& ctx, Edit edit) {
    EngineApp& app = engine::app(ctx);
    const auto s = app.view();
    auto id = audioTake(s, text);
    if (!id) return std::move(id).error();
    SUPPLE_TRY(checkWarpable(s, *id));
    const auto& bundle = s.takes.find(*id)->warpPeers;
    for (Id peer : bundle.empty() ? std::vector<Id>{*id} : bundle) {
        SUPPLE_TRY(checkUnlockedTake(s, peer, "/take"));
        SUPPLE_TRY(checkWarpable(s, peer));
        auto take = *s.takes.find(peer);
        const Id owner = *model::takeOwner(s, peer);
        const Warped where{audioSpan(s, owner, take)};
        model::anchorWarp(take, where.span.seconds, where.span.loop);
        SUPPLE_TRY(edit(take, *s.takes.find(*id), where));
        SUPPLE_TRY(model::validateWarpMap(take, "/take"));
        app.txn().put(peer, std::move(take));
        carryTakeCurves(app, s, peer);
        if (owner.kind == model::Kind::Clip) keepClipLoop(app.txn(), s, owner);
    }
    return json::Value::object(
        {{"markers", *model::toJson(*app.view().takes.find(*id)).find("stretch_markers")}});
}

Result<json::Value> takeStretchAdd(const MarkerArgs& a, Context& ctx) {
    return editMarkers(
        a.take, ctx,
        [&](model::Take& take, const model::Take& named, const Warped& where) -> Status {
            if (!(a.itemPos > 0 && a.itemPos < where.span.seconds))
                return Error("warp.boundary", "anchor must be inside the item or the clip",
                             "/item_pos", "choose a position between its boundaries");
            auto& markers = take.stretchMarkers;
            const double at = where.placeOf(take, a.itemPos);
            double source = a.sourcePos.value_or(model::audioSourceAt(named, at)) +
                            (take.startOffset - named.startOffset);
            const double loop = where.span.loop;
            if (a.sourcePos && loop > 0)  // the pass of the map may begin inside the audio
                source -= std::floor((source - markers.front().sourcePos) / loop) * loop;
            // To the rounding of the pass the position is taken from.
            const auto same = [](double x, double y) { return std::abs(x - y) < 1e-9; };
            const bool there = std::any_of(markers.begin(), markers.end(), [&](const auto& m) {
                return same(m.itemPos, at) && same(m.sourcePos, source);
            });
            if (there) return {};
            markers.push_back({source, at, 0});
            std::sort(markers.begin(), markers.end(),
                      [](const auto& x, const auto& y) { return x.itemPos < y.itemPos; });
            return {};
        });
}

schema::ObjectBuilder<MarkerArgs> markerArgs() {
    return schema::object<MarkerArgs>("stretch_marker_args")
        .field("take", &MarkerArgs::take, idArg("tk", "Take"));
}

void addTakeStretchAdd(cmd::Registry& registry) {
    Command<MarkerArgs, json::Value> c("take.stretch.add", Kind::Edit);
    c.summary = "Add a pitch-preserving audio stretch marker.";
    c.description =
        "Omit source_pos to insert a point on the current source map at item_pos "
        "without changing its timing. An identical existing point is not duplicated. "
        "Warp peers receive the same source-relative point; ordinary edit groups stay "
        "local, as with other take edits. In an item that loops, item_pos may lie in any pass: the "
        "marker is one of them all. In a clip item_pos counts from where the take starts, as the "
        "clip's loop does. Requires pitch-preserving audio.";
    c.args = markerArgs()
                 .field("source_pos", &MarkerArgs::sourcePos)
                 .field("item_pos", &MarkerArgs::itemPos, schema::number().min(0))
                 .build();
    c.examples = {{"Edit an anchor", j(R"({"take":"tk_1","source_pos":0.3,"item_pos":0.25})"),
                   j(R"("<any>")"), "song_with_audio"},
                  {"Insert an anchor without moving audio", j(R"({"take":"tk_1","item_pos":0.25})"),
                   j(R"("<any>")"), "song_with_audio"}};
    c.run = takeStretchAdd;
    addAudioCommand(registry, std::move(c));
}

void addTakeStretchMove(cmd::Registry& registry) {
    Command<MarkerArgs, json::Value> c("take.stretch.move", Kind::Edit);
    c.summary = "Move an audio stretch marker's item position.";
    c.args = markerArgs()
                 .field("index", &MarkerArgs::index)
                 .field("item_pos", &MarkerArgs::itemPos, schema::number().min(0))
                 .build();
    c.examples = {{"Edit an anchor", j(R"({"take":"tk_1","index":1,"item_pos":0.26})"),
                   j(R"("<any>")"), "song_with_warp"}};
    c.sets = cmd::Sets::Together;
    c.run = [](const MarkerArgs& a, Context& ctx) {
        return editMarkers(
            a.take, ctx, [&](model::Take& take, const model::Take&, const Warped& where) -> Status {
                SUPPLE_TRY(checkInterior(take, a.index));
                take.stretchMarkers[a.index].itemPos = where.placeOf(take, a.itemPos);
                return {};
            });
    };
    addAudioCommand(registry, std::move(c));
}

void addTakeStretchRemove(cmd::Registry& registry) {
    Command<MarkerArgs, json::Value> c("take.stretch.remove", Kind::Edit);
    c.summary = "Remove an interior audio stretch marker.";
    c.args = markerArgs().field("index", &MarkerArgs::index).build();
    c.examples = {
        {"Edit an anchor", j(R"({"take":"tk_1","index":1})"), j(R"("<any>")"), "song_with_warp"}};
    c.run = [](const MarkerArgs& a, Context& ctx) {
        return editMarkers(a.take, ctx,
                           [&](model::Take& take, const model::Take&, const Warped&) -> Status {
                               SUPPLE_TRY(checkInterior(take, a.index));
                               take.stretchMarkers.erase(take.stretchMarkers.begin() +
                                                         static_cast<std::ptrdiff_t>(a.index));
                               return {};
                           });
    };
    addAudioCommand(registry, std::move(c));
}

// Takes the items' or clips' takes out of their warp bundles, and removes their maps to `reset`.
Result<json::Value> unwarp(const ItemsArgs& a, Context& ctx, bool reset) {
    EngineApp& app = engine::app(ctx);
    const auto s = app.view();
    if (!reset)
        for (std::size_t k = 0; k < a.items.size(); ++k)
            SUPPLE_TRY(refuseClip(a.items[k], "/items/" + std::to_string(k),
                                  "a clip is in no bundle: the clips of a scene that are warped "
                                  "alike are stretched together, and one that is edited no "
                                  "longer is"));
    auto items = audioItems(s, a.items);
    if (!items) return std::move(items).error();
    for (Id owner : *items) {
        const Id take = *ownerActiveTake(s, owner);
        for (Id peer : s.takes.find(take)->warpPeers)
            SUPPLE_TRY(checkUnlockedTake(s, peer, "/items"));
        leaveWarpBundle(app.txn(), app.view(), take);
        if (reset)
            app.txn().modify<model::Take>(take, [](model::Take& t) { t.stretchMarkers.clear(); });
        carryTakeCurves(app, s, take);
        if (owner.kind == model::Kind::Clip) keepClipLoop(app.txn(), s, owner);
    }
    return json::Value::object();
}

void addWarpCommand(cmd::Registry& registry, const char* name, const char* summary, bool reset) {
    Command<ItemsArgs, json::Value> c(name, Kind::Edit);
    c.summary = summary;
    c.args =
        schema::object<ItemsArgs>("audio_items")
            .field(
                "items", &ItemsArgs::items,
                schema::arrayOf(reset ? ownerIdArg() : timelineItemArg()).minItems(1).maxItems(128))
            .build();
    c.examples = {{"Clear warp", j(R"({"items":["it_1"]})"), j("{}"), "song_with_audio"}};
    c.run = [reset](const ItemsArgs& a, Context& ctx) { return unwarp(a, ctx, reset); };
    addAudioCommand(registry, std::move(c));
}

}  // namespace

void registerTakeStretchCommands(cmd::Registry& registry) {
    addTakeStretchAdd(registry);
    addTakeStretchMove(registry);
    addTakeStretchRemove(registry);
    addWarpCommand(registry, "audio.warp.detach",
                   "Detach selected items from jointly processed warp bundles.", false);
    addWarpCommand(registry, "audio.warp.reset",
                   "Remove the warping of items or clips while keeping detected hits.", true);
}

}  // namespace supple::engine

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// scene.capture: a section's items as the clips of a new scene (ADR-0097).
#include <optional>
#include <string>
#include <vector>

#include "commands/command_helpers.h"
#include "launcher/clip_context.h"
#include "launcher/clip_conversion.h"
#include "launcher/section_bars.h"
#include "launcher/section_items.h"
#include "supple/model/context.h"
#include "supple/model/launcher.h"

namespace supple::engine {
namespace {

struct CapturedClip {
    std::string clip, item, track;
};

struct SceneCaptureArgs {
    std::string region;
    std::optional<std::string> name;
    bool pooled = false;
};

struct SceneCaptureResult {
    std::string scene;
    std::vector<CapturedClip> clips;
};

std::string idList(const std::vector<Id>& ids) {
    std::string out;
    for (Id id : ids) out += (out.empty() ? "" : ", ") + id.str();
    return out;
}

// The clip an item of the section makes, with the key and chords it sat under
// unless its take follows and so brings its own.
Result<model::Clip> captureItem(Context& ctx, const SectionItems& section, const SectionItem& piece,
                                bool pooled) {
    const model::Session& s = section.pieces();
    bool cut = false;
    auto clip = clipFromItem(app(ctx).txn(), s, piece.item, pooled && !piece.written, "/region",
                             scalesOf(app(ctx), s), &cut);
    if (!clip) return clip;
    if (cut)
        ctx.warn("clip.context_dropped",
                 "the context of " + piece.from.str() +
                     " is longer than a clip holds: its clip has the first points of it",
                 "/region");
    const model::Item& source = *s.items.find(piece.item);
    const double length = model::itemLengthBeats(s, source);
    clip->track = source.track;
    clip->mode = length < section.length() - kEps ? model::ClipMode::Once : model::ClipMode::Loop;
    if (clip->follow == model::ClipFollow::None) {
        auto taken = detail::contextUnder(s, model::itemSpan(s, source).startBeat, length,
                                          clip->kind == model::ClipKind::Audio);
        for (const auto& n : detail::unreadableNotes(taken, "/region"))
            ctx.warn(n.code, n.message, n.path);
        clip->context = std::move(taken.points);
    }
    model::fitClipContext(*clip);
    return clip;
}

Result<SceneCaptureResult> sceneCapture(const SceneCaptureArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const model::Session s = app.view();
    auto id = existing<model::Region>(s, a.region, "/region");
    if (!id) return std::move(id).error();
    const model::Region& region = *s.regions.find(*id);
    const auto beat = [&](double pos) {
        return region.timebase == model::Timebase::Time ? s.timeMap->beatAt(pos) : pos;
    };
    SectionItems section(s, beat(region.start), beat(region.end));
    SUPPLE_TRY(section.read(a.pooled));
    if (section.items().empty())
        return Error("scene.capture.empty",
                     a.region + " (" + barLabel(s, beat(region.start)) + " to " +
                         barLabel(s, beat(region.end)) + ") holds no item on a channel",
                     "/region", "choose a section that has items, or add some first");
    if (s.scenes.size() >= model::kMaxScenes)
        return Error("scene.limit",
                     "the project has " + std::to_string(model::kMaxScenes) + " scenes", {},
                     "remove a scene first (scene.remove)");
    if (s.clips.size() + section.items().size() > model::kMaxClips)
        return Error(
            "clip.limit",
            "the project would have more than " + std::to_string(model::kMaxClips) + " clips", {},
            "remove clips first (clip.remove)");
    model::EditTxn& t = app.txn();
    model::Scene scene;
    scene.name = a.name.value_or(region.name);
    scene.color = region.color;
    scene.order = static_cast<int>(s.scenes.size());
    const Id sceneId = t.create(std::move(scene));
    SceneCaptureResult r;
    r.scene = sceneId.str();
    const std::size_t first = t.created().size();
    for (const SectionItem& piece : section.items()) {
        auto clip = captureItem(ctx, section, piece, a.pooled);
        if (!clip) return std::move(clip).error();
        clip->scene = sceneId;
        const Id track = clip->track;
        r.clips.push_back({t.create(std::move(*clip), track).str(), piece.from.str(), track.str()});
    }
    t.copiedThrough(first, section.made());
    if (!section.onMasters().empty())
        ctx.warn("scene.capture.skipped",
                 "items on a master are not captured (clips live on channels): " +
                     idList(section.onMasters()),
                 "/region");
    if (!section.muted().empty())
        ctx.warn(
            "scene.capture.skipped",
            "muted items are not captured where their track has others: " + idList(section.muted()),
            "/region");
    return r;
}

}  // namespace

void registerSceneCaptureCommand(cmd::Registry& registry) {
    Command<SceneCaptureArgs, SceneCaptureResult> c("scene.capture", Kind::Edit);
    c.summary = "Make a scene from a section's items, one clip per track.";
    c.description =
        "Each channel with items in the region gets one clip that plays what the region does. "
        "An item over an edge is cut there; one that starts later is silent until then; several "
        "MIDI items are merged, as item.consolidate merges them (the heard takes, without "
        "take effects), and the pieces of one audio item joined. Refused, with every such track "
        "named: other channels with several items (scene.capture.items), and an audio item whose "
        "fade the region cuts or that fades in after its start (scene.capture.fade); "
        "item.consolidate makes one item of either. Muted items beside others and items on a "
        "master are left out with a warning; a region holding no item is scene.capture.empty. "
        "Clips are otherwise as clip.add {item} makes them (MIDI copied unless pooled, merged "
        "MIDI always new): "
        "loop mode for an item that lasts to the region's end, once for one that ends before, "
        "named as the item is (its active take's name). source_item is a channel's first item. "
        "The scene is added "
        "after the last, named after the region unless name is given, with its colour. The "
        "region and the items are unchanged. One undo step.";
    c.tags = {"clip launcher", "scene", "arrangement"};
    c.args = schema::object<SceneCaptureArgs>("scene_capture_args")
                 .field("region", &SceneCaptureArgs::region, idArg("rg", "Region"))
                 .field("name", &SceneCaptureArgs::name)
                 .field("pooled", &SceneCaptureArgs::pooled)
                 .defaultValue(false)
                 .build();
    auto clip = schema::object<CapturedClip>("laid_clip")
                    .field("clip", &CapturedClip::clip)
                    .field("source_item", &CapturedClip::item)
                    .field("track", &CapturedClip::track)
                    .build();
    c.result = schema::object<SceneCaptureResult>("scene_capture")
                   .field("scene", &SceneCaptureResult::scene)
                   .field("clips", &SceneCaptureResult::clips, schema::arrayOf(clip))
                   .build();
    c.errors = {{"scene.capture.empty", "the region holds no item", "choose a section with items"},
                {"scene.capture.items", "tracks have several items that no one clip plays alike",
                 "consolidate them (item.consolidate) or capture a smaller region"},
                {"scene.capture.fade", "audio items fade where a clip has no fade",
                 "consolidate them (item.consolidate) or capture a smaller region"},
                {"item.follow_merge", "merging following MIDI takes would change how a note sounds",
                 "take.bake the following takes first"},
                {"clip.unsupported", "a take's or its effect's envelope has automation items",
                 "remove its automation items (autoitem.remove) first"},
                {"scene.limit", "the project has 1024 scenes", "remove a scene first"},
                {"clip.limit", "the project has 16384 clips", "remove clips first"}};
    c.examples = {{"Capture the verse", j(R"({"region": "rg_1"})"),
                   j(R"({"scene": "<any>", "clips": "<any>"})"), "song_with_section"}};
    c.run = sceneCapture;
    addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Allow, .copies = "region"});
}

}  // namespace supple::engine

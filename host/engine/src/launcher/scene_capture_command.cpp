// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// scene.capture: a section's items as the clips of a new scene (ADR-0097
// "Scene <-> section").
#include <optional>
#include <string>
#include <vector>

#include "commands/command_helpers.h"
#include "launcher/clip_checks.h"
#include "launcher/clip_context.h"
#include "launcher/clip_conversion.h"
#include "launcher/scene_launch.h"
#include "launcher/section_bars.h"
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

// The items of a section, one to a channel, each to become a clip.
class SectionItems {
  public:
    SectionItems(const model::Session& s, const model::Region& region) : s_(s) {
        const auto beat = [&](double pos) {
            return region.timebase == model::Timebase::Time ? s.timeMap->beatAt(pos) : pos;
        };
        start_ = beat(region.start);
        end_ = beat(region.end);
    }

    Status read() {
        for (Id track : tracksInDisplayOrder(s_)) {
            const auto inside = overlapping(track);
            if (s_.tracks.find(track)->type == model::StripType::Master) {
                skipped_.insert(skipped_.end(), inside.begin(), inside.end());
                continue;
            }
            if (inside.empty()) continue;
            SUPPLE_TRY(check(track, inside));
            items_.push_back(inside.front());
        }
        return {};
    }
    double length() const { return end_ - start_; }
    std::string bars() const { return barLabel(s_, start_) + " to " + barLabel(s_, end_); }
    const std::vector<Id>& items() const { return items_; }
    const std::vector<Id>& skipped() const { return skipped_; }  // on a master

  private:
    double from(Id item) const { return model::itemSpan(s_, *s_.items.find(item)).startBeat; }
    double to(Id item) const { return model::itemEndBeat(s_, *s_.items.find(item)); }

    std::vector<Id> overlapping(Id track) const {
        std::vector<Id> out;
        for (const auto& e : s_.items)
            if (e.value->track == track && from(e.id) < end_ - kEps && to(e.id) > start_ + kEps)
                out.push_back(e.id);
        return out;
    }

    // A clip holds one item and begins at its own start.
    Status check(Id track, const std::vector<Id>& inside) const {
        for (Id id : inside)
            if (from(id) < start_ - kEps || to(id) > end_ + kEps)
                return Error("scene.capture.edge",
                             id.str() + " on " + track.str() + " runs from " +
                                 barLabel(s_, from(id)) + " to " + barLabel(s_, to(id)) +
                                 ", past the " + (from(id) < start_ - kEps ? "start" : "end") +
                                 " of the section (" + bars() + ")",
                             "/region",
                             "split it at the section's edge (item.split), or capture a "
                             "region that holds it whole");
        if (inside.size() > 1)
            return Error("scene.capture.items",
                         track.str() + " has " + std::to_string(inside.size()) +
                             " items inside the section (" + idList(inside) +
                             "), and a clip holds one",
                         "/region",
                         "consolidate them into one item (item.consolidate), or capture "
                         "a smaller region");
        const Id only = inside.front();
        if (from(only) > start_ + kEps)
            return Error("scene.capture.offset",
                         only.str() + " on " + track.str() + " starts at " +
                             barLabel(s_, from(only)) + ", after the section's start (" +
                             barLabel(s_, start_) + "), and a clip begins at its own start",
                         "/region",
                         "move it to the section's start (item.move) so the clip keeps its "
                         "timing, or capture a region that starts where it does");
        return {};
    }

    const model::Session& s_;
    double start_ = 0, end_ = 0;
    std::vector<Id> items_, skipped_;
};

// The clip an item of the section makes, with the key and chords it sat under
// (ADR-0098) unless its take follows and so brings its own.
Result<model::Clip> captureItem(Context& ctx, const model::Session& s, Id item, double section,
                                bool pooled) {
    bool cut = false;
    auto clip = clipFromItem(app(ctx).txn(), s, item, pooled, "/region", &cut);
    if (!clip) return clip;
    if (cut)
        ctx.warn("clip.context_dropped",
                 "the context of " + item.str() +
                     " is longer than a clip holds: its clip has the first points of it",
                 "/region");
    const model::Item& source = *s.items.find(item);
    const double length = model::itemLengthBeats(s, source);
    clip->track = source.track;
    clip->mode = length < section - kEps ? model::ClipMode::Once : model::ClipMode::Loop;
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
    SectionItems section(s, region);
    SUPPLE_TRY(section.read());
    if (section.items().empty())
        return Error("scene.capture.empty",
                     a.region + " (" + section.bars() + ") holds no item on a channel", "/region",
                     "choose a section that has items, or add some first");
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
    bool audio = false;
    for (Id item : section.items()) {
        auto clip = captureItem(ctx, s, item, section.length(), a.pooled);
        if (!clip) return std::move(clip).error();
        clip->scene = sceneId;
        audio |= clip->kind == model::ClipKind::Audio;
        const std::string track = clip->track.str();
        r.clips.push_back({t.create(std::move(*clip)).str(), item.str(), track});
    }
    if (audio) SUPPLE_TRY(checkClipMemory(app, t.preview(), "/region"));
    if (!section.skipped().empty())
        ctx.warn("scene.capture.skipped",
                 "items on a master are not captured (clips live on channels): " +
                     idList(section.skipped()),
                 "/region");
    return r;
}

}  // namespace

void registerSceneCaptureCommand(cmd::Registry& registry) {
    Command<SceneCaptureArgs, SceneCaptureResult> c("scene.capture", Kind::Edit);
    c.summary = "Make a scene from a section's items, one clip per track.";
    c.description =
        "For each channel the items overlapping the region must be one item lying wholly "
        "inside it: several are scene.capture.items, one that starts before or ends after "
        "it scene.capture.edge, one that starts after its start scene.capture.offset (a "
        "clip begins at its own start); a region holding no item is scene.capture.empty. "
        "Items on a master are skipped with a warning. Each item becomes a clip as clip.add "
        "{item} makes it (MIDI copied unless pooled; a warped take is clip.unsupported): "
        "loop mode when it fills the region, once when it is shorter, named as the item is "
        "(its active take's name). The scene is added "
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
                {"scene.capture.items", "several items of one track inside the region",
                 "consolidate them (item.consolidate) or capture a smaller region"},
                {"scene.capture.edge", "an item starts before or ends after the region",
                 "split it at the region's edge (item.split) or widen the region"},
                {"scene.capture.offset", "an item starts after the region's start",
                 "move it to the start of the region (item.move)"},
                {"clip.unsupported", "a warped take", "reset its warp first"},
                {"scene.limit", "the project has 1024 scenes", "remove a scene first"},
                {"clip.limit", "the project has 16384 clips", "remove clips first"}};
    c.examples = {{"Capture the verse", j(R"({"region": "rg_1"})"),
                   j(R"({"scene": "<any>", "clips": "<any>"})"), "song_with_section"}};
    c.run = sceneCapture;
    addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Allow, .copies = "region"});
}

}  // namespace supple::engine

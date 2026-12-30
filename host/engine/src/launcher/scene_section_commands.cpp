// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// scene.insert and arrangement.build: the launcher's scenes on the timeline
// (ADR-0097). scene_capture_command.cpp goes the other way.
#include <algorithm>
#include <cmath>
#include <set>

#include "commands/command_helpers.h"
#include "launcher/clip_conversion.h"
#include "launcher/clip_follow.h"
#include "launcher/scene_launch.h"
#include "launcher/section_bars.h"
#include "launcher/section_context.h"
#include "supple/model/freeze.h"
#include "supple/model/launcher.h"
#include "supple/model/numeric.h"

namespace supple::engine {
namespace {

constexpr std::size_t kMaxSequence = 256;
constexpr std::int64_t kMaxBars = 100000;

struct LaidItem {
    std::string clip, item, track;
    std::optional<detail::FollowedInfo> followed;
};

struct Segment {
    std::string scene, region;
    double start = 0, end = 0;
    std::vector<LaidItem> items;
    std::optional<ContextWritten> context;
};

struct SceneInsertArgs {
    std::string scene;
    std::optional<double> at;
    std::optional<std::int64_t> bar;
    std::int64_t bars = 0;
    std::optional<std::string> name;
    bool pooled = false;
    std::optional<model::ClipFollow> follow;
    bool writeContext = false;
};

struct SceneInsertResult {
    std::vector<LaidItem> items;
    std::string region;
    double start = 0, end = 0;
    std::optional<ContextWritten> context;
};

struct SequenceEntry {
    std::string scene;
    std::int64_t bars = 0;
};

struct BuildArgs {
    std::vector<SequenceEntry> sequence;
    std::optional<double> at;
    std::optional<std::int64_t> bar;
    bool pooled = false;
    std::optional<model::ClipFollow> follow;
    bool writeContext = false;
};

struct BuildResult {
    std::vector<Segment> segments;
};

schema::Schema<LaidItem> laidItemSchema() {
    return schema::object<LaidItem>("laid_item")
        .field("clip", &LaidItem::clip)
        .field("item", &LaidItem::item)
        .field("track", &LaidItem::track)
        .field("followed", &LaidItem::followed, detail::followedSchema())
        .build();
}

constexpr const char* kWriteContextDoc =
    "Write the scene's clips' own key and chords onto the context track under each section that "
    "has none (shifted to the section, repeating with a loop clip), in the same undo step, "
    "before the clips are laid. Left alone: a section with points under it; not written: one "
    "whose clips disagree. The answer's context says which (default false).";

// The bar a start falls on, which must begin it (scene.at otherwise).
Result<std::int64_t> startBar(const model::Session& s, std::optional<double> at,
                              std::optional<std::int64_t> bar) {
    if (bar && at)
        return Error("scene.at", "give at or bar, not both", "/at",
                     "bar is a 1-based bar number, at a position in beats on a bar line");
    if (!bar && !at)
        return Error("scene.at", "say where the span starts", "/bar",
                     "give bar (1-based) or at (beats, on a bar line)");
    if (bar) {
        if (*bar < 1 || *bar > kMaxBars)
            return Error("scene.at", "bar " + std::to_string(*bar) + " is out of range", "/bar",
                         "give a bar from 1 to " + std::to_string(kMaxBars));
        return *bar;
    }
    if (!(std::isfinite(*at) && *at >= 0))
        return Error("scene.at", "at must be 0 or more", "/at",
                     "give a position in beats on a bar line");
    const int onBar = s.timeMap->barBeat(*at).bar;
    if (std::abs(s.timeMap->beatOfBar(onBar) - *at) > kEps)
        return Error("scene.at",
                     "at " + json::formatDouble(*at) + " is not on a bar line (bar " +
                         std::to_string(onBar) + " starts at beat " +
                         json::formatDouble(s.timeMap->beatOfBar(onBar)) + ")",
                     "/at",
                     "give bar " + std::to_string(onBar) + " (or at " +
                         json::formatDouble(s.timeMap->beatOfBar(onBar)) +
                         "): a span of whole bars starts on a bar line");
    return onBar;
}

// One scene on the timeline: `bars` whole bars from `bar`, and the argument it came
// from, for errors.
struct Placement {
    Id scene;
    std::int64_t bar = 1, bars = 0;
    std::optional<std::string> name;
    std::string path;
};

// Lays scenes as items with a section over each.
class SceneLayer {
  public:
    SceneLayer(Context& ctx, bool pooled, std::optional<model::ClipFollow> follow)
        : ctx_(ctx), txn_(app(ctx).txn()), s_(app(ctx).view()), pooled_(pooled), follow_(follow) {}

    Result<std::vector<Segment>> lay(const std::vector<Placement>& placements, bool writeContext) {
        for (const Placement& p : placements) {
            if (p.bars < 1 || p.bars > kMaxBars)
                return Error("scene.bars", "bars must be from 1 to " + std::to_string(kMaxBars),
                             p.path + "/bars", "give the number of whole bars the scene lasts");
            if (p.bar > kMaxBars)
                return Error("scene.bars", "the sequence runs past bar " + std::to_string(kMaxBars),
                             p.path + "/bars", "give fewer bars");
        }
        // Every section's key and chords first, so the clips laid after find them.
        std::vector<std::optional<ContextWritten>> notes(placements.size());
        if (writeContext) SUPPLE_TRY(writeContexts(placements, notes));
        std::vector<Segment> out;
        for (std::size_t i = 0; i < placements.size(); ++i) {
            auto segment = layOne(placements[i]);
            if (!segment) return std::move(segment).error();
            segment->context = std::move(notes[i]);
            out.push_back(std::move(*segment));
        }
        return out;
    }

  private:
    double start(const Placement& p) const { return s_.timeMap->beatOfBar(int(p.bar)); }
    double end(const Placement& p) const { return s_.timeMap->beatOfBar(int(p.bar + p.bars)); }

    // In the track tree's display order.
    std::vector<Id> clipsOf(Id scene) const {
        std::vector<Id> out;
        for (Id track : tracksInDisplayOrder(s_))
            if (const auto clip = model::clipAt(s_, track, scene)) out.push_back(*clip);
        return out;
    }

    Status writeContexts(const std::vector<Placement>& placements,
                         std::vector<std::optional<ContextWritten>>& notes) {
        std::vector<model::ContextPoint> written;
        std::vector<Id> scenes;  // whose they are
        for (std::size_t i = 0; i < placements.size(); ++i) {
            const Placement& p = placements[i];
            auto context = sectionContext(s_, clipsOf(p.scene), start(p), end(p), written);
            if (!context) {
                Error e = std::move(context).error();
                e.path = p.path + e.path;
                return e;
            }
            written.insert(written.end(), context->points.begin(), context->points.end());
            scenes.resize(written.size(), p.scene);
            const ContextWritten& note = context->note;
            if (note.reason == "present" || note.reason == "disagree")
                ctx_.warn("context.not_written", p.scene.str() + ": " + *note.message,
                          p.path + "/scene");
            notes[i] = std::move(context->note);
        }
        for (std::size_t i = 0; i < written.size(); ++i)
            txn_.create(std::move(written[i]), scenes[i]);
        s_ = app(ctx_).view();
        return {};
    }

    // Frozen tracks and items already there refuse, naming them all.
    Status checkFree(const Placement& p, const std::vector<Id>& clips) const {
        std::string occupied;
        for (Id clip : clips) {
            const Id track = s_.clips.find(clip)->track;
            if (const auto owner = model::frozenOwner(s_, track))
                return model::frozenError(s_, *owner, p.path + "/scene");
            for (const auto& e : s_.items) {
                if (e.value->track != track) continue;
                const double from = model::itemSpan(s_, *e.value).startBeat;
                const double to = model::itemEndBeat(s_, *e.value);
                if (from < end(p) - kEps && to > start(p) + kEps)
                    occupied += (occupied.empty() ? "" : ", ") + e.id.str() + " on " + track.str() +
                                " (" + barLabel(s_, from) + " to " + barLabel(s_, to) + ")";
            }
        }
        if (occupied.empty()) return {};
        return Error("scene.insert.occupied",
                     "the span (" + barLabel(s_, start(p)) + " to " + barLabel(s_, end(p)) +
                         ") already holds " + occupied,
                     p.path + "/bar",
                     "move or remove those items first (item.move, item.remove), or insert the "
                     "scene at another bar");
    }

    Result<Segment> layOne(const Placement& p) {
        SUPPLE_TRY(model::checkedBeat(s_, end(p), p.path + "/bars"));
        const auto clips = clipsOf(p.scene);
        if (clips.empty())
            return Error("scene.empty", p.scene.str() + " has no clips to lay out",
                         p.path + "/scene", "add clips to the scene (clip.add) first");
        SUPPLE_TRY(checkFree(p, clips));
        const model::Scene& scene = *s_.scenes.find(p.scene);
        Segment out;
        out.scene = p.scene.str();
        out.start = start(p);
        out.end = end(p);
        for (Id clip : clips) SUPPLE_TRY(layClip(p, clip, out));
        model::Region region;
        region.start = out.start;
        region.end = out.end;
        region.name = p.name.value_or(scene.name);
        region.color = scene.color;
        region.section = true;
        out.region = txn_.create(std::move(region)).str();
        return out;
    }

    Status layClip(const Placement& p, Id id, Segment& out) {
        const std::string path = p.path + "/scene";
        const model::Clip& clip = *s_.clips.find(id);
        auto items = layClipOnTimeline(txn_, s_, id, clip.track, out.start, out.end, pooled_, path,
                                       scalesOf(app(ctx_), s_));
        if (!items) return std::move(items).error();
        std::set<std::string> given;  // one note of a kind, however many items the passes are
        for (const ItemOfClip& item : *items) {
            std::vector<detail::ClipNote> notes;
            auto followed =
                detail::followPlacedItem(s_, txn_, id, clip, item, follow_, path, notes);
            if (!followed) return std::move(followed).error();
            for (const auto& n : notes)
                if (given.insert(n.code).second) ctx_.warn(n.code, n.message, n.path);
            out.items.push_back(
                {id.str(), item.item.str(), clip.track.str(), std::move(*followed)});
        }
        return {};
    }

    Context& ctx_;
    model::EditTxn& txn_;
    model::Session s_;  // before the scenes are laid, with the context written
    const bool pooled_;
    const std::optional<model::ClipFollow> follow_;
};

Result<SceneInsertResult> sceneInsert(const SceneInsertArgs& a, Context& ctx) {
    const model::Session s = app(ctx).view();
    auto scene = existing<model::Scene>(s, a.scene, "/scene");
    if (!scene) return std::move(scene).error();
    auto bar = startBar(s, a.at, a.bar);
    if (!bar) return std::move(bar).error();
    auto laid = SceneLayer(ctx, a.pooled, a.follow)
                    .lay({{*scene, *bar, a.bars, a.name, ""}}, a.writeContext);
    if (!laid) return std::move(laid).error();
    Segment& only = laid->front();
    return SceneInsertResult{std::move(only.items), only.region, only.start, only.end,
                             std::move(only.context)};
}

void addSceneInsert(cmd::Registry& registry) {
    Command<SceneInsertArgs, SceneInsertResult> c("scene.insert", Kind::Edit);
    c.summary = "Lay a scene's clips on the timeline as items and a section.";
    c.description =
        "The span starts at bar (1-based) or at (beats, on a bar line) and lasts bars whole "
        "bars. Each clip becomes an item on its track at the start, as item.add {clip} "
        "makes it: a once clip lasts its length or the span's if shorter; a loop clip lasts "
        "the span. One that repeats within it is one looping item when its period is its whole "
        "content (loop off with its length, as clip.add makes it, or loop on over the "
        "whole content with a length of whole repeats) and it has no fades and no note that "
        "lasts past its period, and one item per pass otherwise, each faded as its pass, or one "
        "for each repeat of a loop "
        "over a part of the content; a pass "
        "the span's end cuts inside its fade-out plays it out past the end. Takes "
        "are copied, MIDI with them unless pooled; an item takes its clip's name (its active "
        "take's) when the clip has one. follow (none, key or chords; default: each clip's own) "
        "is set on each laid MIDI take with the clip's context, so its notes sound as the key "
        "or chords under the item say, mapped from those they were written against: "
        "the notes stay as written, a context edit moves "
        "them, and take.bake writes the sounding pitches. Each item's followed says how they "
        "sound, by bar, and copied why a clip that cannot follow was left as it is; pooled "
        "may follow too. With none the notes sound as written, and context.mismatch warns "
        "once for each clip whose key "
        "(or, in the same key, chord) is not the project's under it. An item already in "
        "the span on a track that receives a clip is refused (scene.insert.occupied), and "
        "an empty scene (scene.empty). A section named after the scene (name overrides) "
        "is added over the span. write_context writes the clips' own key and chords onto the "
        "context track under the span first (context in the answer says what happened). One "
        "undo step.";
    c.tags = {"clip launcher", "scene", "arrangement"};
    c.args = schema::object<SceneInsertArgs>("scene_insert_args")
                 .field("scene", &SceneInsertArgs::scene, idArg("sc", "Scene"))
                 .field("at", &SceneInsertArgs::at,
                        schema::number().min(0).doc("Start in beats, on a bar line."))
                 .field("bar", &SceneInsertArgs::bar,
                        schema::integer().range(1, kMaxBars).doc("Start bar, 1-based."))
                 .field("bars", &SceneInsertArgs::bars, schema::integer().min(1))
                 .field("name", &SceneInsertArgs::name)
                 .field("pooled", &SceneInsertArgs::pooled)
                 .defaultValue(false)
                 .field("follow", &SceneInsertArgs::follow, detail::followArgSchema())
                 .field("write_context", &SceneInsertArgs::writeContext,
                        schema::boolean().doc(kWriteContextDoc))
                 .defaultValue(false)
                 .build();
    c.result = schema::object<SceneInsertResult>("scene_insert")
                   .field("items", &SceneInsertResult::items, schema::arrayOf(laidItemSchema()))
                   .field("region", &SceneInsertResult::region)
                   .field("start", &SceneInsertResult::start,
                          schema::number().doc("The span's start, in beats."))
                   .field("end", &SceneInsertResult::end,
                          schema::number().doc("The span's end, in beats."))
                   .field("context", &SceneInsertResult::context, contextWrittenSchema())
                   .build();
    c.errors = {
        {"scene.at", "at is not on a bar line, or neither or both of at and bar",
         "give bar, or an at on a bar line"},
        {"scene.bars", "bars is out of range, or repeats a clip too many times",
         "give a whole number of bars from 1, or fewer of them"},
        {"scene.empty", "the scene has no clips", "add clips with clip.add"},
        {"scene.insert.occupied", "an item is already in the span on a track that gets a clip",
         "move or remove it, or choose another bar"},
        {"clip.passes", "a clip repeats a part of its content more often than there may be items",
         "give it a longer loop with clip.set, or insert fewer bars"}};
    c.examples = {{"A verse at bar 5", j(R"({"scene": "sc_1", "bar": 5, "bars": 4})"),
                   j(R"({"items": "<any>", "region": "<any>", "start": 16.0, "end": 32.0})"),
                   "song_with_clip"}};
    c.run = sceneInsert;
    addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Allow, .copies = "scene"});
}

Result<BuildResult> arrangementBuild(const BuildArgs& a, Context& ctx) {
    const model::Session s = app(ctx).view();
    if (a.sequence.empty() || a.sequence.size() > kMaxSequence)
        return Error("scene.sequence",
                     "the sequence has " + std::to_string(a.sequence.size()) + " entries",
                     "/sequence", "give 1 to 256 entries of {scene, bars}");
    auto first = startBar(s, a.at, a.at || a.bar ? a.bar : std::optional<std::int64_t>(1));
    if (!first) return std::move(first).error();
    std::vector<Placement> placements;
    std::int64_t bar = *first;
    for (const SequenceEntry& entry : a.sequence) {
        const std::string path = "/sequence/" + std::to_string(placements.size());
        auto scene = existing<model::Scene>(s, entry.scene, path + "/scene");
        if (!scene) return std::move(scene).error();
        placements.push_back({*scene, bar, entry.bars, {}, path});
        bar += std::clamp<std::int64_t>(entry.bars, 0, kMaxBars);
    }
    auto laid = SceneLayer(ctx, a.pooled, a.follow).lay(placements, a.writeContext);
    if (!laid) return std::move(laid).error();
    return BuildResult{std::move(*laid)};
}

void addArrangementBuild(cmd::Registry& registry) {
    Command<BuildArgs, BuildResult> c("arrangement.build", Kind::Edit);
    c.summary = "Lay a song out from scenes, each for some bars, in order.";
    c.description =
        "scene.insert for each entry of sequence in turn, each starting where the last ended, "
        "from bar or at (default bar 1), with a section for each. A scene may appear more "
        "than once. Every entry's refusal (scene.empty, scene.insert.occupied) "
        "names its index in path, and changes nothing; an empty "
        "sequence or one of more than 256 entries is scene.sequence. follow, pooled and each "
        "item's followed and context.mismatch are as scene.insert's. write_context writes each "
        "section's harmony from its scene's clips where the context track has none: a section "
        "with points under it is left alone, one whose clips disagree gets nothing, and each "
        "segment's context says which. One undo step.";
    c.tags = {"clip launcher", "scene", "arrangement"};
    auto entry = schema::object<SequenceEntry>("sequence_entry")
                     .field("scene", &SequenceEntry::scene, idArg("sc", "Scene"))
                     .field("bars", &SequenceEntry::bars, schema::integer().min(1))
                     .build();
    c.args = schema::object<BuildArgs>("arrangement_build_args")
                 .field("sequence", &BuildArgs::sequence, schema::arrayOf(entry))
                 .field("at", &BuildArgs::at,
                        schema::number().min(0).doc("Start in beats, on a bar line."))
                 .field("bar", &BuildArgs::bar,
                        schema::integer().range(1, kMaxBars).doc("Start bar, 1-based [1]."))
                 .field("pooled", &BuildArgs::pooled)
                 .defaultValue(false)
                 .field("follow", &BuildArgs::follow, detail::followArgSchema())
                 .field("write_context", &BuildArgs::writeContext,
                        schema::boolean().doc(kWriteContextDoc))
                 .defaultValue(false)
                 .build();
    auto segment = schema::object<Segment>("arrangement_segment")
                       .field("scene", &Segment::scene)
                       .field("region", &Segment::region)
                       .field("start", &Segment::start)
                       .field("end", &Segment::end)
                       .field("items", &Segment::items, schema::arrayOf(laidItemSchema()))
                       .field("context", &Segment::context, contextWrittenSchema())
                       .build();
    c.result = schema::object<BuildResult>("arrangement_build")
                   .field("segments", &BuildResult::segments, schema::arrayOf(segment))
                   .build();
    c.errors = {
        {"scene.sequence", "the sequence is empty or longer than 256 entries",
         "give 1 to 256 entries of {scene, bars}"},
        {"scene.empty", "a scene in the sequence has no clips", "add clips with clip.add"},
        {"scene.insert.occupied", "items are already in an entry's span",
         "move or remove them, or start at another bar"},
        {"clip.passes", "a clip repeats a part of its content more often than there may be items",
         "give it a longer loop with clip.set, or fewer bars"}};
    c.examples = {{"A verse for four bars from bar 5",
                   j(R"({"sequence": [{"scene": "sc_1", "bars": 4}], "bar": 5})"),
                   j(R"({"segments": "<any>"})"), "song_with_clip"}};
    c.run = arrangementBuild;
    addChecked(registry, std::move(c), {.copies = "sequence"});
}

}  // namespace

void registerSceneSectionCommands(cmd::Registry& registry) {
    addSceneInsert(registry);
    addArrangementBuild(registry);
}

}  // namespace supple::engine

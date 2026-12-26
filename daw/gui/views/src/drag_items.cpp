// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Drags of items: move and copy, trim and stretch, slip, fades, a take taken
// out, stretch markers, and the marquee.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>
#include <tuple>

#include "drag_tool.h"
#include "supple/model/active_take.h"
#include "supple/model/audio_warp.h"
#include "supple/model/note_gain.h"
#include "supple/ui/canvas.h"
#include "supple/ui/root.h"
#include "supple/views/launcher.h"
#include "supple/views/object_name.h"

namespace supple::views {
namespace {

// The items a drop on the launcher pane makes clips of: the pressed one and
// each other selected item, each with its cell from the cell dropped on: its
// track row's offset from the pressed item's (a move's offset), and its
// place in its track's run, in time order (the first item on a track takes
// the dropped scene, the next the scene after, each track's run its own).
// Ordered by row, then time. `hidden`: the first selected item on a track
// without a row (a collapsed folder's child, a hidden track), which refuses
// the drop as it refuses a move.
struct LauncherDrop {
    struct Entry {
        model::Id item;
        LauncherPane::DropCell cell;
    };
    std::vector<Entry> entries;
    std::optional<model::Id> hidden;
};
LauncherDrop launcherDropItems(const model::Session& s, const TrackLayout& layout, model::Id anchor,
                               const std::vector<model::Id>& selection) {
    LauncherDrop out;
    const model::Item* pressed = itemOf(s, anchor);
    const auto from = pressed ? layout.indexOf(pressed->track) : std::nullopt;
    if (!from) return out;
    std::vector<std::tuple<std::size_t, double, model::Id>> all{{*from, pressed->position, anchor}};
    for (model::Id id : selection) {
        const model::Item* it = id == anchor ? nullptr : itemOf(s, id);
        if (!it) continue;
        if (const auto row = layout.indexOf(it->track))
            all.emplace_back(*row, it->position, id);
        else if (!out.hidden)
            out.hidden = id;
    }
    std::sort(all.begin(), all.end());
    std::ptrdiff_t place = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& [row, position, id] = all[i];
        place = i > 0 && std::get<0>(all[i - 1]) == row ? place + 1 : 0;
        out.entries.push_back(
            {id, {static_cast<std::ptrdiff_t>(row) - static_cast<std::ptrdiff_t>(*from), place}});
    }
    return out;
}

// A finished section has its own attack and release. A split through
// a note needs an ordinary crossfade, even if both pieces still have code.
// Use the source interval *after* the gesture, in the old take's clock.
struct ScoreEdges {
    bool attack = false, release = false;
};
ScoreEdges scoreEdges(const model::Session& s, const model::Item& item, double from, double to) {
    const auto* take = model::activeTake(s, &item);
    if (!take || !take->music || !take->source) return {};
    const auto* media = s.media.find(*take->source);
    if (!media || media->frames <= 0 || media->sampleRate <= 0 ||
        media->hash != take->music->outputHash)
        return {};
    const model::AudioWarpMap warp(*take, model::loopSeconds(s, item, *take));
    const double first = warp.sourceAt(from) * media->sampleRate;
    const double last = warp.sourceAt(to) * media->sampleRate;
    const double frames = static_cast<double>(media->frames);
    // A render rounds the requested duration up to a complete frame.
    if (item.loop)
        return {std::abs(std::remainder(first, frames)) < 1,
                std::abs(std::remainder(last, frames)) < 1};
    return {first<1, last> frames - 1};
}
ScoreEdges scoreEdges(const model::Session& s, const model::Item& item) {
    const auto span = model::itemSpan(s, item);
    return scoreEdges(s, item, 0, span.endSec - span.startSec);
}

// Where a gesture puts an item: its reference in the steps (an id, or
// "$stepN.id" for a copy made by an earlier step), its track and beats.
struct Placed {
    std::string ref;
    std::optional<model::Id> id;
    model::Id track;
    double start = 0, end = 0;
    ScoreEdges edges;
    bool fades = true;  // MIDI has none
};
bool fades(const model::Session& s, const model::Item& item) {
    return model::playsFades(model::activeTake(s, &item));
}

Placed moved(const model::Session& s, const model::Item& source, std::string ref,
             std::optional<model::Id> id, model::Id track, double beat) {
    auto item = source;
    model::moveItem(s, item, track, beat);
    const auto span = model::itemSpan(s, item);
    return {std::move(ref),
            id,
            track,
            span.startBeat,
            s.timeMap->beatAt(span.endSec),
            scoreEdges(s, item, 0, span.endSec - span.startSec),
            fades(s, item)};
}

// Crossfades for the overlaps the placed items make with the items they do
// not move: the earlier item fades out and the later fades in over the
// overlap (seconds). An item inside another is left alone.
void addCrossfades(const model::Session& s, const std::vector<Placed>& placed,
                   std::vector<EditStep>& steps) {
    if (placed.empty()) return;
    std::map<model::Id, std::vector<const Placed*>> byTrack;
    std::set<model::Id> moving;
    for (const auto& p : placed) {
        byTrack[p.track].push_back(&p);
        if (p.id) moving.insert(*p.id);  // a copy can crossfade with its original
    }
    std::map<std::string, std::pair<std::optional<double>, std::optional<double>>> made;
    auto seconds = [&](double a, double b) {
        return s.timeMap->secondsAt(b) - s.timeMap->secondsAt(a);
    };
    // A stationary edge sees placements in gesture order. A placed edge
    // sees stationary items in id order. The last overlap on each edge wins.
    for (const auto& e : s.items) {
        const auto track = byTrack.find(e.value->track);
        if (track == byTrack.end() || moving.contains(e.id) || !fades(s, *e.value)) continue;
        const double os = startBeat(s, *e.value), oe = os + lengthBeats(s, *e.value);
        const auto edges = scoreEdges(s, *e.value);
        for (const Placed* placement : track->second) {
            const auto& p = *placement;
            if (!p.fades) continue;
            if (os < p.start && p.start < oe && oe < p.end) {  // o, then p
                if (edges.release && p.edges.attack) continue;
                const double len = seconds(p.start, oe);
                made[e.id.str()].second = len;
                made[p.ref].first = len;
            } else if (p.start < os && os < p.end && p.end < oe) {  // p, then o
                if (p.edges.release && edges.attack) continue;
                const double len = seconds(os, p.end);
                made[p.ref].second = len;
                made[e.id.str()].first = len;
            }
        }
    }
    for (const auto& [ref, fade] : made) {
        auto args = json::Value::object({{"item", ref}});
        if (fade.first) args["fade_in"] = *fade.first;
        if (fade.second) args["fade_out"] = *fade.second;
        steps.push_back({"item.set", std::move(args)});
    }
}

// A drag that holds an item. A click on it selects it.
class ItemTool : public DragTool {
  public:
    ItemTool(ItemGestures& g, const ui::PointerEvent& press, const Hit& hit)
        : DragTool(g, press), id_(hit.item), badge_(hit.takeBadge) {}

  protected:
    const model::Item* item() const { return itemOf(session(), id_); }
    // The selection, and the pressed item when a press does not select it (its
    // modifiers copy, toggle or extend).
    struct Held {
        model::Id id;
        const model::Item* item;
    };
    std::vector<Held> held() const {
        std::vector<Held> out;
        auto add = [&](model::Id id) {
            if (const model::Item* it = itemOf(session(), id)) out.push_back({id, it});
        };
        for (model::Id id : g_.selection()) add(id);
        if (!g_.isSelected(id_)) add(id_);
        return out;
    }
    void click(const ui::PointerEvent& e) override { g_.clickItem(id_, badge_, e.mods, mods_); }
    void outline(ui::Canvas& c, const ui::Rect& r) const {
        c.fillRect(r, c.theme().color("focus").withAlpha(0.25f));
        c.strokeRect(r, c.theme().color("focus"), 1.5f);
    }

    model::Id id_;
    bool badge_;
};

class MoveItems : public ItemTool {
  public:
    MoveItems(ItemGestures& g, const ui::PointerEvent& press, const Hit& hit, bool copy, bool free)
        : ItemTool(g, press, hit), copy_(copy), row_(hit.row) {
        free_ = free;
    }
    ui::Cursor cursor() const override { return moved_ ? ui::Cursor::Move : ui::Cursor::Arrow; }
    bool crossesRows() const override { return true; }
    ItemGestures::DragInfo info() const override { return {.beats = beats_, .rows = rows_}; }
    void cancelled() override { view().launcherPane().showDrop(std::nullopt); }

    void paint(ui::Canvas& c) const override {
        for (const auto& [id, it] : held())
            if (auto r = itemFace(view(), *it, {.beats = beats_, .rows = rows_})) outline(c, *r);
    }

  protected:
    void move(const ui::PointerEvent& e) override {
        const model::Session& s = session();
        const model::Item* pressed = item();
        if (!pressed) return;
        const auto items = held();
        const double from = startBeat(s, *pressed);
        beats_ = snap(from + travel(e)) - from;
        for (const auto& [id, it] : items)  // nothing before the start
            beats_ = std::max(beats_, -startBeat(s, *it));
        // Rows: every item must land where it can be.
        const int rows =
            static_cast<int>(view().rowAt(e.pos.y).value_or(row_)) - static_cast<int>(row_);
        const bool fits = std::ranges::all_of(
            items, [&](const Held& h) { return trackFor(*h.item, rows).has_value(); });
        rows_ = fits ? rows : 0;
        // Over the clip launcher: the cells they would become clips in, each
        // selected item's at its row offset from the pressed one.
        if (!view().launcherShown()) return;
        LauncherPane& pane = view().launcherPane();
        const LauncherDrop drop = launcherDropItems(s, view().trackLayout(), id_, g_.selection());
        std::vector<LauncherPane::DropCell> cells;
        for (const auto& entry : drop.entries) cells.push_back(entry.cell);
        pane.showDrop(pane.bounds().contains(e.pos) ? std::optional(e.pos) : std::nullopt,
                      std::move(cells), drop.hidden.has_value());
    }

    void drop(const ui::PointerEvent& e) override {
        if (view().launcherShown()) {
            LauncherPane& pane = view().launcherPane();
            pane.showDrop(std::nullopt);
            if (pane.bounds().contains(e.pos)) return dropOnLauncher(pane.hitAt(e.pos));
        }
        if (beats_ == 0 && rows_ == 0) return;
        const model::Session& s = session();
        std::vector<EditStep> steps;
        std::vector<Placed> placed;
        for (const auto& [id, it] : held()) {
            if (it->locked && !copy_) continue;
            const double to = startBeat(s, *it) + beats_;
            const auto track = trackFor(*it, rows_);
            if (!track) return;
            const bool crosses = *track != it->track;
            if (copy_) {
                steps.push_back(
                    {"item.duplicate", json::Value::object({{"item", id.str()}, {"to", to}})});
                const std::string made = "$step" + std::to_string(steps.size() - 1) + ".id";
                placed.push_back(moved(s, *it, made, std::nullopt, *track, to));
                if (crosses)
                    steps.push_back({"item.move", json::Value::object(
                                                      {{"item", made}, {"track", track->str()}})});
                continue;
            }
            auto args = json::Value::object({{"item", id.str()}, {"position", to}});
            if (crosses) args["track"] = track->str();
            steps.push_back({"item.move", std::move(args)});
            placed.push_back(moved(s, *it, id.str(), id, *track, to));
        }
        const bool one = placed.size() == 1;
        if (g_.autoCrossfade) addCrossfades(s, placed, steps);
        g_.runSteps(copy_ ? (one ? "Copy item" : "Copy items") : (one ? "Move item" : "Move items"),
                    steps);
    }

  private:
    // The track `rows` below an item's own, if it can hold the item.
    std::optional<model::Id> trackFor(const model::Item& it, int rows) const {
        if (rows == 0) return it.track;
        const TrackLayout& layout = view().trackLayout();
        const auto row = layout.indexOf(it.track);
        const auto target = row ? static_cast<std::ptrdiff_t>(*row) + rows : -1;
        if (target < 0 || static_cast<std::size_t>(target) >= layout.rowCount())
            return std::nullopt;
        const TrackRow& to = layout.rows()[static_cast<std::size_t>(target)];
        return holdsItem(session(), to, &it) ? std::optional(to.track) : std::nullopt;
    }

    void refuse(const Error& error) const {
        const Error named = objectNames(session(), error);
        if (const auto& onRefused = view().launcherCallbacks().onError)
            onRefused(named);
        else if (g_.onError)
            g_.onError(named);
    }
    void refuse(std::string message, std::string hint) const {
        refuse(Error("gui.launcher.drop", std::move(message), {}, std::move(hint)));
    }

    // Dropped in a launcher cell: a clip from a copy of the pressed item's
    // takes (clip.add {item}); clip.add refuses an occupied cell, its message
    // goes to the status line, and the item stays. With other items selected,
    // one clip each, each at its row offset from the pressed item's cell,
    // items on one track in the scenes from the dropped one in time order, in
    // one transaction (one undo step): a refusal of any refuses them all. An
    // offset past the rows or onto an automation lane, a run past the last
    // scene, or an item on a hidden track refuses the drop before anything is
    // sent.
    void dropOnLauncher(const LauncherPane::Hit& over) {
        using Kind = LauncherPane::Hit::Kind;
        if (!over.scene || over.kind == Kind::None || over.kind == Kind::Arr) return;
        const model::Session& s = session();
        const TrackLayout& layout = view().trackLayout();
        const LauncherDrop drop = launcherDropItems(s, layout, id_, g_.selection());
        auto nameOf = [&](model::Id id) {
            const model::Item* it = itemOf(s, id);
            std::string name = it ? Lanes::itemLabel(s, *it) : std::string();
            return name.empty() ? std::string("An item") : name;
        };
        if (drop.hidden)
            return refuse(nameOf(*drop.hidden) + " is on a hidden track",
                          "show its track (open its folder) or leave it out of the selection");
        auto clipFrom = [](model::Id track, model::Id scene, model::Id item) {
            return json::Value::object(
                {{"track", track.str()}, {"scene", scene.str()}, {"item", item.str()}});
        };
        if (drop.entries.size() <= 1 || !g_.run) {
            if (auto r = view().runLauncher("clip.add", clipFrom(over.track, *over.scene, id_)))
                if (const auto id = idIn(*r, "clip")) view().selectClips({*id});
            return;
        }
        const std::vector<model::Id> scenes = view().launcherGrid().scenes();
        const auto column = std::ranges::find(scenes, *over.scene) - scenes.begin();
        const auto count = static_cast<std::ptrdiff_t>(scenes.size());
        const auto rows = static_cast<std::ptrdiff_t>(layout.rowCount());
        std::vector<EditStep> steps;
        std::vector<ArrangeView::Cell> cells;
        for (const auto& [id, at] : drop.entries) {
            const std::ptrdiff_t row = static_cast<std::ptrdiff_t>(over.row) + at.row;
            const TrackRow* to =
                row >= 0 && row < rows ? &layout.rows()[static_cast<std::size_t>(row)] : nullptr;
            if (!to || to->lane())
                return refuse(nameOf(id) + " would land " +
                                  (to        ? "on an automation lane"
                                   : row < 0 ? "above the first track"
                                             : "below the last track"),
                              "drop the items where each one's row offset lands on a track");
            if (column + at.scene >= count) {
                // The track's whole run, against the scenes from the dropped one.
                const auto length = std::ranges::count_if(
                    drop.entries, [&](const auto& other) { return other.cell.row == at.row; });
                const auto left = count - column, more = length - left;
                return refuse(to->track.str() + "'s " + std::to_string(length) + " items need " +
                                  std::to_string(length) + " scenes from " + over.scene->str() +
                                  ", and there " +
                                  (left == 1 ? "is 1" : "are " + std::to_string(left)),
                              "add " + std::to_string(more) + (more == 1 ? " scene" : " scenes") +
                                  " after the last, or drop further left");
            }
            const model::Id scene = scenes[static_cast<std::size_t>(column + at.scene)];
            steps.push_back({"clip.add", clipFrom(to->track, scene, id)});
            cells.push_back({to->track, scene});
        }
        if (auto r = g_.run("Clips from items", steps); !r) return refuse(r.error());
        view().selectClipsIn(std::move(cells));
    }

    bool copy_;
    std::size_t row_;  // under the press
    double beats_ = 0;
    int rows_ = 0;
};

// Either edge of every held item, by the same amount.
class TrimItems : public ItemTool {
  public:
    TrimItems(ItemGestures& g, const ui::PointerEvent& press, const Hit& hit, bool stretch,
              bool free)
        : ItemTool(g, press, hit),
          start_(hit.zone == ItemGestures::Zone::TrimLeft),
          stretch_(stretch && !start_) {
        free_ = free;
    }
    ui::Cursor cursor() const override { return ui::Cursor::ResizeHorizontal; }
    ItemGestures::DragInfo info() const override { return {.beats = beats_}; }

    void paint(ui::Canvas& c) const override {
        const ui::Theme& t = c.theme();
        const FaceChange by = start_ ? FaceChange{.start = beats_} : FaceChange{.end = beats_};
        for (const auto& [id, it] : held()) {
            const auto r = it->locked ? std::nullopt : itemFace(view(), *it, by);
            if (!r) continue;
            c.fillRect(*r, t.color("focus").withAlpha(0.2f));
            c.fillRect({start_ ? r->x : r->right() - 2, r->y, 2, r->h}, t.color("focus"));
        }
        const model::Item* pressed = item();
        const model::Take* take = model::activeTake(session(), pressed);
        if (!stretch_ || !take || isMidi(take)) return;
        if (const auto r = itemFace(view(), *pressed, by)) {  // the rate the take will play at
            char buf[32];
            std::snprintf(buf, sizeof buf, "%.3gx", rateFor(*pressed, *take));
            c.text({r->right() - 70, r->y + 2, 64, 14}, buf, ui::Font::Mono, t.type("caption"),
                   t.color("ink"), ui::kRight | ui::kMiddle);
        }
    }

  protected:
    void move(const ui::PointerEvent& e) override {
        const model::Session& s = session();
        const model::Item* pressed = item();
        if (!pressed) return;
        const double edge = startBeat(s, *pressed) + (start_ ? 0.0 : lengthBeats(s, *pressed));
        beats_ = snap(edge + travel(e)) - edge;
        // Out to the timeline's start, in to the shortest an item can be.
        const double out = start_ ? 1.0 : -1.0;
        for (const auto& [id, it] : held())
            if (!it->locked)
                beats_ = out * std::min(out * beats_, lengthBeats(s, *it) - kMinLength);
        if (start_)
            for (const auto& [id, it] : held())
                if (!it->locked) beats_ = std::max(beats_, -startBeat(s, *it));
    }

    void drop(const ui::PointerEvent&) override {
        if (beats_ == 0) return;
        const model::Session& s = session();
        std::vector<EditStep> steps;
        std::vector<Placed> placed;
        bool stretched = false;
        for (const auto& [id, it] : held()) {
            if (it->locked) continue;
            const double start = startBeat(s, *it), length = lengthBeats(s, *it);
            if (start_) {
                steps.push_back({"item.set", json::Value::object({{"item", id.str()},
                                                                  {"position", start + beats_},
                                                                  {"length", length - beats_}})});
                const double shift =
                    s.timeMap->secondsAt(start + beats_) - s.timeMap->secondsAt(start);
                addTakeStarts(*it, shift, steps);
                const auto span = model::itemSpan(s, *it);
                placed.push_back({id.str(), id, it->track, start + beats_, start + length,
                                  scoreEdges(s, *it, shift, span.endSec - span.startSec),
                                  fades(s, *it)});
                continue;
            }
            steps.push_back({"item.set", json::Value::object(
                                             {{"item", id.str()}, {"length", length + beats_}})});
            const double end = start + length + beats_;
            double seconds = s.timeMap->secondsAt(end) - s.timeMap->secondsAt(start);
            // Stretching audio: convert the end back to the old take's clock.
            if (const model::Take* take = model::activeTake(s, it);
                stretch_ && take && !isMidi(take)) {
                const double rate = rateFor(*it, *take);
                steps.push_back({"take.set", json::Value::object({{"take", it->activeTake->str()},
                                                                  {"playrate", rate}})});
                seconds *= rate / take->playrate;
                stretched = true;
            }
            placed.push_back({id.str(), id, it->track, start, end, scoreEdges(s, *it, 0, seconds),
                              fades(s, *it)});
        }
        const std::string what = start_      ? "Trim item start"
                                 : stretched ? "Stretch item"
                                             : "Trim item end";
        const bool one = placed.size() == 1;
        if (g_.autoCrossfade) addCrossfades(s, placed, steps);
        g_.runSteps(one ? what : what + "s", steps);
    }

  private:
    // The takes' sources stay where they were under a moved start. Before a
    // take's material starts there is silence (a negative offset), as slipping
    // gives it.
    void addTakeStarts(const model::Item& it, double seconds, std::vector<EditStep>& steps) const {
        for (model::Id id : it.takes) {
            const auto* take = session().takes.find(id);
            if (!take) continue;
            auto args = json::Value::object({{"take", id.str()}});
            if (isMidi(take))
                args["start_offset"] =
                    take->startOffset + beats_ * (take->playrate > 0 ? take->playrate : 1.0);
            else
                args["rebase_seconds"] = seconds;
            steps.push_back({"take.set", std::move(args)});
        }
    }
    // The play rate that keeps a take's material filling its item.
    double rateFor(const model::Item& it, const model::Take& take) const {
        const model::Session& s = session();
        const double rate = take.playrate > 0 ? take.playrate : 1.0;
        const double from = startBeat(s, it), to = from + lengthBeats(s, it);
        const double start = s.timeMap->secondsAt(from);
        const double before = s.timeMap->secondsAt(to) - start;
        const double after = s.timeMap->secondsAt(to + beats_) - start;
        return std::clamp(after > 0 ? rate * before / after : rate, 0.01, 100.0);
    }

    bool start_, stretch_;
    double beats_ = 0;
};

// The heard take's source moves under its item.
class SlipTake : public ItemTool {
  public:
    using ItemTool::ItemTool;
    ui::Cursor cursor() const override { return ui::Cursor::ResizeHorizontal; }

    void paint(ui::Canvas& c) const override {
        const model::Item* it = item();
        const auto r = it ? itemFace(view(), *it, {}) : std::nullopt;
        if (!r) return;
        const ui::Color ink = c.theme().color("focus");
        const double start = startBeat(session(), *it);
        const float dx = view().xAtBeat(start + beats_) - view().xAtBeat(start);
        const ui::Point middle{r->x + r->w / 2, r->y + r->h / 2};
        c.strokeRect(*r, ink, 1.5f);
        c.line(middle, {middle.x + dx, middle.y}, ink, 2);
    }

  protected:
    void move(const ui::PointerEvent& e) override { beats_ = travel(e); }
    void drop(const ui::PointerEvent&) override {
        const model::Session& s = session();
        const model::Item* it = item();
        const model::Take* take = model::activeTake(s, it);
        if (!take || it->locked || beats_ == 0) return;
        const double start = startBeat(s, *it);
        const double moved =
            isMidi(take) ? beats_
                         : s.timeMap->secondsAt(start + beats_) - s.timeMap->secondsAt(start);
        // Past the source's start is silence first (a negative offset).
        g_.runSteps(
            "Slip item",
            {{"take.set",
              json::Value::object(
                  {{"take", it->activeTake->str()},
                   {"start_offset",
                    take->startOffset - moved * (take->playrate > 0 ? take->playrate : 1.0)}})}});
    }

  private:
    double beats_ = 0;
};

class DragFade : public ItemTool {
  public:
    DragFade(ItemGestures& g, const ui::PointerEvent& press, const Hit& hit, bool cycles)
        : ItemTool(g, press, hit), in_(hit.zone == ItemGestures::Zone::FadeIn), cycles_(cycles) {}
    ui::Cursor cursor() const override { return ui::Cursor::ResizeHorizontal; }

    void paint(ui::Canvas& c) const override {
        const model::Item* it = item();
        const auto r = it ? itemFace(view(), *it, {}) : std::nullopt;
        if (!r) return;
        const auto w = static_cast<float>(seconds_ * view().viewport().pixelsPerSecond);
        const ui::Rect body = Lanes::fadeArea(*r);  // where the fade draws
        const ui::Color ink = c.theme().color("focus");
        if (in_)
            c.line({body.x, body.bottom()}, {body.x + w, body.y}, ink, 2);
        else
            c.line({body.right() - w, body.y}, {body.right(), body.bottom()}, ink, 2);
    }

  protected:
    void move(const ui::PointerEvent& e) override {
        const model::Item* it = item();
        if (!it) return;
        const auto span = model::itemSpan(session(), *it);
        const double at = view().timeAt(e.pos.x);
        seconds_ = std::clamp(in_ ? at - span.startSec : span.endSec - at, 0.0,
                              span.endSec - span.startSec);
    }
    void drop(const ui::PointerEvent&) override {
        const model::Item* it = item();
        if (!it || it->locked) return;
        g_.runSteps(
            in_ ? "Fade in" : "Fade out",
            {{"item.set", json::Value::object(
                              {{"item", id_.str()}, {in_ ? "fade_in" : "fade_out", seconds_}})}});
    }
    void click(const ui::PointerEvent& e) override {
        const model::Item* it = item();
        if (!cycles_ || !it || it->locked) return ItemTool::click(e);
        static constexpr const char* kShapes[] = {"linear",    "slow", "fast", "slow_fast",
                                                  "fast_slow", "cos",  "exp"};
        const auto now = static_cast<std::size_t>(in_ ? it->fadeIn.shape : it->fadeOut.shape);
        g_.runSteps(
            in_ ? "Fade-in shape" : "Fade-out shape",
            {{"item.set", json::Value::object({{"item", id_.str()},
                                               {in_ ? "fade_in_shape" : "fade_out_shape",
                                                kShapes[(now + 1) % std::size(kShapes)]}})}});
    }

  private:
    bool in_, cycles_;
    double seconds_ = 0;
};

// One take leaves its item for a place of its own.
class TakeOut : public ItemTool {
  public:
    TakeOut(ItemGestures& g, const ui::PointerEvent& press, const Hit& hit)
        : ItemTool(g, press, hit) {
        const model::Item& it = *item();
        const auto heard = std::ranges::find(it.takes, it.activeTake.value_or(model::Id{}));
        take_ = hit.takeLane.value_or(
            heard == it.takes.end() ? 0 : static_cast<std::size_t>(heard - it.takes.begin()));
    }
    ui::Cursor cursor() const override { return moved_ ? ui::Cursor::Move : ui::Cursor::Arrow; }
    bool crossesRows() const override { return true; }
    ItemGestures::DragInfo info() const override { return {.beats = beats_, .rows = rows_}; }

    void paint(ui::Canvas& c) const override {
        const model::Item* it = item();
        if (!it || take_ >= it->takes.size()) return;
        const auto r = itemFace(view(), *it, {.beats = beats_, .rows = rows_});
        if (!r) return;
        outline(c, *r);
        const model::Take* tk = session().takes.find(it->takes[take_]);
        c.text({r->x + 4, r->y + 1, std::max(0.0f, r->w - 8), 14},
               tk && !tk->name.empty() ? tk->name : std::string("Take"), ui::Font::Ui,
               c.theme().type("caption"), c.theme().color("ink"));
    }

  protected:
    void move(const ui::PointerEvent& e) override {
        const model::Session& s = session();
        const model::Item* it = item();
        if (!it) return;
        const double from = startBeat(s, *it);
        beats_ = std::max(snap(from + travel(e)), 0.0) - from;
        const TrackLayout& layout = view().trackLayout();
        const auto row = layout.indexOf(it->track), target = view().rowAt(e.pos.y);
        if (row && target && holdsItem(s, layout.rows()[*target], it))
            rows_ = static_cast<int>(*target) - static_cast<int>(*row);
    }
    void drop(const ui::PointerEvent&) override {
        const model::Item* it = item();
        if (!it || it->locked || take_ >= it->takes.size()) return;
        const TrackLayout& layout = view().trackLayout();
        const auto row = layout.indexOf(it->track);
        const auto target = row ? static_cast<std::ptrdiff_t>(*row) + rows_ : -1;
        if (target < 0 || static_cast<std::size_t>(target) >= layout.rowCount()) return;
        const auto r = g_.runSteps(
            "Take out take",
            {{"take.extract",
              json::Value::object(
                  {{"take", it->takes[take_].str()},
                   {"track", layout.rows()[static_cast<std::size_t>(target)].track.str()},
                   {"position", startBeat(session(), *it) + beats_}})}});
        if (const auto id = r ? idIn(*r, "item") : std::nullopt) g_.select({*id});
    }
    void click(const ui::PointerEvent&) override {}

  private:
    std::size_t take_ = 0;
    double beats_ = 0;
    int rows_ = 0;
};

// A stretch marker of the heard take, or a transient, which becomes one.
struct WarpPlace {
    std::optional<std::size_t> marker;
    double source = 0, at = 0;  // in the source, and seconds from the item's start
};

class DragWarp : public ItemTool {
  public:
    DragWarp(ItemGestures& g, const ui::PointerEvent& press, const Hit& hit, WarpPlace place)
        : ItemTool(g, press, hit),
          place_(place),
          version_(session().version),
          generation_(view().projectGeneration()) {}
    ui::Cursor cursor() const override { return ui::Cursor::ResizeHorizontal; }

    void paint(ui::Canvas& c) const override {
        const model::Item* it = item();
        const auto r = it ? itemFace(view(), *it, {}) : std::nullopt;
        if (!r) return;
        const float x = view().xAt(model::itemSpan(session(), *it).startSec + place_.at);
        const ui::Color ink = c.theme().color("focus");
        c.fillRect({x - 1, r->y + 17, 2, std::max(0.f, r->h - 17)}, ink);
        c.fillRect({x - 4, r->y + 17, 9, 5}, ink);
    }

  protected:
    void move(const ui::PointerEvent& e) override {
        const model::Item* it = item();
        if (!it) return;
        const auto span = model::itemSpan(session(), *it);
        free_ = (e.mods & ui::kShift) != 0;
        place_.at = std::clamp(session().timeMap->secondsAt(snap(beatAt(e))) - span.startSec, 0.,
                               span.endSec - span.startSec);
    }
    void drop(const ui::PointerEvent&) override {
        const model::Item* it = item();
        if (!it || !it->activeTake) return;
        if (version_ != session().version || generation_ != view().projectGeneration() ||
            (g_.projectGeneration && g_.projectGeneration() != generation_)) {
            if (g_.onError)
                g_.onError(Error("warp.changed", "audio changed during marker drag", {},
                                 "drag the marker again"));
            return;
        }
        auto args = json::Value::object({{"take", it->activeTake->str()}, {"item_pos", place_.at}});
        if (place_.marker)
            args["index"] = static_cast<std::uint64_t>(*place_.marker);
        else
            args["source_pos"] = place_.source;
        g_.runSteps("Warp audio",
                    {{place_.marker ? "take.stretch.move" : "take.stretch.add", std::move(args)}});
    }

  private:
    WarpPlace place_;
    std::uint64_t version_, generation_;
};

class Marquee : public DragTool {
  public:
    Marquee(ItemGestures& g, const ui::PointerEvent& press, bool adds, std::optional<model::Id> env,
            std::optional<model::Id> item)
        : DragTool(g, press),
          adds_(adds),
          env_(env),
          item_(item),
          rect_{press.pos.x, press.pos.y, 0, 0} {
        if (!adds) return;
        items_ = g.selection();
        points_ = g.pointSelection();
    }
    bool crossesRows() const override { return true; }

    void paint(ui::Canvas& c) const override {
        c.fillRect(rect_, c.theme().color("selection").withAlpha(0.3f));
        c.strokeRect(rect_, c.theme().color("focus"));
    }

  protected:
    void move(const ui::PointerEvent& e) override {
        const ui::Point from = pressPoint();
        rect_ = {std::min(from.x, e.pos.x), std::min(from.y, e.pos.y), std::abs(e.pos.x - from.x),
                 std::abs(e.pos.y - from.y)};
        if (!moved_) return;  // a click: the selection stays
        g_.selectPointsIn(rect_, points_);
        std::vector<model::Id> picked = items_;
        const std::set<model::Id> before(picked.begin(), picked.end());
        const auto& lanes = view().lanes();
        for (std::size_t r = 0; r < lanes.rowCount(); ++r) {
            const auto row = lanes.rowRect(r);
            if (row.y >= rect_.bottom()) break;
            if (row.bottom() <= rect_.y) continue;
            const auto first = static_cast<std::ptrdiff_t>(picked.size());
            for (model::Id id : lanes.itemsInRow(r)) {
                const auto ir = lanes.itemRect(r, *session().items.find(id));
                if (ir.x >= rect_.right()) break;  // the row is in time order
                if (ir.right() > rect_.x && ir.y < rect_.bottom() && ir.bottom() > rect_.y &&
                    !before.contains(id))
                    picked.push_back(id);
            }
            // Keep the gesture's row, then item-id order for later edits.
            std::sort(picked.begin() + first, picked.end());
        }
        g_.select(std::move(picked));
    }
    void drop(const ui::PointerEvent&) override { g_.finishMarquee(); }
    void click(const ui::PointerEvent& e) override {
        if (env_) {
            if (e.button == 3) g_.openEnvMenu(*env_, pressPoint());
        } else if (item_) {
            if (!g_.isSelected(*item_)) g_.select({*item_});
            g_.openItemMenu(e.pos, *item_);
        } else if (e.button == 3) {
            if (view().lanesRect().contains(e.pos)) g_.openSpaceMenu(e.pos);
        } else if (!adds_) {
            g_.select({});
            if (g_.onSeek) g_.onSeek(std::max(0.0, view().timeAt(pressPoint().x)));
        }
    }

  private:
    bool adds_;
    std::optional<model::Id> env_, item_;
    ui::Rect rect_;
    std::vector<model::Id> items_;  // what it adds to
    ItemGestures::PointSelection points_;
};

}  // namespace

DragPtr moveItems(ItemGestures& g, const ui::PointerEvent& e, const Hit& hit, bool copy,
                  bool free) {
    return std::make_unique<MoveItems>(g, e, hit, copy, free);
}
DragPtr trimItems(ItemGestures& g, const ui::PointerEvent& e, const Hit& hit, bool stretch,
                  bool free) {
    return std::make_unique<TrimItems>(g, e, hit, stretch, free);
}
DragPtr slipTake(ItemGestures& g, const ui::PointerEvent& e, const Hit& hit) {
    return std::make_unique<SlipTake>(g, e, hit);
}
DragPtr dragFade(ItemGestures& g, const ui::PointerEvent& e, const Hit& hit, bool cycles) {
    return std::make_unique<DragFade>(g, e, hit, cycles);
}
DragPtr takeOut(ItemGestures& g, const ui::PointerEvent& e, const Hit& hit) {
    return std::make_unique<TakeOut>(g, e, hit);
}
DragPtr dragMarquee(ItemGestures& g, const ui::PointerEvent& e, bool adds,
                    std::optional<model::Id> env, std::optional<model::Id> item) {
    return std::make_unique<Marquee>(g, e, adds, env, item);
}

DragPtr dragWarp(ItemGestures& g, const ui::PointerEvent& e, const Hit& hit) {
    const model::Session& s = g.view().session();
    const model::Item* it = itemOf(s, hit.item);
    const model::Take* take = model::activeTake(s, it);
    if (!take || it->locked || e.pos.y < hit.rect.y + 17 || !take->source ||
        take->source->kind != model::Kind::Media)
        return nullptr;
    const auto span = model::itemSpan(s, *it);
    float distance = 5;
    std::optional<WarpPlace> nearest;
    const double loop = model::loopSeconds(s, *it, *take);
    // What the command makes of the map before it edits it: which markers are inner
    // ones, and their numbers.
    model::Take anchored = *take;
    if (!anchored.stretchMarkers.empty())
        model::anchorWarp(anchored, span.endSec - span.startSec, loop);
    const model::AudioWarpMap map(anchored, loop);
    const double pressed = g.view().timeAt(e.pos.x) - span.startSec;
    auto candidate = [&](WarpPlace place) {
        // In an item that loops, the pass nearest to the pointer.
        if (map.passSeconds() > 0)
            place.at += std::round((pressed - place.at) / map.passSeconds()) * map.passSeconds();
        const float d = std::abs(g.view().xAt(span.startSec + place.at) - e.pos.x);
        if (place.at <= 0 || place.at >= span.endSec - span.startSec || d > distance) return;
        distance = d;
        nearest = place;
    };
    if (take->transients)
        for (double source : take->transients->positions)
            candidate({{}, source, map.itemAt(source)});
    for (std::size_t i = 1; i + 1 < anchored.stretchMarkers.size(); ++i)
        candidate({i, anchored.stretchMarkers[i].sourcePos, anchored.stretchMarkers[i].itemPos});
    if (!nearest) return nullptr;
    return std::make_unique<DragWarp>(g, e, hit, *nearest);
}

}  // namespace supple::views

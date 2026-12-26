// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "drag_tool.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "supple/model/active_take.h"
#include "supple/model/freeze.h"
#include "supple/model/groups.h"
#include "supple/model/note_gain.h"
#include "supple/time/bar_grid.h"
#include "supple/ui/canvas.h"
#include "supple/ui/root.h"
#include "supple/views/arrange.h"
#include "supple/views/comp_view.h"
#include "supple/views/envelope_lane.h"
#include "supple/views/object_name.h"

namespace supple::views {

std::optional<EnvFrame> envFrame(const ArrangeView& v, model::Id id, const model::Envelope& env) {
    const model::Session& s = v.session();
    if (env.target.object.kind == model::Kind::Take) {
        const auto scale = envScale(env);
        if (!scale) return std::nullopt;
        const auto* item = v.trackLayout().activeItem(env.target.object);
        if (!item) return std::nullopt;
        const auto row = v.trackLayout().indexOf(item->track);
        if (!row) return std::nullopt;
        return EnvFrame{Lanes::takeEnvArea(v.lanes().itemRect(*row, *item)), startBeat(s, *item),
                        *scale};
    }
    const auto row = v.trackLayout().indexOfEnv(id);
    const auto scale = v.trackLayout().scaleOf(env);
    if (!row || !scale) return std::nullopt;
    return EnvFrame{Lanes::envArea(v.rowRect(*row)), 0.0, *scale};
}

const std::vector<model::EnvPoint>& beatPoints(const model::Session& s, const model::Envelope& env,
                                               std::vector<model::EnvPoint>& room) {
    // A take's are beats from its item's start.
    if (env.timebase != model::Timebase::Time || env.target.object.kind == model::Kind::Take)
        return env.points;
    room = env.points;
    for (model::EnvPoint& point : room) point.pos = s.timeMap->beatAt(point.pos);
    return room;
}

std::optional<ui::Rect> itemFace(const ArrangeView& v, const model::Item& it,
                                 const FaceChange& by) {
    const model::Session& s = v.session();
    const auto row = v.trackLayout().indexOf(it.track);
    if (!row) return std::nullopt;
    const auto target = static_cast<std::ptrdiff_t>(*row) + by.rows;
    if (target < 0 || static_cast<std::size_t>(target) >= v.trackLayout().rowCount())
        return std::nullopt;
    const double start = startBeat(s, it) + by.beats;
    const float x0 = v.xAtBeat(start + by.start),
                x1 = v.xAtBeat(start + lengthBeats(s, it) + by.end);
    return Lanes::clipFace(
        Lanes::itemFrame(v.rowRect(static_cast<std::size_t>(target)), x0, std::max(x0 + 2, x1)));
}

DragTool::DragTool(ItemGestures& gestures, const ui::PointerEvent& press)
    : g_(gestures),
      mods_(press.mods),
      free_((press.mods & ui::kShift) != 0),
      pressSeconds_(view().timeAt(press.pos.x)),
      pressY_(press.pos.y - view().lanesRect().y + view().viewport().scrollY) {}

ui::Point DragTool::pressPoint() const {
    return {view().xAt(pressSeconds_), pressY_ + view().lanesRect().y - view().viewport().scrollY};
}

double DragTool::pressBeat() const {
    return session().timeMap->beatAt(std::max(0.0, pressSeconds_));
}

bool DragTool::pointer(const ui::PointerEvent& e) {
    if (!holds()) return false;
    moved_ = moved_ || movedX(e) + movedY(e) > 3;
    move(e);
    return true;
}

void DragTool::release(const ui::PointerEvent& e) { moved_ ? drop(e) : click(e); }

namespace {

constexpr float kEdge = 6;    // px at an item's ends that trim it
constexpr float kHandle = 9;  // the fade handles' square at the top corners

// The ghost and selection layer on the root's overlay: repainted every frame,
// so a drag never damages the cached content.
class Ghost : public ui::Node {
  public:
    explicit Ghost(const ItemGestures& gestures) : Node("arrange.ghost"), gestures_(gestures) {
        setBounds({0, 0, 1e6f, 1e6f});
    }
    void paint(ui::Canvas& c) override {
        const ItemGestures& g = gestures_;
        const ArrangeView& v = g.view();
        if (!v.visibleInTree()) return;  // the overlay outlives the visible arrangement tab
        const model::Session& s = v.session();
        const ui::Rect lanes = v.lanesRect();
        if (lanes.w <= 0) return;
        const ui::Theme& t = c.theme();
        c.save();
        c.clip(lanes);
        // The selection: each selected item is lit (a wash of its own colour
        // over its body) and outlined in the focus colour, with a hairline of
        // the ground inside the outline: on an orange or red item the outline
        // and the body are close in hue, and the hairline keeps them apart.
        for (model::Id id : g.selection())
            if (const model::Item* it = itemOf(s, id))
                if (auto r = itemFace(v, *it)) {
                    const model::Track* track = s.tracks.find(it->track);
                    const ui::Color own = Lanes::itemColor(
                        t, *it, track, track ? track->type : model::StripType::Channel);
                    const float corner = t.radius("clip");
                    c.fillRound(*r, corner, own.withAlpha(0.07f));
                    c.strokeRound(*r, corner,
                                  t.color(t.design() == ui::Design::Slate ? "white" : "focus"), 2);
                    if (r->w > 8 && r->h > 8)
                        c.strokeRound(r->inset(2), std::max(0.f, corner - 2), t.color("ground"), 1);
                }
        // Selected automation points (filled), unless a drag draws them moved.
        if (!g.tool() || !g.tool()->drawsPoints())
            for (model::Id pe : g.pointEnvelopes())
                if (const model::Envelope* env = s.envelopes.find(pe))
                    if (const auto frame = envFrame(v, pe, *env))
                        for (const model::EnvPoint& pt : g.selectedPoints(pe)) {
                            const float x =
                                v.xAt(s.timeMap->secondsAt(frame->offsetBeats + pt.pos));
                            if (x < lanes.x - 4 || x > lanes.right() + 4) continue;
                            c.fillRect({x - 4, frame->y(pt.value) - 4, 8, 8}, t.color("focus"));
                        }
        // A launcher clip in hand over the lanes: where its copy lands.
        if (const auto& cg = g.clipGhost())
            if (const auto row = v.trackLayout().indexOf(cg->track)) {
                const ui::Rect r = v.rowRect(*row);
                const float x0 = v.xAt(s.timeMap->secondsAt(cg->start)),
                            x1 = v.xAt(s.timeMap->secondsAt(cg->end));
                const ui::Rect ghost{x0, r.y + 1, std::max(2.0f, x1 - x0), r.h - 2};
                c.fillRect(ghost, t.color("focus").withAlpha(0.25f));
                c.strokeRound(ghost, t.radius("clip"), t.color("focus"), 1.5f);
            }
        // A launcher scene in hand over the lanes: a drop marker at the bar it
        // lands on, the span it covers, and each clip's copy on its track.
        if (const auto& sg = g.sceneGhost()) {
            const float x0 = v.xAt(s.timeMap->secondsAt(sg->start)),
                        x1 = v.xAt(s.timeMap->secondsAt(sg->end));
            c.fillRect({x0, lanes.y, std::max(2.0f, x1 - x0), lanes.h},
                       t.color("focus").withAlpha(0.08f));
            for (model::Id track : sg->tracks)
                if (const auto row = v.trackLayout().indexOf(track)) {
                    const ui::Rect r = v.rowRect(*row);
                    const ui::Rect ghost{x0, r.y + 1, std::max(2.0f, x1 - x0), r.h - 2};
                    c.fillRect(ghost, t.color("focus").withAlpha(0.25f));
                    c.strokeRound(ghost, t.radius("clip"), t.color("focus"), 1.5f);
                }
            c.fillRect({x0 - 1, lanes.y, 2, lanes.h}, t.color("focus"));
        }
        if (g.tool()) g.tool()->paint(c);
        c.restore();
    }

  private:
    const ItemGestures& gestures_;
};

}  // namespace

ItemGestures::ItemGestures(ArrangeView& view) : view_(view) {}
ItemGestures::~ItemGestures() = default;

void ItemGestures::installOverlay(ui::Root& root) {
    root_ = &root;
    if (!overlay_) overlay_ = root.addOverlay(std::make_unique<Ghost>(*this));
}

void ItemGestures::showSceneGhost(std::optional<SceneGhost> ghost) {
    if (ghost == sceneGhost_) return;
    sceneGhost_ = std::move(ghost);
    if (root_) root_->requestAnimationFrame();
}

void ItemGestures::showClipGhost(std::optional<ClipGhost> ghost) {
    if (ghost == clipGhost_) return;
    clipGhost_ = std::move(ghost);
    if (root_) root_->requestAnimationFrame();
}

const std::vector<model::Id>& ItemGestures::selection() const { return view_.selection().items(); }

bool ItemGestures::isSelected(model::Id item) const { return view_.selection().hasItem(item); }

void ItemGestures::select(std::vector<model::Id> items) {
    const auto& s = view_.session();
    if (!s.groups.empty()) {
        const auto seeds = items.size();
        std::set<model::Id> seen(items.begin(), items.end());
        for (std::size_t i = 0; i < seeds; ++i)
            for (auto peer : model::linkedItems(s, items[i]))
                if (seen.insert(peer).second) items.push_back(peer);
    }
    view_.selection().selectItems(std::move(items));
    view_.showSelection();
}

double ItemGestures::gridBeats() const {
    // At the tempo in the middle of the view: a beat may be much longer elsewhere.
    const time::TimeMap& map = *view_.session().timeMap;
    const auto& v = view_.viewport();
    const double middle = std::floor(map.beatAt(std::max(
        0.0, v.startSeconds + static_cast<double>(view_.lanesRect().w) / 2 / v.pixelsPerSecond)));
    const double secondsPerBeat = std::max(1e-6, map.secondsAt(middle + 1) - map.secondsAt(middle));
    const double pxPerBeat = v.pixelsPerSecond * secondsPerBeat;
    for (double g : {1.0 / 16, 1.0 / 8, 1.0 / 4, 1.0 / 2, 1.0, 2.0, 4.0, 8.0, 16.0, 32.0})
        if (g * pxPerBeat >= 10 - 1e-6) return g;
    return 32.0;
}

double ItemGestures::beatAtX(float x) const {
    return view_.session().timeMap->beatAt(std::max(0.0, view_.timeAt(x)));
}

double ItemGestures::snap(double beat, bool free) const {
    if (free) return beat;
    const time::TimeMap& map = *view_.session().timeMap;
    const double step = gridBeats();
    const int bar = map.barBeat(beat).bar;
    const double length = map.barLength(bar);
    if (step <= 1 || (step < length && std::fmod(length, step) == 0))
        return time::BarGrid(map, step).nearestLine(beat);
    // Zoomed out: the bar lines that are drawn. Steps that would stop inside a bar of an odd
    // length are none.
    const int bars = view_.lanes().grid().stride;
    const int first = bar - ((bar - 1) % bars + bars) % bars;
    const double before = map.beatOfBar(first), after = map.beatOfBar(first + bars);
    return beat - before < after - beat ? before : after;
}

std::optional<ItemGestures::Hit> ItemGestures::hit(ui::Point p) const {
    if (!view_.lanesRect().contains(p)) return std::nullopt;
    const auto row = view_.rowAt(p.y);
    if (!row || view_.trackLayout().rows()[*row].lane())
        return std::nullopt;  // a lane has no items
    const model::Session& s = view_.session();
    // A comp's seam, across the pieces' height: it moves the seam, never
    // trims the pieces beside it (that would break the comp).
    for (const CompSeam& seam : view_.lanes().compSeams(*row)) {
        if (std::abs(view_.xAt(seam.seconds) - p.x) > kEdge) continue;
        // The left piece's take badge, which a long crossfade can bring
        // within reach of the seam, keeps its press.
        if (const model::Item* left = itemOf(s, seam.left)) {
            const ui::Rect lr = view_.lanes().itemRect(*row, *left);
            if (left->takes.size() > 1 && p.x >= lr.right() - 24 && p.x < lr.right() - kHandle &&
                p.y >= lr.y && p.y < lr.y + 16) {
                Hit h;
                h.item = seam.left;
                h.row = *row;
                h.rect = lr;
                h.zone = Zone::Move;
                h.takeBadge = true;
                return h;
            }
        }
        const model::Item* right = itemOf(s, seam.right);
        if (!right) continue;
        Hit h;
        h.item = seam.right;
        h.row = *row;
        h.rect = view_.lanes().itemRect(*row, *right);
        if (p.y < h.rect.y || p.y >= h.rect.bottom()) continue;
        h.zone = p.y < h.rect.y + kHandle ? Zone::CompFade : Zone::Seam;
        h.seamLeft = seam.left;
        return h;
    }
    // Start at the last item drawn at or before this pixel. A short
    // foreground item can still leave a longer one underneath exposed.
    const auto& ids = view_.lanes().itemsInRow(*row);
    auto end = std::ranges::upper_bound(ids, p.x, {}, [&](model::Id id) {
        return view_.lanes().itemRect(*row, *s.items.find(id)).x;
    });
    while (end != ids.begin()) {
        Hit h;
        h.item = *--end;
        const auto& it = *s.items.find(h.item);
        h.row = *row;
        h.rect = view_.lanes().itemRect(*row, it);
        if (!h.rect.contains(p)) continue;
        const ui::Rect& r = h.rect;
        const bool fades = r.w > 4 * kHandle && model::playsFades(model::activeTake(s, &it));
        if (it.takes.size() > 1 && p.x >= r.right() - 24 && p.x < r.right() - kHandle &&
            p.y < r.y + 16)
            h.takeBadge = true;
        if (fades && p.y < r.y + kHandle && p.x < r.x + kHandle)
            h.zone = Zone::FadeIn;
        else if (fades && p.y < r.y + kHandle && p.x > r.right() - kHandle)
            h.zone = Zone::FadeOut;
        else if (r.w > 3 * kEdge && p.x < r.x + kEdge)
            h.zone = Zone::TrimLeft;
        else if (r.w > 3 * kEdge && p.x > r.right() - kEdge)
            h.zone = Zone::TrimRight;
        else
            h.zone = Zone::Move;
        // Below the name bar of an item showing its take lanes: comping.
        if (h.zone == Zone::Move && !h.takeBadge && p.y >= r.y + 15 &&
            Lanes::showsTakeLanes(r, it.takes.size())) {
            const ui::Rect first = Lanes::takeLaneRect(r, it.takes.size(), 0);
            const auto index = static_cast<std::size_t>(std::max(0.0f, (p.y - first.y) / first.h));
            h.takeLane = std::min(index, it.takes.size() - 1);
            h.zone = Zone::Comp;
        }
        return h;
    }
    return std::nullopt;
}

bool ItemGestures::dragCrossesRows() const { return tool_ && tool_->crossesRows(); }

ItemGestures::DragInfo ItemGestures::dragInfo() const { return tool_ ? tool_->info() : DragInfo{}; }

ui::Cursor ItemGestures::cursorAt(ui::Point p) const {
    if (tool_) return tool_->cursor();
    // At rest only the places whose press is not a plain move or selection
    // say so: an item's body keeps the arrow.
    if (const auto lane = view_.rowAt(p.y); lane && view_.trackLayout().rows()[*lane].lane()) {
        const auto& env = view_.trackLayout().rows()[*lane].env;
        const auto ai = env ? autoItemAt(*env, p) : std::nullopt;
        return ai && ai->zone == AutoZone::Length ? ui::Cursor::ResizeHorizontal
                                                  : ui::Cursor::Arrow;
    }
    const auto h = hit(p);
    if (!h || h->zone == Zone::Move || h->zone == Zone::Comp || h->takeBadge)
        return ui::Cursor::Arrow;
    // A locked item is not trimmed or faded.
    const model::Item* it = itemOf(view_.session(), h->item);
    return it && !it->locked ? ui::Cursor::ResizeHorizontal : ui::Cursor::Arrow;
}

bool ItemGestures::pointer(const ui::PointerEvent& e) {
    using T = ui::PointerEvent::Type;
    if (e.type == T::Cancel) {
        if (const auto dropped = std::move(tool_)) dropped->cancelled();
        if (root_) root_->requestAnimationFrame();
        return true;
    }
    if (e.type == T::Down) {
        if (e.button != 1 && e.button != 3) return false;
        if (!view_.lanesRect().contains(e.pos)) return false;
        tool_ = press(e);
        if (tool_ && root_) root_->capture(&view_);
        if (root_) root_->requestAnimationFrame();
        return true;
    }
    if (!tool_) return false;
    if (e.type == T::Move && !tool_->pointer(e)) {
        tool_.reset();
        if (root_) root_->capture(nullptr);
    }
    if (e.type == T::Up) {
        // Out of hand before its edit runs: the edit shows a new version.
        const auto done = std::move(tool_);
        if (root_) root_->capture(nullptr);
        done->release(e);
    }
    if (root_) root_->requestAnimationFrame();
    return true;
}

DragPtr ItemGestures::press(const ui::PointerEvent& e) {
    const bool mixed = std::exchange(mixed_, false);
    const auto row = view_.rowAt(e.pos.y);
    const TrackRow* at = row ? &view_.trackLayout().rows()[*row] : nullptr;
    if (at && at->lane()) return pressLane(e, *at);
    const auto h = hit(e.pos);
    if (h && e.button == 1) {
        const model::Session& s = view_.session();
        if (const auto owner = model::frozenOwner(s, h->item)) {
            select({h->item});
            if (e.clicks >= 2 && onError) onError(model::frozenError(s, *owner, "/item"));
            return nullptr;
        }
        // A take envelope drawn on the item takes the press near its line.
        if (const auto env = e.clicks < 2 ? takeEnvelopeAt(h->item, e.pos) : std::nullopt) {
            view_.selection().focusEnvelope(true);
            return pressPoints(*this, e, *env, {});
        }
        // A press elsewhere leaves the automation points. On an item selected with them it may
        // drag them too.
        if (mixed && isSelected(h->item))
            mixed_ = true;
        else
            clearPoints();
        view_.selection().focusItems();
        return pressItem(e, *h);
    }
    // A marquee: a right-drag anywhere, or a drag from empty space.
    const bool adds = mouse.behaviour("lane.drag", e.mods) == "add";
    if (!adds) clearPoints();
    view_.selection().focusEnvelope(false);
    if (e.button == 1 && e.clicks >= 2 && at && at->type == model::StripType::Channel) {
        if (auto made = newMidiItem(at->track, beatAtX(e.pos.x)); !made && onError)
            onError(made.error());
        return nullptr;
    }
    return dragMarquee(*this, e, adds, {}, h ? std::optional(h->item) : std::nullopt);
}

DragPtr ItemGestures::pressLane(const ui::PointerEvent& e, const TrackRow& lane) {
    // A lane without an envelope (a modulated parameter) has no points to
    // edit yet: the press stops there.
    if (!lane.env) return nullptr;
    const model::Id env = *lane.env;
    view_.selection().focusEnvelope(true);
    if (e.button == 3)  // a marquee; without a drag, the lane's menu
        return dragMarquee(*this, e, mouse.behaviour("lane.drag", e.mods) == "add", env, {});
    const auto ai = autoItemAt(env, e.pos);
    if (ai && ai->zone != AutoZone::Points) return dragAutoItem(*this, e, *ai);
    return pressPoints(*this, e, env, ai);
}

DragPtr ItemGestures::pressItem(const ui::PointerEvent& e, const Hit& h) {
    const model::Item& item = *itemOf(view_.session(), h.item);
    if (e.clicks >= 2) {
        const auto* take = model::activeTake(view_.session(), &item);
        if (isMidi(take) && onOpenMidi)
            onOpenMidi(h.item);
        else if (take && take->music && onOpenMusic)
            onOpenMusic(h.item);
        return nullptr;
    }
    // Ctrl below the name bar of an item with several takes: that take comes
    // out on its own (the lane under the pointer, else the heard one).
    if ((e.mods & ui::kCtrl) && item.takes.size() > 1 && e.pos.y >= h.rect.y + 15 &&
        (h.zone == Zone::Move || h.zone == Zone::Comp))
        return takeOut(*this, e, h);
    // The mouse map says what a press there does with these modifiers.
    const bool body = h.zone == Zone::Move,
               edge = h.zone == Zone::TrimLeft || h.zone == Zone::TrimRight;
    const std::string_view does = mouse.behaviour(body   ? "item.drag"
                                                  : edge ? "item.edge"
                                                         : "fade",
                                                  e.mods);
    const bool copies = body && does.starts_with("copy");
    // The press selects an unselected item, unless these modifiers make a
    // click toggle or extend the selection, or the drag copies.
    if (!isSelected(h.item) && !copies && mouse.behaviour("item.click", e.mods) == "select")
        select({h.item});
    const bool cycles = does == "cycle_shape";
    switch (h.zone) {
        case Zone::Move:
            if (!(e.mods & ui::kAlt))
                if (auto warp = dragWarp(*this, e, h)) return warp;
            if (does.starts_with("slip")) return slipTake(*this, e, h);
            return moveItems(*this, e, h, copies, does.ends_with("_free"));
        case Zone::TrimLeft:
        case Zone::TrimRight:
            return trimItems(*this, e, h, does.starts_with("stretch"), does.ends_with("_free"));
        case Zone::FadeIn:
        case Zone::FadeOut:
            return dragFade(*this, e, h, cycles);
        case Zone::Comp:
            return swipeComp(*this, e, h);
        case Zone::Seam:
            return dragSeam(*this, e, h);
        case Zone::CompFade:
            return dragCrossfade(*this, e, h, cycles);
    }
    return nullptr;
}

std::optional<json::Value> ItemGestures::runSteps(const std::string& label,
                                                  const std::vector<EditStep>& steps) {
    if (steps.empty() || !run) return std::nullopt;
    auto r = run(label, steps);
    if (r) return std::move(*r);
    if (onError) onError(r.error());
    return std::nullopt;
}

void ItemGestures::runComp(const std::string& label, json::Value args, bool alone) {
    if (!run) return;
    if (alone) args["bypass_groups"] = true;
    const auto r = run(label, {{"take.comp", std::move(args)}});
    if (!r) {
        if (onError) onError(compRefusal(r.error()));
        return;
    }
    // Its warnings say why a seam is shorter or hard, or a note is struck
    // again: a transient note, not text on the lanes.
    if (const std::string w = resultWarnings(*r); !w.empty() && onNotice) onNotice(w);
}

void ItemGestures::clickItem(model::Id id, bool badge, unsigned mods, unsigned pressMods) {
    const model::Session& s = view_.session();
    const model::Item* item = itemOf(s, id);
    if (badge && item && item->activeTake) {
        const auto& takes = item->takes;
        const auto at = std::ranges::find(takes, *item->activeTake);
        const auto next = at == takes.end() || at + 1 == takes.end()
                              ? std::size_t{0}
                              : static_cast<std::size_t>(at + 1 - takes.begin());
        // A piece of a comp, or a lone item of an edit group, switches as a
        // lane click does: take.comp (the group's members follow).
        if (const auto comp = compPieceOf(s, id))
            return runComp("Switch take", compPieceArgs(s, *comp, id, next),
                           (pressMods & ui::kAlt) != 0);
        runSteps("Switch take",
                 {{"take.activate",
                   json::Value::object({{"item", id.str()}, {"take", takes[next].str()}})}});
        return;
    }
    const std::string_view click = mouse.behaviour("item.click", mods);
    std::vector<model::Id> items = selection();
    if (click == "toggle" && isSelected(id)) {
        for (auto peer : model::linkedItems(s, id)) std::erase(items, peer);
    } else if (click == "toggle" || click == "extend") {
        if (!isSelected(id)) items.push_back(id);
    } else {
        clearPoints();
        items = {id};
    }
    select(std::move(items));
}

std::optional<model::Id> ItemGestures::takeEnvelopeAt(model::Id item, ui::Point p) const {
    const model::Session& s = view_.session();
    const model::Item* it = itemOf(s, item);
    if (!it || !it->activeTake) return std::nullopt;
    for (const auto& e : s.envelopes) {
        const model::Envelope& env = *e.value;
        if (env.target.object != *it->activeTake || !env.visible) continue;
        const auto frame = envFrame(view_, e.id, env);
        if (!frame || !frame->area.contains(p)) continue;
        // Near one of its points, or near its line at the pointer's time.
        for (const model::EnvPoint& pt : env.points) {
            const float x = view_.xAt(s.timeMap->secondsAt(frame->offsetBeats + pt.pos));
            if (std::abs(x - p.x) < 7 && std::abs(frame->y(pt.value) - p.y) < 7) return e.id;
        }
        const double beat = beatAtX(p.x) - frame->offsetBeats;
        if (std::abs(frame->y(envValueAt(env, beat, frame->scale.reference())) - p.y) < 5)
            return e.id;
    }
    return std::nullopt;
}

std::optional<ItemGestures::AutoHit> ItemGestures::autoItemAt(model::Id env, ui::Point p) const {
    const model::Session& s = view_.session();
    const auto row = view_.trackLayout().indexOfEnv(env);
    if (!row) return std::nullopt;
    const ui::Rect lane = view_.rowRect(*row);
    if (!lane.contains(p)) return std::nullopt;
    const double beat = beatAtX(p.x);
    std::optional<AutoHit> found;
    double foundStart = -1;
    for (const auto& e : s.autoItems) {
        const model::AutomationItem& ai = *e.value;
        if (ai.envelope != env) continue;
        const float x0 = view_.xAt(s.timeMap->secondsAt(ai.position)),
                    x1 = view_.xAt(s.timeMap->secondsAt(ai.position + ai.length));
        if (p.x < x0 || p.x > x1 + 3) continue;
        if (ai.position < foundStart) continue;  // a later item covers an earlier one
        foundStart = ai.position;
        AutoHit h;
        h.item = e.id;
        h.zone = p.x >= x1 - kEdge                       ? AutoZone::Length
                 : p.y < lane.y + 1 + Lanes::kAutoHeader ? AutoZone::Header
                                                         : AutoZone::Points;
        const double pass = ai.loop && ai.sourceLength > 0
                                ? std::floor(std::max(0.0, beat - ai.position) / ai.sourceLength)
                                : 0.0;
        h.passStart = ai.position + pass * ai.sourceLength;
        found = h;
    }
    return found;
}

void ItemGestures::selectPointsIn(const ui::Rect& m, PointSelection base) {
    const model::Session& s = view_.session();
    pointSel_ = std::move(base);
    std::optional<model::Id> first;
    for (model::Id id : shownEnvelopes()) {
        const model::Envelope* env = s.envelopes.find(id);
        const auto frame = env ? envFrame(view_, id, *env) : std::nullopt;
        if (!frame) continue;
        const bool onItem = env->target.object.kind == model::Kind::Take;
        std::vector<model::EnvPoint>& picked = pointSel_[id];
        // The previous selection and the new hits each form a sorted run.
        // Keep them separate while appending, even on a leftward drag.
        std::ranges::sort(picked, {}, &model::EnvPoint::pos);
        const auto kept = picked.size();
        std::vector<model::EnvPoint> room;
        for (const model::EnvPoint& pt : beatPoints(s, *env, room)) {
            const ui::Point at{view_.xAt(s.timeMap->secondsAt(frame->offsetBeats + pt.pos)),
                               frame->y(pt.value)};
            // A take envelope's points beyond its item are not drawn.
            if (onItem && (at.x < frame->area.x || at.x > frame->area.right())) continue;
            if (!m.contains(at)) continue;
            const std::span<const model::EnvPoint> hits(picked);
            if (!containsPoint(hits.first(kept), pt) && !containsPoint(hits.subspan(kept), pt))
                picked.push_back(pt);
        }
        if (picked.empty())
            pointSel_.erase(id);
        else if (!first)
            first = id;
    }
    // Pasting goes to the topmost lane it took points in.
    if (first)
        pointEnv_ = first;
    else if (pointSel_.empty())
        pointEnv_.reset();
}

void ItemGestures::finishMarquee() {
    // The keys act on the points it took (with items too: deleteAll).
    mixed_ = !selection().empty() && !pointSel_.empty();
    view_.selection().focusEnvelope(!pointSel_.empty());
}

}  // namespace supple::views

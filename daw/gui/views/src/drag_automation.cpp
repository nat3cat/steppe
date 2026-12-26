// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Drags on the automation lanes: points, and automation items.
#include <algorithm>
#include <cmath>
#include <limits>

#include "drag_tool.h"
#include "supple/ui/canvas.h"
#include "supple/ui/root.h"
#include "supple/views/envelope_lane.h"

namespace supple::views {
namespace {

constexpr double kForever = std::numeric_limits<double>::infinity();

// An automation item as it was at the press (shared, not copied: it holds the
// points). A drag on it ends when something else changes it.
struct HeldAutoItem {
    model::Id id;
    std::shared_ptr<const model::AutomationItem> before;

    bool unchanged(const ItemGestures& g) const {
        const auto* now = g.view().session().autoItems.find(id);
        if (now && now->amplitude == before->amplitude && now->baseline == before->baseline &&
            now->position == before->position && now->length == before->length &&
            now->sourceLength == before->sourceLength && now->loop == before->loop &&
            now->envelope == before->envelope && now->pool == before->pool)
            return true;
        if (now && g.onError)
            g.onError(Error("env.changed", "the automation changed while you were dragging", {},
                            "drag the item or point again"));
        return false;
    }
};

// Points in hand: the pressed envelope's, and the selected points of other
// lanes, which move along by the same time and the same share of their lane.
struct LanePoints {
    model::Id env;
    std::vector<model::EnvPoint> before;  // the model's, at the press
    EnvPointDrag drag;
};

// One env.points.set for each lane. What is in hand replaces every point: if
// another client changed them since the press, applying it would undo that
// change, so it is dropped.
void setPoints(ItemGestures& g, const std::string& label, const std::vector<LanePoints>& lanes,
               const std::optional<HeldAutoItem>& autoItem);

class DragPoints : public DragTool {
  public:
    // `passStart`: where the automation item's loop pass under the press
    // begins, in beats (0 outside an item).
    DragPoints(ItemGestures& g, const ui::PointerEvent& press, bool free,
               std::vector<LanePoints> lanes, std::optional<HeldAutoItem> autoItem,
               double passStart)
        : DragTool(g, press),
          lanes_(std::move(lanes)),
          autoItem_(std::move(autoItem)),
          passStart_(passStart) {
        free_ = free;
    }
    bool drawsPoints() const override { return true; }
    ItemGestures::DragInfo info() const override {
        return {.autoItem = autoItem_ ? std::optional(autoItem_->id) : std::nullopt};
    }

    // The drafted lines, the points that move, and one point's value.
    void paint(ui::Canvas& c) const override {
        const ui::Rect lanes = view().lanesRect();
        for (const LanePoints& lane : lanes_) {
            const auto f = frameOf(lane.env);
            if (!f) continue;
            float x0 = std::max(lanes.x, f->area.x), x1 = std::min(lanes.right(), f->area.right());
            if (autoItem_) {
                const model::AutomationItem& ai = *autoItem_->before;
                x0 = std::max(x0, view().xAtBeat(passStart_));
                x1 = std::min(x1, view().xAtBeat(std::min(passStart_ + ai.sourceLength,
                                                          ai.position + ai.length)));
            }
            curve(c, *f, lane, x0, x1);
        }
        const auto f = alone() ? frameOf(lanes_.front().env) : std::nullopt;
        if (!f) return;
        const model::EnvPoint& pt = lanes_.front().drag.current();
        c.text({view().xAtBeat(f->offsetBeats + pt.pos) + 8, f->y(pt.value) - 16, 120, 14},
               f->scale.text(pt.value), ui::Font::Mono, c.theme().type("caption"),
               c.theme().color("ink"));
    }

  protected:
    bool holds() override { return !autoItem_ || autoItem_->unchanged(g_); }

    void move(const ui::PointerEvent& e) override {
        const auto frame = frameOf(lanes_.front().env);
        if (!frame) return;
        // A mostly vertical drag keeps the points' time (snapping would move it).
        double beats = 0;
        if (movedX(e) >= 4) {
            const double from = frame->offsetBeats + lanes_.front().drag.pressed().pos;
            beats = snap(from + travel(e)) - from;
        }
        const double norm = static_cast<double>((pressPoint().y - e.pos.y) / frame->area.h);
        const double end = autoItem_ ? autoItem_->before->sourceLength : kForever;
        const bool one = alone();
        for (LanePoints& lane : lanes_)
            if (const auto f = frameOf(lane.env)) lane.drag.move(beats, norm, f->scale, end, one);
    }

    void drop(const ui::PointerEvent&) override {
        finish(alone() ? "Move envelope point" : "Move envelope points");
    }

    void click(const ui::PointerEvent&) override {
        const EnvPointDrag& pressed = lanes_.front().drag;
        if (pressed.added) return finish("Add envelope point");
        if (!autoItem_) g_.selectPoints(lanes_.front().env, {pressed.pressed()});
    }

  private:
    bool alone() const { return lanes_.size() == 1 && lanes_.front().drag.held.size() == 1; }

    void finish(const std::string& label) {
        setPoints(g_, lanes_.front().drag.added ? "Add envelope point" : label, lanes_, autoItem_);
        if (autoItem_) return;
        // The points stay selected where they went.
        ItemGestures::PointSelection selected;
        for (const LanePoints& lane : lanes_) selected[lane.env] = lane.drag.now.selected;
        g_.selectPoints(std::move(selected), lanes_.front().env);
    }

    std::optional<EnvFrame> frameOf(model::Id id) const {
        const model::Envelope* env = session().envelopes.find(id);
        auto frame = env ? envFrame(view(), id, *env) : std::nullopt;
        if (frame) frame->offsetBeats += passStart_;
        return frame;
    }

    void curve(ui::Canvas& c, const EnvFrame& f, const LanePoints& lane, float x0, float x1) const {
        const auto& map = *session().timeMap;
        const ui::Color ink = c.theme().color("focus");
        model::Envelope drawn = *session().envelopes.find(lane.env);
        drawn.points = lane.drag.now.points;
        ui::Point prev{};
        for (float x = x0; x <= x1; x += 3) {
            const double beat = map.beatAt(std::max(0.0, view().timeAt(x))) - f.offsetBeats;
            const ui::Point p{x, f.y(envValueAt(drawn, beat, 0.0))};
            if (x > x0) c.line(prev, p, ink, 2);
            prev = p;
        }
        for (const model::EnvPoint& pt : lane.drag.now.selected)
            c.fillRect({view().xAtBeat(f.offsetBeats + pt.pos) - 4, f.y(pt.value) - 4, 8, 8}, ink);
    }

    std::vector<LanePoints> lanes_;  // the pressed one first
    std::optional<HeldAutoItem> autoItem_;
    double passStart_;
};

void setPoints(ItemGestures& g, const std::string& label, const std::vector<LanePoints>& lanes,
               const std::optional<HeldAutoItem>& autoItem) {
    const model::Session& s = g.view().session();
    if (autoItem && !autoItem->unchanged(g)) return;
    const auto* ai = autoItem ? s.autoItems.find(autoItem->id) : nullptr;
    std::vector<EditStep> steps;
    for (const LanePoints& lane : lanes) {
        const auto* env = s.envelopes.find(lane.env);
        if (!env) continue;
        std::vector<model::EnvPoint> room;
        if ((ai ? ai->points : beatPoints(s, *env, room)) != lane.before) {
            if (g.onError)
                g.onError(Error("env.changed", "the automation changed while you were dragging", {},
                                "drag the point again"));
            return;
        }
        std::vector<model::EnvPoint> points = lane.drag.now.points;
        if (ai)  // back from the played values to the item's own (amplitude scales them)
            for (model::EnvPoint& pt : points)
                pt.value = ai->baseline + (pt.value - ai->baseline) / ai->amplitude;
        steps.push_back(
            {ai ? "autoitem.set" : "env.points.set",
             json::Value::object({{ai ? "item" : "env", ai ? autoItem->id.str() : lane.env.str()},
                                  {"points", pointsJson(points)}})});
    }
    g.runSteps(label, steps);
}

// An automation item by its header, or its right edge.
class DragAutoItem : public DragTool {
  public:
    DragAutoItem(ItemGestures& g, const ui::PointerEvent& press, HeldAutoItem item, bool resize,
                 bool stretch, bool free)
        : DragTool(g, press), item_(std::move(item)), resize_(resize), stretch_(stretch) {
        free_ = free;
    }
    ui::Cursor cursor() const override {
        return resize_  ? ui::Cursor::ResizeHorizontal
               : moved_ ? ui::Cursor::Move
                        : ui::Cursor::Arrow;
    }
    ItemGestures::DragInfo info() const override { return {.beats = beats_, .autoItem = item_.id}; }

    void paint(ui::Canvas& c) const override {
        const model::AutomationItem& ai = *item_.before;
        const auto row = view().trackLayout().indexOfEnv(ai.envelope);
        if (!row) return;
        const ui::Rect lane = view().rowRect(*row);
        const float x0 = view().xAtBeat(ai.position + (resize_ ? 0.0 : beats_)),
                    x1 = view().xAtBeat(ai.position + ai.length + beats_);
        const ui::Rect box{x0, lane.y + 1, std::max(2.0f, x1 - x0), lane.h - 2};
        c.fillRect(box, c.theme().color("selection").withAlpha(0.25f));
        c.strokeRect(box, c.theme().color("focus"));
    }

  protected:
    bool holds() override { return item_.unchanged(g_); }
    void move(const ui::PointerEvent& e) override {
        const model::AutomationItem& ai = *item_.before;
        const double from = ai.position + (resize_ ? ai.length : 0.0);
        const double least = resize_ ? ai.position + kMinLength : 0.0;
        beats_ = std::max(least, snap(from + travel(e))) - from;
    }
    void drop(const ui::PointerEvent&) override {
        if (std::abs(beats_) <= 1e-9 || !item_.unchanged(g_)) return;
        const model::Session& s = session();
        const model::AutomationItem& ai = *s.autoItems.find(item_.id);
        auto args = json::Value::object({{"item", item_.id.str()}});
        std::vector<EditStep> peers;
        if (!resize_) {
            args["position"] = ai.position + beats_;
        } else {
            const double length = ai.length + beats_;
            args["length"] = length;
            if (stretch_ && ai.length > 0) {
                // The shape stretches with the item: its points and the span
                // they repeat over scale, for its whole pool, whose items keep
                // their share of it.
                const double k = length / ai.length;
                args["source_length"] = ai.sourceLength * k;
                std::vector<model::EnvPoint> points = ai.points;
                for (model::EnvPoint& pt : points) pt.pos *= k;
                args["points"] = pointsJson(points);
                for (const auto& other : s.autoItems)
                    if (ai.pool > 0 && other.id != item_.id && other.value->pool == ai.pool)
                        peers.push_back(
                            {"autoitem.set",
                             json::Value::object(
                                 {{"item", other.id.str()}, {"length", other.value->length * k}})});
            }
        }
        std::vector<EditStep> steps{{"autoitem.set", std::move(args)}};
        steps.insert(steps.end(), peers.begin(), peers.end());
        g_.runSteps(!resize_   ? "Move automation item"
                    : stretch_ ? "Stretch automation item"
                               : "Resize automation item",
                    steps);
    }
    void click(const ui::PointerEvent&) override {}

  private:
    HeldAutoItem item_;
    bool resize_, stretch_;
    double beats_ = 0;
};

}  // namespace

DragPtr dragAutoItem(ItemGestures& g, const ui::PointerEvent& e, const ItemGestures::AutoHit& hit) {
    // Its shape stretches with the edge, or repeats, as the mouse map says.
    const bool resize = hit.zone == ItemGestures::AutoZone::Length;
    const std::string_view edge = resize ? g.mouse.behaviour("autoitem.edge", e.mods) : "";
    return std::make_unique<DragAutoItem>(
        g, e, HeldAutoItem{hit.item, g.view().session().autoItems.entry(hit.item)->value}, resize,
        edge.starts_with("stretch"), resize ? edge.ends_with("_free") : (e.mods & ui::kShift) != 0);
}

DragPtr pressPoints(ItemGestures& g, const ui::PointerEvent& e, model::Id envId,
                    std::optional<ItemGestures::AutoHit> hit) {
    const ArrangeView& view = g.view();
    const model::Session& s = view.session();
    const model::Envelope* env = s.envelopes.find(envId);
    auto frame = env ? envFrame(view, envId, *env) : std::nullopt;
    if (!frame) return nullptr;
    // Inside an automation item the press edits the item's points (as played,
    // in the loop pass under the pointer); elsewhere the envelope's own.
    std::vector<model::EnvPoint> room, points = beatPoints(s, *env, room), before = points;
    std::optional<HeldAutoItem> held;
    double passStart = 0, end = kForever;
    if (const auto* entry = hit ? s.autoItems.entry(hit->item) : nullptr) {
        const model::AutomationItem& ai = *entry->value;
        if (std::abs(ai.amplitude) <= 1e-9) {
            if (g.onError)
                g.onError(Error("autoitem.amplitude", "restore the amplitude before editing points",
                                {},
                                "set the automation item's amplitude magnitude above 0.000000001"));
            return nullptr;
        }
        held = {hit->item, entry->value};
        passStart = hit->passStart;
        end = ai.sourceLength;
        points = before = ai.points;
        for (model::EnvPoint& pt : points) pt.value = Lanes::autoItemValue(ai, pt.value);
    }
    frame->offsetBeats += passStart;
    const auto nearest = pointAt(points, e.pos, [&](const model::EnvPoint& pt) {
        return ui::Point{view.xAtBeat(frame->offsetBeats + pt.pos), frame->y(pt.value)};
    });
    const std::string_view press = g.mouse.behaviour("envelope", e.mods);
    const bool free = press == "edit_free";
    if (press == "toggle" && !held) {
        if (!nearest) return dragMarquee(g, e, true, envId, {});
        g.togglePoint(envId, points[*nearest]);
        return nullptr;
    }
    std::vector<LanePoints> lanes;
    if (!nearest) {  // a new point under the pointer
        const double beat = g.snappedBeatAt(e.pos.x, free) - frame->offsetBeats;
        model::EnvPoint added{.pos = std::clamp(beat, 0.0, end), .value = frame->value(e.pos.y)};
        // A switch holds until its next point, where a line would turn it halfway there.
        if (model::switchEnvelope(env->target)) added.shape = model::PointShape::Square;
        lanes.push_back({envId, std::move(before), EnvPointDrag::add(std::move(points), added)});
    } else {
        const model::EnvPoint pressed = points[*nearest];
        if (press == "delete") {
            EnvPointDrag drag = EnvPointDrag::grab(std::move(points), {pressed}, *nearest);
            drag.now = deletePoints(drag.base, drag.held);
            setPoints(g, "Delete envelope point", {{envId, std::move(before), std::move(drag)}},
                      held);
            return nullptr;
        }
        // A point outside the selection becomes it; one in it drags them all,
        // in every lane. An automation item's points are not selected.
        std::vector<model::EnvPoint> selected{pressed};
        if (!held) {
            if (!containsPoint(g.selectedPoints(envId), pressed)) g.selectPoints(envId, {pressed});
            selected = g.selectedPoints(envId);
        }
        lanes.push_back({envId, std::move(before),
                         EnvPointDrag::grab(std::move(points), std::move(selected), *nearest)});
        if (!held)
            for (model::Id other : g.pointEnvelopes())
                if (const model::Envelope* en =
                        other == envId ? nullptr : s.envelopes.find(other)) {
                    const auto& now = beatPoints(s, *en, room);
                    lanes.push_back({other, now, EnvPointDrag::grab(now, g.selectedPoints(other))});
                }
    }
    return std::make_unique<DragPoints>(g, e, free, std::move(lanes), std::move(held), passStart);
}

}  // namespace supple::views

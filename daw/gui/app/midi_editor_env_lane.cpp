// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The MIDI editor's clip-time envelope lanes (EnvLane). Declared in midi_editor_internal.h.
#include "midi_editor_internal.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "supple/views/envelope_lane.h"

namespace supple::gui::midi_editor_detail {

EnvLane::EnvLane(RollState& s, MidiEditor& editor, ui::Node*& roll, const std::string& key)
    : Node(key), s_(s), editor_(editor), roll_(roll), key_(key) {
    for (const RollEnvLane& l : s_.envLanes)
        if (l.key() == key_) env_ = l.env;
    interactive = true;
    layout.height = ui::SizeRule::fixed(kHeight);
}

ui::Rect EnvLane::area() const {
    const ui::Rect b = bounds();
    return {b.x + kKeysWidth, b.y + kTitle, std::max(0.0f, b.w - kKeysWidth),
            std::max(1.0f, b.h - kTitle - 4)};
}

ui::Rect EnvLane::hideRect() const {
    const ui::Rect b = bounds();
    return {b.x + 4, b.y + 4, kKeysWidth - 8, 14};
}

const RollEnvLane* EnvLane::lane() const {
    for (const RollEnvLane& l : s_.envLanes)
        if (l.key() == key_) return &l;
    return nullptr;
}

void EnvLane::paint(ui::Canvas& c) {
    const ui::Theme& t = c.theme();
    const ui::Rect b = bounds();
    s_.lanesBanded.erase(key_);
    s_.lanesLive.erase(key_);
    paintLane(c, b, s_, {});
    c.fillRect({b.x + kKeysWidth, b.y + 1, b.w - kKeysWidth, kTitle + 2}, t.color("panel"));
    const RollEnvLane* l = lane();
    if (!l) return;
    const auto hide = hideRect();
    ui::drawIcon(c, ui::Icon::Close, {hide.x, hide.y, 16, hide.h}, t.color("ink-quiet"), 13);
    c.text({hide.x + 17, hide.y, hide.w - 17, hide.h}, "Hide", ui::Font::Ui, t.type("caption"),
           t.color("ink-quiet"));
    const ui::Rect a = area();
    ui::drawIcon(c, ui::Icon::Automation, {a.x + 4, b.y + 2, 16, kTitle}, t.color("accent"), 14);
    c.text({a.x + 26, b.y + 2, std::max(0.f, a.w - 30), kTitle}, l->title, ui::Font::UiBold,
           t.type("caption"), t.color("ink"));
    const Geometry g = geometry();
    model::Envelope env = l->envelope;
    if (points_) env.points = points_->now.points;
    auto yOf = [&](double value) { return place(*l, {.value = value}).y; };
    c.save();
    c.clip(a);
    c.fillRect({a.x, yOf(l->scale.reference()), a.w, 1}, t.color("rule").withAlpha(0.5f));
    const ui::Color ink = t.color("accent").withAlpha(env.active || l->modOnly ? 1.0f : 0.4f);
    const float end = g.xOf(s_.itemLength);
    // Modulation (ADR-0096 M5): the band the enabled routes can add around
    // the base, faint signal-cv under the curve, and the live value at
    // the playhead, as on the timeline's lanes (gui.md §4.3).
    auto baseAt = [&](float x) {
        return l->modOnly ? l->fallback
                          : views::envValueAt(env, std::clamp(g.beatOf(x), 0.0, s_.itemLength),
                                              l->fallback);
    };
    const model::Session& head = editor_.head();
    if (const auto band =
            views::modulationBand(head, l->target, l->scale, editor_.unipolarSource())) {
        const ui::Color cv = t.color("signal-cv").withAlpha(0.35f);
        s_.lanesBanded.insert(key_);
        for (float x = a.x; x < a.right(); x += 3) {
            const double base = baseAt(x);
            const float top = yOf(views::modulatedValue(l->scale, base, band->high)),
                        bottom = yOf(views::modulatedValue(l->scale, base, band->low));
            c.fillRect({x, top, std::min(3.0f, a.right() - x), std::max(1.0f, bottom - top)}, cv);
        }
        const float px = g.xOf(s_.playheadBeat - s_.itemPosition);
        const auto live = editor_.liveOffsets()
                              ? views::liveOffset(head, l->target, *editor_.liveOffsets())
                              : std::nullopt;
        if (live && s_.playheadBeat >= 0 && px >= a.x && px < a.right()) {
            const double base = baseAt(px);
            const float from = yOf(base), to = yOf(views::modulatedValue(l->scale, base, *live));
            const ui::Color bright = t.color("signal-cv");
            c.fillRect({px - 1, std::min(from, to), 2, std::max(1.0f, std::abs(to - from))},
                       bright);
            c.fillRect({px - 2.5f, to - 2.5f, 5, 5}, bright);
            s_.lanesLive.insert(key_);
        }
    }
    if (l->modOnly) {
        // No envelope: the parameter's own value, a line in the curve's
        // colour, dimmed past the clip as the curve is.
        c.fillRect({a.x, yOf(l->fallback), a.w, 1}, ink);
        if (const float start = g.xOf(0); start > a.x)
            c.fillRect({a.x, a.y, std::min(start, a.right()) - a.x, a.h},
                       t.color("ground").withAlpha(0.6f));
        if (end < a.right())
            c.fillRect({std::max(end, a.x), a.y, a.right() - std::max(end, a.x), a.h},
                       t.color("ground").withAlpha(0.6f));
        c.restore();
        return;
    }
    // The curve to the clip's end, then its value there held, dashed.
    float px = a.x;
    float py = yOf(views::envValueAt(env, std::max(0.0, g.beatOf(px)), l->fallback));
    for (float x = a.x + 2; x <= std::min(a.right(), end) + 2; x += 2) {
        const float cx = std::min(x, end);
        const float y = yOf(views::envValueAt(env, std::max(0.0, g.beatOf(cx)), l->fallback));
        c.line({px, py}, {cx, y}, ink, 1.5f);
        px = cx;
        py = y;
        if (cx >= end) break;
    }
    if (end < a.right()) {
        const float y = yOf(views::envValueAt(env, s_.itemLength, l->fallback));
        for (float x = std::max(end, a.x); x < a.right(); x += 7)
            c.line({x, y}, {std::min(x + 4, a.right()), y}, ink.withAlpha(0.45f), 1.2f);
    }
    const auto holds = [](const auto& points, const model::EnvPoint& pt) {
        return std::ranges::any_of(points, [&](auto& p) { return views::samePoint(p, pt); });
    };
    for (const model::EnvPoint& pt : env.points) {
        const auto [x, y] = place(*l, pt);
        const bool held = points_ && views::samePoint(points_->current(), pt);
        const bool active = points_ ? holds(points_->now.selected, pt) : s_.envSelected(env_, pt);
        const float radius = active ? 4.3f : 3.1f;
        c.fillCircle({x, y}, radius + 1, t.color("lane"));
        c.fillCircle({x, y}, radius, active ? t.color("focus") : ink);
        if (!active) c.fillCircle({x, y}, 1.5f, t.color("lane"));
        if (held)
            c.text({x + 6, y - 14, 120, 12}, l->scale.text(pt.value), ui::Font::Ui,
                   t.type("caption"), t.color("ink"));
    }
    if (marquee_ && moved_) {
        const ui::Rect m = markRect(*marquee_);
        c.fillRect(m, t.color("focus").withAlpha(0.15f));
        c.strokeRect(m, t.color("focus"), 1);
    }
    // Before the clip's start and past its end: not played (as the roll).
    if (const float start = g.xOf(0); start > a.x)
        c.fillRect({a.x, a.y, std::min(start, a.right()) - a.x, a.h},
                   t.color("ground").withAlpha(0.6f));
    if (end < a.right())
        c.fillRect({std::max(end, a.x), a.y, a.right() - std::max(end, a.x), a.h},
                   t.color("ground").withAlpha(0.6f));
    c.restore();
}

Geometry EnvLane::geometry() const { return {s_, roll_ ? roll_->bounds() : area()}; }

ui::Point EnvLane::place(const RollEnvLane& lane, const model::EnvPoint& point) const {
    const ui::Rect a = area();
    const auto norm = static_cast<float>(std::clamp(lane.scale.toNorm(point.value), 0.0, 1.0));
    return {geometry().xOf(point.pos), a.bottom() - norm * a.h};
}

double EnvLane::valueAt(const RollEnvLane& lane, float y) const {
    const ui::Rect a = area();
    return lane.scale.fromNorm(static_cast<double>(std::clamp((a.bottom() - y) / a.h, 0.0f, 1.0f)));
}

double EnvLane::beatAt(float x) const {
    return std::clamp(s_.snapBeat(geometry().beatOf(x)), 0.0, s_.itemLength);
}

bool EnvLane::onPointer(const ui::PointerEvent& e) {
    using T = ui::PointerEvent::Type;
    if (e.type == T::Cancel) {
        marquee_.reset();
        points_.reset();
        invalidate();
        return true;
    }
    const RollEnvLane* l = lane();
    if (!l) return false;
    if (e.type == T::Down) {
        if (e.button == 1 && hideRect().contains(e.pos)) {
            (void)editor_.showEnvelope(l->target, false);
            return true;
        }
        if (l->modOnly) return false;           // no envelope: no points to press
        if (e.pos.x >= area().x) press(*l, e);  // the header takes a press and does nothing
        return true;
    }
    if (!marquee_ && !points_) return false;
    if (e.type == T::Move) drag(*l, e);
    if (e.type == T::Up) release(*l, e);
    return true;
}

// As on the timeline's lanes: a click selects a point (Ctrl adds or takes one
// out, Alt deletes it) or puts one on empty space, a drag moves the selected
// ones; a right-drag, or a Ctrl-drag from empty space, is a marquee.
void EnvLane::press(const RollEnvLane& at, const ui::PointerEvent& e) {
    if (!s_.selected.empty()) {  // a lane's press leaves the notes
        s_.selected.clear();
        editor_.repaint();
    }
    s_.envLastLane = env_;
    if (e.button != 1 && e.button != 3) return;
    auto hit = [&](const RollEnvLane& l) {
        return views::pointAt(l.envelope.points, e.pos, [&](auto& pt) { return place(l, pt); });
    };
    const bool ctrl = e.mods & ui::kCtrl;
    pressBeat_ = geometry().beatOf(e.pos.x);
    pressY_ = e.pos.y - bounds().y;
    moved_ = false;
    if (e.button == 3 || (ctrl && !hit(at))) {
        marquee_ = {e.pos, e.pos, e.button, e.button == 1 || (e.mods & (ui::kShift | ui::kCtrl))};
    } else if (ctrl) {
        if (s_.envSelLane != env_) s_.envSel.clear();
        s_.envSelLane = env_;
        views::togglePoint(s_.envSel, at.envelope.points[*hit(at)]);
        editor_.repaintLanes();
        return;
    } else {
        version_ = editor_.beginGesture();
        const RollEnvLane* l = lane();  // the gesture starts from the session as it is
        if (!l) return;
        const std::vector<model::EnvPoint>& points = l->envelope.points;
        const auto pressed = hit(*l);
        if (e.mods & ui::kAlt) {
            if (pressed)
                (void)editor_.setEnvPoints(
                    env_, views::deletePoints(points, {points[*pressed]}).points, version_);
            return;
        }
        if (pressed) {
            if (!s_.envSelected(env_, points[*pressed])) s_.envSel = {points[*pressed]};
            points_ = views::EnvPointDrag::grab(points, s_.envSel, *pressed);
        } else {
            points_ = views::EnvPointDrag::add(
                points, {.pos = beatAt(e.pos.x), .value = valueAt(*l, e.pos.y)});
            s_.envSel = points_->held;
        }
        s_.envSelLane = env_;
        editor_.repaintLanes();
    }
    if (ui::Root* r = root()) {
        r->capture(this);
        if (roll_) r->focus(roll_);  // the editor's keys: Delete takes the points
    }
}

void EnvLane::drag(const RollEnvLane& l, const ui::PointerEvent& e) {
    const Geometry g = geometry();
    const float dx = e.pos.x - g.xOf(pressBeat_), dy = e.pos.y - bounds().y - pressY_;
    moved_ = moved_ || std::abs(dx) > 3 || std::abs(dy) > 3;
    if (marquee_) marquee_->to = e.pos;
    invalidate();
    if (!points_ || !moved_) return;
    // On the grid unless Shift; a mostly vertical drag keeps the time.
    const double from = points_->pressed().pos;
    double to = from;
    if (std::abs(dx) >= 4) {
        to += g.beatOf(e.pos.x) - pressBeat_;
        if (!(e.mods & ui::kShift)) to = s_.snapBeat(to);
    }
    points_->move(to - from, static_cast<double>(-dy / area().h), l.scale, s_.itemLength,
                  points_->held.size() == 1);
}

void EnvLane::release(const RollEnvLane& l, const ui::PointerEvent& e) {
    if (ui::Root* r = root()) r->capture(nullptr);
    invalidate();
    if (const auto mark = std::exchange(marquee_, std::nullopt)) {
        if (moved_) {
            // The lane's points inside it become the selection, or join it.
            if (!mark->adds || s_.envSelLane != env_) s_.envSel.clear();
            s_.envSelLane = env_;
            for (const model::EnvPoint& pt : l.envelope.points)
                if (markRect(*mark).contains(place(l, pt)) && !s_.envSelected(env_, pt))
                    views::insertPoint(s_.envSel, pt);
            editor_.repaintLanes();
        } else if (mark->button == 3) {
            editor_.openEnvLaneMenu(env_, e.pos, beatAt(mark->from.x), valueAt(l, mark->from.y));
        }
        return;
    }
    const auto done = std::exchange(points_, std::nullopt);
    if (moved_ || done->added) {
        s_.envSel = done->now.selected;  // the selection follows its points
        (void)editor_.setEnvPoints(env_, done->now.points, version_);
    } else {
        s_.envSel = {done->pressed()};  // a click on one of several selects it alone
    }
}

ui::Rect EnvLane::markRect(const Marquee& mark) const {
    const ui::Rect a = area();
    const float x0 = std::clamp(std::min(mark.from.x, mark.to.x), a.x, a.right());
    const float x1 = std::clamp(std::max(mark.from.x, mark.to.x), a.x, a.right());
    const float y0 = std::clamp(std::min(mark.from.y, mark.to.y), a.y, a.bottom());
    const float y1 = std::clamp(std::max(mark.from.y, mark.to.y), a.y, a.bottom());
    return {x0, y0, x1 - x0, y1 - y0};
}

}  // namespace supple::gui::midi_editor_detail

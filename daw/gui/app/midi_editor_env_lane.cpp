// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The MIDI editor's clip-time envelope lanes (EnvLane). Declared in midi_editor_internal.h.
#include "midi_editor_internal.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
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
    const Geometry g{s_, roll_ ? roll_->bounds() : a};
    // The points as dragged (in the press's order, as moving_ names
    // them), and the curve through them in position order.
    model::Envelope env = l->envelope;
    if (dragging_) env.points = draft_;
    model::Envelope curve = env;
    std::stable_sort(
        curve.points.begin(), curve.points.end(),
        [](const model::EnvPoint& x, const model::EnvPoint& y) { return x.pos < y.pos; });
    auto yOf = [&](double value) {
        return a.bottom() - static_cast<float>(std::clamp(l->scale.toNorm(value), 0.0, 1.0)) * a.h;
    };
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
                          : views::envValueAt(curve, std::clamp(g.beatOf(x), 0.0, s_.itemLength),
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
    float py = yOf(views::envValueAt(curve, std::max(0.0, g.beatOf(px)), l->fallback));
    for (float x = a.x + 2; x <= std::min(a.right(), end) + 2; x += 2) {
        const float cx = std::min(x, end);
        const float y = yOf(views::envValueAt(curve, std::max(0.0, g.beatOf(cx)), l->fallback));
        c.line({px, py}, {cx, y}, ink, 1.5f);
        px = cx;
        py = y;
        if (cx >= end) break;
    }
    if (end < a.right()) {
        const float y = yOf(views::envValueAt(curve, s_.itemLength, l->fallback));
        for (float x = std::max(end, a.x); x < a.right(); x += 7)
            c.line({x, y}, {std::min(x + 4, a.right()), y}, ink.withAlpha(0.45f), 1.2f);
    }
    for (std::size_t i = 0; i < env.points.size(); ++i) {
        const model::EnvPoint& pt = env.points[i];
        const float x = g.xOf(pt.pos), y = yOf(pt.value);
        const bool held = dragging_ && i == index_;
        const bool picked = dragging_ ? moving_.contains(i) : s_.envSelected(env_, pt);
        const bool active = held || picked;
        const float radius = active ? 4.3f : 3.1f;
        c.fillCircle({x, y}, radius + 1, t.color("lane"));
        c.fillCircle({x, y}, radius, active ? t.color("focus") : ink);
        if (!active) c.fillCircle({x, y}, 1.5f, t.color("lane"));
        if (held)
            c.text({x + 6, y - 14, 120, 12}, l->scale.text(pt.value), ui::Font::Ui,
                   t.type("caption"), t.color("ink"));
    }
    // A marquee being drawn.
    if (marking_ && marked_) {
        const ui::Rect m = markRect();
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

bool EnvLane::onPointer(const ui::PointerEvent& e) {
    using T = ui::PointerEvent::Type;
    const RollEnvLane* l = lane();
    if (e.type == T::Cancel) {
        dragging_ = marking_ = false;
        invalidate();
        return true;
    }
    if (!l) return false;
    const ui::Rect a = area();
    const Geometry g{s_, roll_ ? roll_->bounds() : a};
    auto valueAt = [&](float y) {
        return l->scale.fromNorm(
            static_cast<double>(std::clamp((a.bottom() - y) / a.h, 0.0f, 1.0f)));
    };
    auto beatAt = [&](float x) { return std::clamp(s_.snapBeat(g.beatOf(x)), 0.0, s_.itemLength); };
    auto hit = [&](ui::Point p) -> std::optional<std::size_t> {
        const auto& pts = l->envelope.points;
        for (std::size_t i = 0; i < pts.size(); ++i) {
            const float x = g.xOf(pts[i].pos);
            const float y =
                a.bottom() -
                static_cast<float>(std::clamp(l->scale.toNorm(pts[i].value), 0.0, 1.0)) * a.h;
            if (std::abs(p.x - x) <= 5 && std::abs(p.y - y) <= 5) return i;
        }
        return std::nullopt;
    };
    if (e.type == T::Down && e.button == 1 && hideRect().contains(e.pos)) {
        (void)editor_.showEnvelope(l->target, false);
        return true;
    }
    if (l->modOnly) return false;  // no envelope: no points to press (gui.md §4.3)
    if (e.type == T::Down && e.pos.x < a.x) return true;  // the header
    if (e.type == T::Down) {
        if (!s_.selected.empty()) {  // a lane's press leaves the notes
            s_.selected.clear();
            editor_.repaint();
        }
        s_.envLastLane = env_;
    }
    // A marquee, as on the timeline's lanes: a right-drag (Shift or Ctrl
    // adds to the selection), or a Ctrl-drag from empty space (adds). A
    // right-click without a drag opens the lane's menu.
    if (e.type == T::Down &&
        (e.button == 3 || (e.button == 1 && (e.mods & ui::kCtrl) && !hit(e.pos)))) {
        marking_ = true;
        marked_ = false;
        markButton_ = e.button;
        markAdd_ = e.button == 1 || (e.mods & (ui::kShift | ui::kCtrl));
        markFrom_ = markTo_ = e.pos;
        if (ui::Root* r = root()) {
            r->capture(this);
            if (roll_) r->focus(roll_);
        }
        return true;
    }
    if (e.type == T::Move && marking_) {
        markTo_ = e.pos;
        marked_ = marked_ || std::abs(markTo_.x - markFrom_.x) > 3 ||
                  std::abs(markTo_.y - markFrom_.y) > 3;
        invalidate();
        return true;
    }
    if (e.type == T::Up && marking_) {
        if (ui::Root* r = root()) r->capture(nullptr);
        marking_ = false;
        if (marked_) {
            // The lane's points inside it become the selection, or join it.
            const ui::Rect m = markRect();
            if (!markAdd_ || s_.envSelLane != env_) s_.envSel.clear();
            s_.envSelLane = env_;
            for (const model::EnvPoint& pt : l->envelope.points) {
                const float x = g.xOf(pt.pos);
                const float y =
                    a.bottom() -
                    static_cast<float>(std::clamp(l->scale.toNorm(pt.value), 0.0, 1.0)) * a.h;
                if (m.contains({x, y}) && !s_.envSelected(env_, pt))
                    s_.envSel.push_back({pt.pos, pt.value});
            }
            editor_.repaintLanes();
        } else if (markButton_ == 3) {
            editor_.openEnvLaneMenu(env_, e.pos, beatAt(markFrom_.x), valueAt(markFrom_.y));
        }
        invalidate();
        return true;
    }
    // Alt+click deletes the point under it.
    if (e.type == T::Down && e.button == 1 && (e.mods & ui::kAlt)) {
        if (const auto i = hit(e.pos)) {
            const std::uint64_t version = editor_.beginGesture();
            std::vector<model::EnvPoint> pts = l->envelope.points;
            pts.erase(pts.begin() + static_cast<std::ptrdiff_t>(*i));
            (void)editor_.setEnvPoints(env_, pts, version);
        }
        return true;
    }
    // Ctrl+click adds a point to the selection or takes it out.
    if (e.type == T::Down && e.button == 1 && (e.mods & ui::kCtrl)) {
        if (const auto i = hit(e.pos)) {
            const model::EnvPoint& pt = l->envelope.points[*i];
            if (s_.envSelLane != env_) s_.envSel.clear();
            s_.envSelLane = env_;
            if (s_.envSelected(env_, pt))
                std::erase_if(s_.envSel, [&](const auto& sel) {
                    return std::abs(sel.first - pt.pos) < 1e-9 &&
                           std::abs(sel.second - pt.value) < 1e-9;
                });
            else
                s_.envSel.push_back({pt.pos, pt.value});
            invalidate();
        }
        return true;
    }
    if (e.type == T::Down && e.button == 1) {
        version_ = editor_.beginGesture();
        l = lane();  // the gesture starts from the session as it is
        if (!l) return true;
        draft_ = original_ = l->envelope.points;
        moving_.clear();
        if (const auto i = hit(e.pos)) {
            // A point: the selection moves with it (it alone when it was
            // not selected).
            if (!s_.envSelected(env_, original_[*i])) {
                s_.envSelLane = env_;
                s_.envSel = {{original_[*i].pos, original_[*i].value}};
            }
            for (std::size_t k = 0; k < original_.size(); ++k)
                if (s_.envSelected(env_, original_[k])) moving_.insert(k);
            index_ = *i;
            grab_ = {e.pos.x - g.xOf(original_[*i].pos), 0};
            moved_ = false;
        } else {
            // Empty space: a new point there, selected, in hand.
            model::EnvPoint pt;
            pt.pos = beatAt(e.pos.x);
            pt.value = valueAt(e.pos.y);
            const auto at = std::upper_bound(
                original_.begin(), original_.end(), pt.pos,
                [](double beat, const model::EnvPoint& p) { return beat < p.pos; });
            index_ = static_cast<std::size_t>(at - original_.begin());
            original_.insert(at, pt);
            draft_ = original_;
            moving_ = {index_};
            s_.envSelLane = env_;
            s_.envSel = {{pt.pos, pt.value}};
            grab_ = {};
            moved_ = true;  // a new point is an edit already
        }
        dragging_ = true;
        if (ui::Root* r = root()) {
            r->capture(this);
            if (roll_) r->focus(roll_);  // the editor's keys: Delete takes the points
        }
        invalidate();
        return true;
    }
    if (e.type == T::Move && dragging_) {
        // Every selected point moves by the anchor's time (on the grid
        // unless Shift) and the same share of the lane's height.
        const model::EnvPoint& anchor = original_[index_];
        const double to = (e.mods & ui::kShift)
                              ? std::clamp(g.beatOf(e.pos.x - grab_.x), 0.0, s_.itemLength)
                              : beatAt(e.pos.x - grab_.x);
        double dt = to - anchor.pos;
        for (std::size_t k : moving_)
            dt = std::clamp(dt, -original_[k].pos, s_.itemLength - original_[k].pos);
        const double dn = l->scale.toNorm(valueAt(e.pos.y)) - l->scale.toNorm(anchor.value);
        draft_ = original_;
        for (std::size_t k : moving_) {
            draft_[k].pos = original_[k].pos + dt;
            draft_[k].value =
                l->scale.fromNorm(std::clamp(l->scale.toNorm(original_[k].value) + dn, 0.0, 1.0));
        }
        moved_ = true;
        invalidate();
        return true;
    }
    if (e.type == T::Up && dragging_) {
        if (ui::Root* r = root()) r->capture(nullptr);
        dragging_ = false;
        if (moved_) {
            // The selection follows its points; the order is by position.
            s_.envSel.clear();
            for (std::size_t k : moving_) s_.envSel.push_back({draft_[k].pos, draft_[k].value});
            std::stable_sort(
                draft_.begin(), draft_.end(),
                [](const model::EnvPoint& x, const model::EnvPoint& y) { return x.pos < y.pos; });
            (void)editor_.setEnvPoints(env_, draft_, version_);
        } else if (moving_.size() > 1) {
            // A click on one of several selected points selects it alone.
            s_.envSel = {{original_[index_].pos, original_[index_].value}};
        }
        moving_.clear();
        invalidate();
        return true;
    }
    return false;
}

ui::Rect EnvLane::markRect() const {
    const ui::Rect a = area();
    const float x0 = std::clamp(std::min(markFrom_.x, markTo_.x), a.x, a.right());
    const float x1 = std::clamp(std::max(markFrom_.x, markTo_.x), a.x, a.right());
    const float y0 = std::clamp(std::min(markFrom_.y, markTo_.y), a.y, a.bottom());
    const float y1 = std::clamp(std::max(markFrom_.y, markTo_.y), a.y, a.bottom());
    return {x0, y0, x1 - x0, y1 - y0};
}

}  // namespace supple::gui::midi_editor_detail

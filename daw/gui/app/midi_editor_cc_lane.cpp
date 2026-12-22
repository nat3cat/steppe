// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The MIDI editor's CC lane (CcLane). Declared in midi_editor_internal.h.
#include "midi_editor_internal.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace supple::gui::midi_editor_detail {

namespace {
constexpr double kFreePerBeat = 960;  // a free stroke's places in a beat
}

CcLane::CcLane(RollState& s, MidiEditor& editor, ui::Node*& roll)
    : Node("midi.cc"), s_(s), editor_(editor), roll_(roll) {
    interactive = true;
    layout.height = ui::SizeRule::fixed(52);
}

ui::Rect CcLane::area() const {
    const ui::Rect b = bounds();
    return {b.x + kKeysWidth, b.y + 4, std::max(0.0f, b.w - kKeysWidth), b.h - 8};
}

Stroke::Place CcLane::placeAt(float x) const {
    const double beat = Geometry{s_, roll_ ? roll_->bounds() : area()}.beatOf(x);
    const RollState::CcStroke& c = *s_.ccStroke;
    if (!c.snapped)
        return static_cast<Stroke::Place>(std::llround(std::max(0.0, beat) * kFreePerBeat));
    const auto line = [&](double at) {  // the grid line at or before it
        return static_cast<Stroke::Place>(std::floor((s_.itemPosition + at) / c.step + 1e-9));
    };
    return std::max(line(0), line(beat));
}

double CcLane::beatOf(Stroke::Place at) const {
    const RollState::CcStroke& c = *s_.ccStroke;
    return std::max(0.0, c.snapped ? static_cast<double>(at) * c.step - s_.itemPosition
                                   : static_cast<double>(at) / kFreePerBeat);
}

std::pair<double, double> CcLane::span() const {
    const RollState::CcStroke& c = *s_.ccStroke;
    return {beatOf(c.stroke.first()),
            c.snapped ? beatOf(c.stroke.last() + 1) : beatOf(c.stroke.last()) + c.step};
}

void CcLane::paint(ui::Canvas& c) {
    const ui::Theme& t = c.theme();
    const ui::Rect b = bounds();
    paintLane(c, b, s_, "CC " + std::to_string(s_.ccNumber));
    const ui::Rect a = area();
    const Geometry g{s_, roll_ ? roll_->bounds() : a};
    auto yOf = [&](int v) { return a.bottom() - a.h * static_cast<float>(v) / 127.0f; };
    // Committed points outside the stroke's span, its own inside it.
    const auto& stroke = s_.ccStroke;
    const auto [from, to] = stroke ? span() : std::pair{0.0, 0.0};
    std::vector<CcPoint> shown;
    for (const CcPoint& p : s_.cc)
        if (!stroke || p.beat < from || p.beat >= to) shown.push_back(p);
    if (stroke && !stroke->erasing)
        for (const auto& [at, value] : stroke->stroke.points())
            shown.push_back({beatOf(at), value});
    std::sort(shown.begin(), shown.end(),
              [](const CcPoint& x, const CcPoint& y) { return x.beat < y.beat; });
    c.save();
    c.clip(a);
    for (std::size_t i = 0; i < shown.size(); ++i) {
        const float x0 = g.xOf(shown[i].beat);
        const float x1 = i + 1 < shown.size() ? g.xOf(shown[i + 1].beat) : a.right();
        const float y = yOf(shown[i].value);
        c.fillRect({x0, y, std::max(1.0f, x1 - x0), a.bottom() - y},
                   t.color("accent").withAlpha(0.25f));
        c.fillRect({x0, y - 1, std::max(1.0f, x1 - x0), 2}, t.color("accent"));
        c.fillCircle({x0, y}, 3.4f, t.color("lane"));
        c.strokeCircle({x0, y}, 2.75f, t.color("accent"), 1.6f);
    }
    if (stroke && stroke->erasing)
        c.fillRect({g.xOf(from), a.y, g.xOf(to) - g.xOf(from), a.h},
                   t.color("meter-clip").withAlpha(0.2f));
    c.restore();
    Geometry{s_, a}.paintPassage(c);
}

bool CcLane::onPointer(const ui::PointerEvent& e) {
    using T = ui::PointerEvent::Type;
    if (e.type == T::Cancel) {
        s_.cancelGesture();
        if (root()) root()->requestAnimationFrame();
        return true;
    }
    const ui::Rect a = area();
    const auto valueAt = [&](float y) {
        return std::clamp(static_cast<int>(std::lround((a.bottom() - y) / a.h * 127.0f)), 0, 127);
    };
    if (e.type == T::Down) {
        s_.gestureVersion = editor_.beginGesture();
        if (e.button != 1 && e.button != 3) return false;
        s_.ccStroke = RollState::CcStroke{.stroke = {0, 0},
                                          .erasing = e.button == 3 || (e.mods & ui::kAlt),
                                          .snapped = s_.snap,
                                          .step = s_.grid > 0 ? s_.grid : 0.25};
        s_.ccStroke->stroke = {placeAt(e.pos.x), valueAt(e.pos.y)};
        if (ui::Root* r = root()) r->capture(this);
        invalidate();
        return true;
    }
    if (!s_.ccStroke) return false;
    if (e.type == T::Move) {
        Stroke& stroke = s_.ccStroke->stroke;
        const Stroke::Place at = placeAt(e.pos.x);
        const Stroke::Place free = std::max<Stroke::Place>(20, std::abs(at - stroke.at()) / 2048);
        stroke.to(at, valueAt(e.pos.y), s_.ccStroke->snapped ? 1 : free);
        invalidate();
        return true;
    }
    if (e.type == T::Up) {
        if (ui::Root* r = root()) r->capture(nullptr);
        commit();
        invalidate();
        return true;
    }
    return false;
}

void CcLane::commit() {
    const auto [from, to] = span();
    json::Value ops = json::Value::array();
    ops.push_back(json::Value::object({{"op", "cc.clear"},
                                       {"number", s_.ccNumber},
                                       {"channel", 1},
                                       {"from", from - s_.frameShift},
                                       {"to", to - s_.frameShift}}));
    if (!s_.ccStroke->erasing) {
        json::Value points = json::Value::array();
        for (const auto& [at, value] : s_.ccStroke->stroke.points())
            points.push_back(
                json::Value::object({{"beat", beatOf(at) - s_.frameShift}, {"value", value}}));
        ops.push_back(json::Value::object(
            {{"op", "cc.set"}, {"number", s_.ccNumber}, {"points", std::move(points)}}));
    }
    s_.ccStroke.reset();
    (void)editor_.edit(std::move(ops), s_.gestureVersion);
}

}  // namespace supple::gui::midi_editor_detail

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The MIDI editor's CC lane (CcLane). Declared in midi_editor_internal.h.
#include "midi_editor_internal.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace supple::gui::midi_editor_detail {

CcLane::CcLane(RollState& s, MidiEditor& editor, ui::Node*& roll)
    : Node("midi.cc"), s_(s), editor_(editor), roll_(roll) {
    interactive = true;
    layout.height = ui::SizeRule::fixed(52);
}

ui::Rect CcLane::area() const {
    const ui::Rect b = bounds();
    return {b.x + kKeysWidth, b.y + 4, std::max(0.0f, b.w - kKeysWidth), b.h - 8};
}

void CcLane::paint(ui::Canvas& c) {
    const ui::Theme& t = c.theme();
    const ui::Rect b = bounds();
    c.fillRect(b, t.color("panel"));
    c.fillRect({b.x, b.y, b.w, 1}, t.color("rule"));
    c.text({b.x + 4, b.y, kKeysWidth - 6, b.h}, "CC " + std::to_string(s_.ccNumber), ui::Font::Ui,
           t.type("caption"), t.color("ink-quiet"));
    const ui::Rect a = area();
    const Geometry g{s_, roll_ ? roll_->bounds() : a};
    auto yOf = [&](int v) { return a.bottom() - a.h * static_cast<float>(v) / 127.0f; };
    // Committed points outside the drag's span, the draft inside it.
    const bool dragging = !s_.ccDraft.empty() || s_.ccErasing;
    std::vector<CcPoint> shown;
    for (const CcPoint& p : s_.cc)
        if (!dragging || p.beat < s_.ccFrom || p.beat >= s_.ccTo) shown.push_back(p);
    if (!s_.ccErasing) shown.insert(shown.end(), s_.ccDraft.begin(), s_.ccDraft.end());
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
        c.fillRound({x0 - 2, y - 3, 5, 5}, 2, t.color("focus"));
    }
    if (s_.ccErasing)
        c.fillRect({g.xOf(s_.ccFrom), a.y, g.xOf(s_.ccTo) - g.xOf(s_.ccFrom), a.h},
                   t.color("meter-clip").withAlpha(0.2f));
    c.restore();
}

bool CcLane::onPointer(const ui::PointerEvent& e) {
    using T = ui::PointerEvent::Type;
    if (e.type == T::Cancel) {
        s_.cancelGesture();
        if (root()) root()->requestAnimationFrame();
        return true;
    }
    if (e.type == T::Down) s_.gestureVersion = editor_.beginGesture();
    const ui::Rect a = area();
    const Geometry g{s_, roll_ ? roll_->bounds() : a};
    auto valueAt = [&](float y) {
        return std::clamp(static_cast<int>(std::lround((a.bottom() - y) / a.h * 127.0f)), 0, 127);
    };
    const double step = s_.grid > 0 ? s_.grid : 0.25;
    auto stepBeat = [&](float x) {  // the grid step under the pointer
        const double beat = g.beatOf(x);
        if (!s_.snap) return beat;
        return std::floor((s_.itemPosition + beat) / step + 1e-9) * step - s_.itemPosition;
    };
    const bool drawing = !s_.ccDraft.empty() || s_.ccErasing;
    if (e.type == T::Down && (e.button == 1 || e.button == 3)) {
        s_.ccErasing = e.button == 3 || (e.mods & ui::kAlt);
        pressBeat_ = std::max(0.0, stepBeat(e.pos.x));
        s_.ccFrom = pressBeat_;
        s_.ccTo = pressBeat_ + step;
        s_.ccDraft.clear();
        if (!s_.ccErasing) s_.ccDraft.push_back({pressBeat_, valueAt(e.pos.y)});
        if (ui::Root* r = root()) r->capture(this);
        invalidate();
        return true;
    }
    if (e.type == T::Move && drawing) {
        const double beat = std::max(0.0, stepBeat(e.pos.x));
        s_.ccFrom = std::min(pressBeat_, beat);
        s_.ccTo = std::max(pressBeat_, beat) + step;
        if (!s_.ccErasing) {
            std::erase_if(s_.ccDraft,
                          [&](const CcPoint& p) { return std::abs(p.beat - beat) < 1e-9; });
            s_.ccDraft.push_back({beat, valueAt(e.pos.y)});
            std::sort(s_.ccDraft.begin(), s_.ccDraft.end(),
                      [](const CcPoint& x, const CcPoint& y) { return x.beat < y.beat; });
        }
        invalidate();
        return true;
    }
    if (e.type == T::Up && drawing) {
        if (ui::Root* r = root()) r->capture(nullptr);
        json::Value ops = json::Value::array();
        json::Value clear = json::Value::object();
        clear["op"] = "cc.clear";
        clear["number"] = s_.ccNumber;
        clear["channel"] = 1;
        clear["from"] = s_.ccFrom - s_.frameShift;
        clear["to"] = s_.ccTo - s_.frameShift;
        ops.push_back(std::move(clear));
        if (!s_.ccErasing) {
            json::Value set = json::Value::object(), pts = json::Value::array();
            set["op"] = "cc.set";
            set["number"] = s_.ccNumber;
            for (const CcPoint& p : s_.ccDraft) {
                json::Value v = json::Value::object();
                v["beat"] = p.beat - s_.frameShift;
                v["value"] = p.value;
                pts.push_back(std::move(v));
            }
            set["points"] = std::move(pts);
            ops.push_back(std::move(set));
        }
        s_.ccDraft.clear();
        s_.ccErasing = false;
        (void)editor_.edit(std::move(ops), s_.gestureVersion);
        invalidate();
        return true;
    }
    return false;
}

}  // namespace supple::gui::midi_editor_detail

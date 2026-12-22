// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The MIDI editor's velocity lane (VelocityLane). Declared in midi_editor_internal.h.
#include "midi/midi_editor_internal.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

namespace supple::gui::midi_editor_detail {

LaneNode::LaneNode(std::string id, RollState& s, MidiEditor& editor, ui::Node*& roll, float height,
                   float topInset, float bottomInset)
    : Node(std::move(id)),
      s_(s),
      editor_(editor),
      roll_(roll),
      topInset_(topInset),
      bottomInset_(bottomInset) {
    interactive = true;
    layout.height = ui::SizeRule::fixed(height);
}

ui::Rect LaneNode::area() const {
    const ui::Rect b = bounds();
    return {b.x + kKeysWidth, b.y + topInset_, std::max(0.0f, b.w - kKeysWidth),
            std::max(1.0f, b.h - topInset_ - bottomInset_)};
}

int LaneNode::midiValueAt(float y) const {
    const ui::Rect a = area();
    return std::clamp(static_cast<int>(std::lround((a.bottom() - y) / a.h * 127.0f)), 0, 127);
}

void LaneNode::cancelGesture() {
    s_.cancelGesture();
    if (root()) root()->requestAnimationFrame();
}

VelocityLane::VelocityLane(RollState& s, MidiEditor& editor, ui::Node*& roll)
    : LaneNode("midi.velocity", s, editor, roll, 60, 4, 4) {}

void VelocityLane::paint(ui::Canvas& c) {
    const ui::Theme& t = c.theme();
    const ui::Rect b = bounds();
    paintLane(c, b, s_, s_.knobs.empty() ? "Velocity" : "");
    if (!s_.knobs.empty()) drawLanePicker(c, {b.x, b.y + b.h * .5f}, "Vel");
    const ui::Rect a = area();
    const Geometry g = geometry();
    c.save();
    c.clip(a);
    for (std::size_t i = 0; i < s_.notes.size(); ++i) {
        const RollNote n = g.shown(i);
        const float x = g.xOf(n.start);
        if (x < a.x - 4 || x > a.right()) continue;
        const float h = a.h * static_cast<float>(n.velocity) / 127.0f;
        const bool sel = s_.selected.contains(i);
        const ui::Color col = velocityColor(t, s_, n.velocity, sel);
        const float width =
            std::min(8.f, std::max(2.f, static_cast<float>(s_.pixelsPerBeat * n.length) * .4f));
        c.fillRound({x - width / 2, a.bottom() - h, width, h}, 1.5f, col.withAlpha(.48f));
        c.fillRect({x - width / 2, a.bottom() - h, width, 2}, col);
        if (sel) c.fillCircle({x, a.bottom() - h}, 3, t.color("focus"));
    }
    c.restore();
    Geometry{s_, a}.paintPassage(c);
}

bool VelocityLane::onPointer(const ui::PointerEvent& e) {
    using T = ui::PointerEvent::Type;
    if (e.type == T::Cancel) {
        cancelGesture();
        return true;
    }
    if (e.type == T::Down && !s_.knobs.empty() && e.pos.x < area().x) {
        editor_.openTurnMenu(e.pos);
        return true;
    }
    if (e.type == T::Down) s_.gestureVersion = editor_.beginGesture();
    const Geometry g = geometry();
    const auto valueAt = [this](float y) { return std::max(1, midiValueAt(y)); };
    if (e.type == T::Down && e.button == 1) {
        // The nearest note start within 6 px, selected notes first.
        std::optional<std::size_t> best;
        float bestD = 7;
        for (std::size_t i = 0; i < s_.notes.size(); ++i) {
            const float d = std::abs(g.xOf(s_.notes[i].start) - e.pos.x) -
                            (s_.selected.contains(i) ? 0.5f : 0.0f);
            if (d < bestD) {
                bestD = d;
                best = i;
            }
        }
        if (!best) return true;
        if (!s_.selected.contains(*best)) s_.selected = {*best};
        s_.velocityNote = best;
        s_.drag = RollState::Drag::Velocity;
        s_.dVelocity = valueAt(e.pos.y) - s_.notes[*best].velocity;
        if (ui::Root* r = root()) r->capture(this);
        editor_.repaint();
        return true;
    }
    if (e.type == T::Move && s_.drag == RollState::Drag::Velocity && s_.velocityNote) {
        s_.dVelocity = valueAt(e.pos.y) - s_.notes[*s_.velocityNote].velocity;
        editor_.repaint();
        return true;
    }
    if (e.type == T::Up && s_.drag == RollState::Drag::Velocity) {
        if (ui::Root* r = root()) r->capture(nullptr);
        s_.drag = RollState::Drag::None;
        auto op = json::Value::object({{"op", "velocity"}, {"notes", selectionOf(s_)}});
        if (s_.selected.size() == 1)
            op["velocity"] = std::clamp(s_.notes[*s_.velocityNote].velocity + s_.dVelocity, 1, 127);
        else
            op["velocity_delta"] = std::clamp(s_.dVelocity, -127, 127);
        s_.lastVelocity = std::clamp(s_.notes[*s_.velocityNote].velocity + s_.dVelocity, 1, 127);
        s_.dVelocity = 0;
        s_.velocityNote.reset();
        (void)editor_.edit(json::Array{std::move(op)}, s_.gestureVersion);
        editor_.repaint();
        return true;
    }
    return false;
}

}  // namespace supple::gui::midi_editor_detail

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The MIDI editor's playhead overlay (RollPlayhead). Declared in midi_editor_internal.h.
#include "midi/midi_editor_internal.h"

namespace supple::gui::midi_editor_detail {

void RollPlayhead::paint(ui::Canvas& c) {
    if (!roll_ || !roll_->visibleInTree() || s_.item.empty() || s_.playheadBeat < 0) return;
    const ui::Rect b = roll_->bounds();
    const Geometry g{s_, b};
    const float x = g.xOf(s_.playheadBeat - s_.itemPosition);
    if (x < b.x || x > b.right()) return;
    const auto& t = c.theme();
    const ui::Color ink = t.color("accent");
    c.fillRect({x - 1, b.y, 4, b.h}, t.color("ground").withAlpha(0.76f));
    c.fillRect({x, b.y, 1.5f, b.h}, ink);
    c.fillPath({{x - 4, b.y}, {x + 5.5f, b.y}, {x + 0.75f, b.y + 6}}, ink);
}

}  // namespace supple::gui::midi_editor_detail

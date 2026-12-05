// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The MIDI editor's playhead overlay (RollPlayhead). Declared in midi_editor_internal.h.
#include "midi_editor_internal.h"

namespace supple::gui::midi_editor_detail {

void RollPlayhead::paint(ui::Canvas& c) {
    if (!roll_ || !roll_->visible || s_.item.empty() || s_.playheadBeat < 0) return;
    const ui::Rect b = roll_->bounds();
    const Geometry g{s_, b};
    const float x = g.xOf(s_.playheadBeat - s_.itemPosition);
    if (x < b.x || x > b.right()) return;
    c.fillRect({x, b.y, 1.5f, b.h}, c.theme().color("ink"));
}

}  // namespace supple::gui::midi_editor_detail

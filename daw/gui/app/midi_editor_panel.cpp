// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The MIDI editor's docked panel (Panel). Declared in midi_editor_internal.h.
#include "midi_editor_internal.h"

#include <algorithm>

namespace supple::gui::midi_editor_detail {

Panel::Panel(MidiEditor& editor) : Node("midi.editor"), editor_(editor) { interactive = true; }

bool Panel::onPointer(const ui::PointerEvent& e) {
    if (e.type != ui::PointerEvent::Type::Wheel || editor_.wheelBehaviour(e.mods) != "zoom_rows")
        return false;
    float y = e.pos.y;
    if (const ui::Node* roll = editor_.roll())
        y = std::clamp(y, roll->bounds().y, roll->bounds().bottom());
    editor_.zoomRows(e.wheelY != 0 ? e.wheelY : e.wheelX, y);
    return true;
}

}  // namespace supple::gui::midi_editor_detail

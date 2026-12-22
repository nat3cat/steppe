// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "music/music_inspector.h"

#include "music/music_inside.h"
#include "music/music_list_widgets.h"
#include "music/music_widgets.h"

namespace supple::gui {
using namespace music_ui;

void MusicInspector::build(ui::Node& left) { inside_ = &left.emplace<MusicInside>(); }

void MusicInspector::buildButton(ui::Node& stats) {
    button_ = &button(stats, "music.inside", "Inside note", [this] { onToggle(); }, 100);
    button_->quiet = true;
    button_->setTextColor("accent");
}

void MusicInspector::clear() {
    inside_ = nullptr;
    button_ = nullptr;
}

bool MusicInspector::open() const { return inside_ && inside_->visible; }

void MusicInspector::enter(ui::Node& code) {
    if (!open()) inside_->reset();
    code.visible = false;
    inside_->visible = true;
    inside_->relayout();
}

void MusicInspector::leave(ui::Node& code) {
    inside_->reset();
    inside_->visible = false;
    code.visible = true;
    code.relayout();
}

void MusicInspector::showButton(bool visible, bool enabled, bool keyOnly) {
    const bool inside = open();
    show(*button_, visible);
    enable(*button_, enabled);
    button_->setText(inside ? "Back to code" : keyOnly ? "Inside key" : "Inside note");
    button_->hint.name =
        inside ? "Return to the source. Escape steps back through the signal path."
               : "Measure one strike and listen at any stage. Right-click a note to choose it.";
}
}  // namespace supple::gui

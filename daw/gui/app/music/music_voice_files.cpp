// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Exchange a single keyboard voice. Opening changes only a draft. Exporting
// takes a revision of the checked voice, separate from saving a whole program.
#include "music/music_voice_files.h"

#include "music/music_editor.h"
#include "music/music_keyboard.h"
#include "music/music_widgets.h"
#include "panels/floating_panel.h"

#include <supple/base/paths.h>
#include <supple/ui/dialog.h>
#include <supple/ui/popup.h>
#include <supple/ui/root.h>
#include <supple/ui/text_area.h>
#include <algorithm>

namespace supple::gui {
using namespace music_ui;

void MusicVoiceFiles::choose(const Chooser& chooser, std::string name, Chosen chosen) {
    chooser(std::move(name),
            [this, chosen = std::move(chosen), dialog = ++dialog_](std::string path) {
                if (path.empty() || dialog != dialog_) return;
                ++dialog_;
                chosen(std::move(path));
            });
}

void MusicVoiceFiles::askShare(double seconds, std::function<void()> agreed) {
    auto prompt = std::make_unique<ui::Dialog>(
        "music.share", ui::Icon::Export,
        "Include " + number(seconds, 5) +
            (seconds == 1. ? " second of audio?" : " seconds of audio?"),
        496);
    label(prompt->body(), "music.share.interval",
          "This instrument shares the whole recording selected as Material.");
    label(prompt->body(), "music.share.help",
          "The file also keeps this voice and its current knob settings.");
    auto& buttons = row(prompt->actions(), "music.share.buttons", 28);
    buttons.emplace<ui::Node>();
    auto& cancel =
        button(buttons, "music.share.cancel", "Cancel", [this] { panel_.root().closePopup(); }, 94);
    button(
        buttons, "music.share.choose", "Choose filename…",
        [this, agreed = std::move(agreed)] {
            panel_.root().closePopup();
            agreed();
        },
        166)
        .primary = true;
    panel_.root().openPopup(std::move(prompt), {}, ui::Placement::Center);
    panel_.root().focus(&cancel);
}
}  // namespace supple::gui

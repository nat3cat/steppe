// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A question in a dialog of its own, or something to read: a title, a text
// and the answers (gui.md §4.11). Each answer closes the dialog, then runs.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "supple/ui/design.h"

namespace supple::ui {
class Root;
}  // namespace supple::ui

namespace supple::gui {

struct Question {
    struct Answer {
        std::string id, label;
        std::function<void()> run = {};  // none: only closes
        enum class Kind { Plain, Primary, Destructive } kind = Kind::Plain;
        ui::Icon icon = ui::Icon::None;
        bool focused = false;
    };
    std::string id;  // the text is "<id>.text"
    ui::Icon icon;
    std::string title, text;
    float width = 494;
    float limit = 0;  // the text scrolls beyond this height; zero: what fits
    std::vector<Answer> answers;
};
void openQuestion(ui::Root& root, Question question);

// Something to read, with an OK ("<id>.ok").
void openMessage(ui::Root& root, const std::string& id, ui::Icon icon, const std::string& title,
                 const std::string& text);

}  // namespace supple::gui

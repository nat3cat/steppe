// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "shell/question.h"

#include <memory>
#include <utility>

#include "supple/ui/dialog.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"

namespace supple::gui {

void openQuestion(ui::Root& root, Question q) {
    using Kind = Question::Answer::Kind;
    auto form = std::make_unique<ui::Dialog>(q.id, q.icon, q.title, q.width);
    form->bodyLimit = q.limit;
    form->body().emplace<ui::TextBlock>(q.id + ".text", q.text, ui::Font::Ui, "small", "ink");
    auto& row = form->actions();
    row.emplace<ui::Node>(q.id + ".space");
    ui::Node* focused = nullptr;
    for (auto& answer : q.answers) {
        auto& button = row.emplace<ui::Button>(std::move(answer.id), std::move(answer.label),
                                               [&root, run = std::move(answer.run)] {
                                                   root.closePopup();
                                                   if (run) run();
                                               });
        button.icon = answer.icon;
        button.primary = answer.kind == Kind::Primary;
        if (answer.kind == Kind::Destructive) button.setTextColor("armed");
        if (answer.focused) focused = &button;
    }
    root.openPopup(std::move(form), {}, ui::Placement::Center);
    if (focused) root.focus(focused);
}

void openMessage(ui::Root& root, const std::string& id, ui::Icon icon, const std::string& title,
                 const std::string& text) {
    openQuestion(
        root,
        {.id = id,
         .icon = icon,
         .title = title,
         .text = text,
         .width = 540,
         .limit = 280,
         .answers = {{.id = id + ".ok", .label = "OK", .kind = Question::Answer::Kind::Primary}}});
}

}  // namespace supple::gui

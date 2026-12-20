// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio

// Settings sheets share a pinned command bar and one scrolling body.
// Optional actions remain visible while tabbing through a long form.
#pragma once

#include "supple/ui/scroll_view.h"
#include "supple/ui/widgets.h"

namespace supple::ui {

class Dialog : public Node {
  public:
    Dialog(std::string id, Icon icon, std::string title, float width, std::string titleId = {});
    PanelBar& header() { return *header_; }
    Node& body() { return scroll_->content(); }
    // Obtaining the action bar makes it part of the layout.
    Node& actions();
    Button& addClose(std::function<void()> close);
    // Keep dismissal and the default action in a consistent order at the
    // trailing edge, leaving room for additional tools on the left.
    Button& confirm(const std::string& prefix, std::function<void()> cancel, std::string buttonId,
                    std::string label, std::function<void()> apply, Icon icon = Icon::Check);
    float bodyLimit = 0;  // zero fits the available height
    Size measure(const Canvas& canvas, Size available) override;

  private:
    float width_;
    PanelBar* header_;
    ScrollView* scroll_;
    PanelBar* actions_ = nullptr;
};

}  // namespace supple::ui

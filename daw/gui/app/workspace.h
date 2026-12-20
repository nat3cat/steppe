// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio

#pragma once

#include <memory>

#include "supple/ui/node.h"

namespace supple::gui {

// The shell can also run alone in a host without a browser or bottom docks.
struct DockPanels {
    std::unique_ptr<ui::Node> editor, mixer, sidebar;
};

class Workspace final : public ui::Node {
  public:
    Workspace(std::unique_ptr<ui::Node> transport, std::unique_ptr<ui::Node> notice,
              std::unique_ptr<ui::Node> arrangement, DockPanels panels,
              std::unique_ptr<ui::Node> status);
    void arrange(const ui::Canvas& c, const ui::Rect& b) override;
    void setTransportAtBottom(bool bottom);
    bool transportAtBottom() const { return bottom_; }

  private:
    ui::Node& deck_;
    ui::Node& notice_;
    ui::Node& center_;
    ui::Node* side_;
    ui::Node& status_;
    bool bottom_ = false;
};

// An already open editor can be under a different tab when another item is opened.
void revealDock(ui::Node& panel);

}  // namespace supple::gui

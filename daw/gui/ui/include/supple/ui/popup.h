// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Popups on the overlay tree (menus, the actions list, pickers): placed next
// to an anchor and kept inside the window; Escape closes the topmost one, and
// a click outside it closes every popup above the one clicked (all of them
// outside every popup); focus moves into the popup and returns on close.
#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "supple/ui/design.h"
#include "supple/ui/list.h"
#include "supple/ui/theme.h"

namespace supple::ui {

enum class Placement { Below, Above, Right, Center };

struct MenuItem {
    std::string label, shortcut;
    std::function<void()> run;
    bool enabled = true, separator = false, checked = false;
    std::optional<Color> swatch = std::nullopt;  // a colour swatch before the label
    Icon icon = Icon::None;
};

// Single-click menus, including the preset and template pickers. Keyboard
// navigation and hit testing skip divider, heading and unavailable rows.
class PopupRows : public List {
  public:
    using List::List;
    bool onKey(const KeyEvent& e) override;
    bool onPointer(const PointerEvent& e) override;

  protected:
    virtual bool selectable(std::size_t i) const { return i < count(); }

  private:
    bool armed_ = false;
};

// A menu's content node (a list); `close` is called before an item runs.
std::unique_ptr<Node> makeMenu(std::string id, std::vector<MenuItem> items,
                               std::function<void()> close);
// Inspect a menu's rows; the span is borrowed until the menu is destroyed.
std::span<const MenuItem> menuItems(const Node& menu);
// Centre of the row after scrolling, in window coordinates.
Point menuRowCentre(const Node& menu, std::size_t index);

}  // namespace supple::ui

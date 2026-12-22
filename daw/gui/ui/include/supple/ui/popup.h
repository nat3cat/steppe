// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Popups on the overlay tree (menus, text prompts, the actions list, pickers):
// placed next to an anchor and kept inside the window; Escape closes the topmost
// one, and a click outside it closes every popup above the one clicked (all of
// them outside every popup); focus moves into the popup and returns on close.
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

class Root;
class TextField;

enum class Placement { Below, Above, Right, Center };

struct MenuItem {
    std::string label = {}, shortcut = {};
    std::function<void()> run = {};
    bool enabled = true, separator = false, checked = false;
    std::optional<Color> swatch = std::nullopt;  // a colour swatch before the label
    Icon icon = Icon::None;

    // A rule between groups of rows.
    static MenuItem divider() { return {.separator = true}; }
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

// A menu's content node (a list). Before an item runs, `close` is called; without
// one the menu closes itself. Open menus with openMenu, which needs neither.
std::unique_ptr<Node> makeMenu(std::string id, std::vector<MenuItem> items,
                               std::function<void()> close = {});
// Opens a menu that belongs to `owner`, a widget whose rows call back into it: the
// menu closes when the widget leaves the tree or is hidden, so no row can reach a
// widget that is gone. Root::openMenu is for owners that outlive the window's tree.
void openMenu(Node& owner, std::string id, std::vector<MenuItem> items, const Rect& anchor,
              Placement placement = Placement::Below, std::function<void()> onClose = {});
// Inspect a menu's rows; the span is borrowed until the menu is destroyed.
std::span<const MenuItem> menuItems(const Node& menu);
// Centre of the row after scrolling, in window coordinates.
Point menuRowCentre(const Node& menu, std::size_t index);

// A one-line text field in a popup: a rename, a key, an amount. Enter submits;
// Escape and a click elsewhere drop the edit.
struct TextPrompt {
    std::string id, text;
    Rect anchor{};  // the field opens below it
    float width = 200;
    std::optional<float> height = std::nullopt;  // the field's own without one
    // True closes the field. False leaves the popups as they are: the text was
    // refused and the field stays for another try, or the callback went on to
    // something else and closed it.
    std::function<bool(const std::string& text)> submit;
};
TextField& openTextPrompt(Root& root, TextPrompt prompt);

}  // namespace supple::ui

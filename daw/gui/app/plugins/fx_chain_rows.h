// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The parts of the FX window's chain page (docs/specs/gui-editors.md#fx-window): an effect's row,
// and the places a double-click adds one.
#pragma once

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "supple/model/ids.h"
#include "supple/ui/list.h"
#include "supple/ui/press.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/widgets.h"

namespace supple::gui::fx_detail {

// A chain row: paints its selection, selects the effect on a left press
// (with the press's modifiers and click count), and reorders by dragging
// (onDrag; the keys are the ui.fx.move_up/down actions).
class Row : public ui::Node {
  public:
    Row(std::string id, model::Id effect, std::function<void(unsigned mods, int clicks)> onSelect);
    const model::Id fx;
    bool selected = false;
    bool dragged = false;                          // being dragged: dimmed
    bool markerTop = false, markerBottom = false;  // where a dragged row would land
    bool disabledMark = false;
    bool running = true;
    std::size_t slot = 0;
    std::function<void(ui::DragPhase, ui::Point)> onDrag;  // unset: the row stays put
    std::function<bool(ui::Point)> onContext;              // a right-click; false: not taken
    void paint(ui::Canvas& c) override;
    bool onPointer(const ui::PointerEvent& e) override;
    bool onKey(const ui::KeyEvent& e) override;

  private:
    void giveUp() {
        pressAt_.reset();
        if (!std::exchange(moving_, false)) return;
        if (auto callback = onDrag) callback(ui::DragPhase::Cancel, {});
    }
    std::function<void(unsigned, int)> onSelect_;
    std::optional<ui::Point> pressAt_;
    bool moving_ = false;
};

// A chain row's plug-in name. When a parameter of it is modulated, the
// mixer slot's mark follows the name (ui::Label::setMark), dimmed as the
// slot's is: while every route is off, or on a frozen track. The
// accessible text says so as the slot's does.
class RowName : public ui::Label {
  public:
    RowName(std::string id, std::string text, std::string color)
        : Label(std::move(id), std::move(text), ui::Font::UiBold, "body", std::move(color)) {}
    void setModulation(bool modulated, bool on, bool frozen);
    std::string valueText() const override {
        return text() + (!modulated_ ? std::string()
                         : on_       ? std::string(" (modulated)")
                                     : std::string(" (modulation off)"));
    }

  private:
    bool modulated_ = false, on_ = true;
};

// Where a row's plug-in runs, on one line. A click offers the other places.
class RunsBadge : public ui::RichText {
  public:
    RunsBadge(std::string id, std::vector<ui::TextRun> runs, std::function<void()> click);
    void paint(ui::Canvas& c) override;
    bool onPointer(const ui::PointerEvent& e) override;
    bool onKey(const ui::KeyEvent& e) override;
    void onFocus(bool focused) override;

  private:
    std::function<void()> click_;
    ui::Press press_;
};

// The chain page; a double-click on it is `add`'s.
class EmptyChainScroll : public ui::ScrollView {
  public:
    explicit EmptyChainScroll(std::function<void(ui::Point)> add)
        : ScrollView("fx.body"), add_(std::move(add)) {}
    bool onPointer(const ui::PointerEvent& e) override;

  private:
    std::function<void(ui::Point)> add_;
};

// A non-interactive diagram leaves the entire area available to the chain's
// double-click gesture, including the lines and sockets.
class EmptyFlow : public ui::Node {
  public:
    EmptyFlow() : Node("fx.flow") { layout.height = ui::SizeRule::fixed(120); }
    void paint(ui::Canvas& c) override;
};

// The end of the input chain: a double-click adds an effect there.
class EmptyInputSpace : public ui::Node {
  public:
    explicit EmptyInputSpace(std::function<void()> add) : Node("ifx.empty"), add_(std::move(add)) {
        interactive = true;
        layout.height = ui::SizeRule::fixed(16);
    }
    void paint(ui::Canvas& c) override;
    bool onPointer(const ui::PointerEvent& e) override;

  private:
    std::function<void()> add_;
};

// A line of nodes: an effect's row has two.
ui::Node& line(ui::Node& row, const std::string& id, float height = 26);

}  // namespace supple::gui::fx_detail

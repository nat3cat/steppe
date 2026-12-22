// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The rack window's tabs: a tab per rack, a menu of them all when they do not
// fit, and "+" for a new one (docs/specs/rack.md §8).
#pragma once

#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "supple/model/session.h"
#include "supple/ui/node.h"

namespace supple::gui {

class RackTabs : public ui::Node {
  public:
    static constexpr float kHeight = 46;  // the window's header
    struct Tab {
        model::Id rack;
        std::string label;
        std::string color;  // resolve on paint when switching designs
    };
    struct Hooks {
        std::function<void(model::Id)> select;
        std::function<void(model::Id)> rename;
        std::function<void(model::Id, ui::Point)> menu;
        std::function<void()> add;
    };
    explicit RackTabs(Hooks hooks) : Node("rack.tabs", ui::Role::Tab), hooks_(std::move(hooks)) {
        interactive = true;
        layout.width = ui::SizeRule::fraction();
        layout.height = ui::SizeRule::fixed(kHeight);
    }
    void set(std::vector<Tab> tabs, std::optional<model::Id> current) {
        tabs_ = std::move(tabs);
        current_ = current;
        invalidate();
    }
    std::string valueText() const override;
    void paint(ui::Canvas& c) override;
    bool onPointer(const ui::PointerEvent& e) override;
    std::optional<ui::Rect> tabRect(model::Id id) const {
        for (std::size_t i = 0; i < boxes_.size() && i < tabs_.size(); ++i)
            if (tabs_[i].rack == id) return boxes_[i].empty() ? more_ : boxes_[i];
        return std::nullopt;
    }
    ui::Rect plusRect() const { return plus_; }

  private:
    Hooks hooks_;
    std::vector<Tab> tabs_;
    std::optional<model::Id> current_;
    std::vector<ui::Rect> boxes_;
    ui::Rect plus_, more_;
    std::optional<ui::Point> hoverAt_;
};

}  // namespace supple::gui

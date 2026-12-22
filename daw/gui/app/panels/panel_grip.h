// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The edge of a panel that is dragged to resize it: the top of a dock (the
// mixer, the MIDI editor), the left of the side panel. A double-click restores
// the default. It lights up under the pointer and while dragged.
#pragma once

#include <functional>
#include <string>
#include <utility>

#include "supple/ui/node.h"

namespace supple::gui {

class PanelGrip : public ui::Node {
  public:
    enum class Edge { Top, Left };
    PanelGrip(std::string id, float thickness, Edge edge = Edge::Top)
        : Node(std::move(id)), edge_(edge) {
        interactive = true;
        (edge == Edge::Top ? layout.height : layout.width) = ui::SizeRule::fixed(thickness);
    }
    std::function<float()> size;        // the panel's height or width now
    std::function<void(float)> resize;  // a new one
    std::function<void()> reset;        // the default
    void paint(ui::Canvas& c) override {
        const ui::Theme& t = c.theme();
        const bool live = hovered() || dragging_;
        const ui::Rect r = bounds();
        const bool top = edge_ == Edge::Top;
        c.fillRect(r, live ? t.color("selection") : t.color("panel"));
        c.fillRect(top ? ui::Rect{r.x, r.y, r.w, 1} : ui::Rect{r.x, r.y, 1, r.h}, t.color("rule"));
        if (live)
            c.fillRect(top ? ui::Rect{r.x + r.w / 2 - 16, r.y + 1, 32, 2}
                           : ui::Rect{r.x + 1, r.y + r.h / 2 - 16, 2, 32},
                       t.color("focus"));
    }
    void onHover(bool) override { invalidate(); }
    ui::Cursor cursorAt(ui::Point) const override {
        return edge_ == Edge::Top ? ui::Cursor::ResizeVertical : ui::Cursor::ResizeHorizontal;
    }
    bool onPointer(const ui::PointerEvent& e) override {
        const float at = edge_ == Edge::Top ? e.pos.y : e.pos.x;
        if (e.type == ui::PointerEvent::Type::Down && e.button == 1) {
            if (e.clicks >= 2) {
                if (reset) reset();
                return true;
            }
            dragging_ = true;
            press_ = at;
            start_ = size ? size() : 0;
            invalidate();
            return true;
        }
        if (e.type == ui::PointerEvent::Type::Move && dragging_) {
            if (resize) resize(start_ + (press_ - at));  // up or left makes it larger
            return true;
        }
        if ((e.type == ui::PointerEvent::Type::Up || e.type == ui::PointerEvent::Type::Cancel) &&
            dragging_) {
            dragging_ = false;
            invalidate();
            return true;
        }
        return false;
    }

  private:
    Edge edge_;
    bool dragging_ = false;
    float press_ = 0, start_ = 0;
};

}  // namespace supple::gui

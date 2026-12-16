// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio

#pragma once
#include <supple/ui/list.h>
#include <functional>
#include <utility>

namespace supple::gui::music_ui {
inline void show(ui::Node& node, bool visible) {
    if (node.visible == visible) return;
    node.visible = visible;
    node.relayout();
}

// A click on the box changes the selection. A click on the rest of the
// row reads its details. Return uses List's regular activation path.
class CheckedList final : public ui::List {
  public:
    CheckedList(std::string id, float height) : List(std::move(id)) { rowHeight = height; }
    bool checkboxes = false;
    std::function<void(std::size_t)> tick;
    bool onPointer(const ui::PointerEvent& e) override {
        if (!checkboxes || e.type != ui::PointerEvent::Type::Down || e.button != 1 ||
            e.pos.x >= bounds().x + 38 || !bounds().contains(e.pos))
            return List::onPointer(e);
        const auto index = static_cast<std::size_t>((e.pos.y - bounds().y + scroll()) / rowHeight);
        if (index < count()) {
            select(index, true);
            tick(index);
        }
        return true;
    }

    static void box(ui::Canvas& c, const ui::Rect& r, bool ticked, bool eligible) {
        const ui::Rect mark{r.x + 10, r.y + (r.h - 16) * .5f, 16, 16};
        const auto color = c.theme().color(ticked ? "accent" : eligible ? "ink-quiet" : "rule");
        c.strokeRound(mark, 3, color, 1.5f);
        if (ticked) {
            c.line({mark.x + 3, mark.y + 8}, {mark.x + 6, mark.y + 11}, color, 2);
            c.line({mark.x + 6, mark.y + 11}, {mark.x + 13, mark.y + 4}, color, 2);
        }
    }
};
}  // namespace supple::gui::music_ui

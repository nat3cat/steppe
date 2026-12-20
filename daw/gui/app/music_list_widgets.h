// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio

#pragma once
#include <supple/ui/design.h>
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
        const auto& t = c.theme();
        const ui::Rect mark{r.x + 12, r.y + (r.h - 17) / 2, 17, 17};
        const float radius = t.design() == ui::Design::Ion ? 8.5f : t.radius("s") * 0.68f;
        const auto color = t.color(!eligible ? "key-edge" : ticked ? "accent" : "ink-quiet");
        if (ticked) {
            c.fillRound(mark, radius, color);
            ui::drawIcon(c, ui::Icon::Check, mark, t.on(color), 15);
        } else {
            c.fillRound(mark, radius, t.color("field"));
            c.strokeRound(mark, radius, color);
        }
    }
};
}  // namespace supple::gui::music_ui

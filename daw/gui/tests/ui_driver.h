// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The user's hand on a fixture's window: presses, drags, the wheel and menu
// rows, in window coordinates, by the path SDL's events take.
#pragma once
#include <doctest/doctest.h>

#include <algorithm>
#include <string>

#include "supple/ui/node.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"

namespace supple::gui::test {

// What a press is made with.
struct Press {
    int button = 1;
    int clicks = 1;
    unsigned mods = 0;
};

class UiDriver {
  public:
    using Pointer = ui::PointerEvent::Type;
    virtual ~UiDriver() = default;

    void pointer(Pointer type, ui::Point p, Press with = {}) {
        ui::PointerEvent e;
        e.type = type;
        e.pos = p;
        e.button = type == Pointer::Move ? 0 : with.button;  // motion names no button
        e.clicks = with.clicks;
        e.mods = with.mods;
        handRoot().pointer(e);
        afterEvent();
    }
    void click(ui::Point p, Press with = {}) {
        pointer(Pointer::Down, p, with);
        pointer(Pointer::Up, p, with);
        afterAction();
    }
    void rightClick(ui::Point p) { click(p, {.button = 3}); }
    // A press at `from` taken to `to` in a few moves, and held there.
    void hold(ui::Point from, ui::Point to, Press with = {}) {
        pointer(Pointer::Down, from, with);
        for (int i = 1; i <= 4; ++i) {
            const float part = static_cast<float>(i) / 4;
            pointer(Pointer::Move,
                    {from.x + (to.x - from.x) * part, from.y + (to.y - from.y) * part}, with);
        }
    }
    void drag(ui::Point from, ui::Point to, Press with = {}) {
        hold(from, to, with);
        pointer(Pointer::Up, to, with);
        afterAction();
    }
    void wheel(ui::Point p, float y, unsigned mods = 0, float x = 0) {
        ui::PointerEvent e;
        e.type = Pointer::Wheel;
        e.pos = p;
        e.wheelX = x;
        e.wheelY = y;
        e.mods = mods;
        handRoot().pointer(e);
        afterEvent();
    }
    // Clicks row `index` of an open menu, separators counted.
    void menuRow(const ui::Node* menu, int index) {
        handRoot().frame(false);  // a popup has its bounds once it is drawn
        const ui::Point at = ui::menuRowCentre(*menu, static_cast<std::size_t>(index));
        pointer(Pointer::Move, at);
        click(at);
    }
    void menuRow(const std::string& id, int index) { menuRow(openMenu(id), index); }
    // … the row called `label`.
    void menuRow(const std::string& id, const std::string& label) {
        const ui::Node* menu = openMenu(id);
        const auto& rows = ui::menuItems(*menu);
        const auto row = std::ranges::find(rows, label, &ui::MenuItem::label);
        REQUIRE_MESSAGE(row != rows.end(), "no row " << label << " in " << id);
        menuRow(menu, static_cast<int>(row - rows.begin()));
    }
    const ui::Node* openMenu(const std::string& id) {
        const ui::Node* menu = handRoot().find(id);
        REQUIRE_MESSAGE(menu, id);
        return menu;
    }

    static ui::Point centre(const ui::Rect& r) { return {r.x + r.w / 2, r.y + r.h / 2}; }
    static ui::Point centre(const ui::Node* n) { return centre(n->bounds()); }

  protected:
    virtual ui::Root& handRoot() = 0;
    virtual void afterEvent() {}
    virtual void afterAction() { handRoot().frame(false); }
};

}  // namespace supple::gui::test

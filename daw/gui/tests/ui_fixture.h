// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// One offscreen window for the toolkit's tests, and small nodes to put in it.
#pragma once
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

#include "gui_fixture.h"
#include "image_checks.h"
#include "supple/ui/controls.h"
#include "supple/ui/forms.h"
#include "supple/ui/list.h"
#include "supple/ui/root.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/text_area.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"

namespace supple::gui::test::toolkit {

using namespace supple::ui;

// One offscreen window shared by the tests (GL contexts are not free).
struct Fixture : gui::test::OffscreenWindow {
    bool ok = false;
    Fixture() { ok = openWindow("ui-test", 320, 200); }
};

inline Fixture& fixture() {
    static Fixture f;
    return f;
}

#define REQUIRE_GL()                                             \
    if (!fixture().ok) {                                         \
        MESSAGE("skipped: no offscreen GL in this environment"); \
        return;                                                  \
    }

inline Node& panel(Node& n, std::string id, Layout::Dir dir) {
    auto& p = n.emplace<Node>(std::move(id));
    p.layout.dir = dir;
    return p;
}

// A filled box that records how often it paints.
struct Box : Node {
    explicit Box(std::string id, std::string token = "raised")
        : Node(std::move(id)), color(std::move(token)) {}
    std::string color;
    int paints = 0;
    void paint(Canvas& c) override {
        ++paints;
        c.fillRect(bounds(), c.theme().color(color));
    }
};

inline double pixelDistance(const gui::Image& a, const gui::Image& b) {
    REQUIRE(a.width == b.width);
    REQUIRE(a.height == b.height);
    double worst = 0;
    for (std::size_t i = 0; i < a.rgba.size(); ++i)
        worst = std::max(worst,
                         std::abs(static_cast<double>(a.rgba[i]) - static_cast<double>(b.rgba[i])));
    return worst;
}

}  // namespace supple::gui::test::toolkit

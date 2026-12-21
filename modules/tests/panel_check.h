// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Check the panel that a user gets by forking a stock module. The same
// controls, live drawings and gestures must survive the trip through source.
#pragma once

#include <doctest/doctest.h>

#include <algorithm>
#include <string>
#include <tuple>
#include <vector>

#include "../../plugins/suite/compiler/tests/editor_recorder.h"
#include "module_harness.h"
#include "supple/rack/module_type.h"

namespace supple::rack::test {

inline void checkControls(const ModuleType& type) {
    REQUIRE_MESSAGE(type.problems().empty(), type.problems());
    const auto& layout = type.layout();
    std::vector<int> knobs(type.params().size()), inputs(type.inputs().size()),
        outputs(type.outputs().size());
    struct Box {
        double x, y, right, bottom;
    };
    std::vector<Box> occupied;
    using Kind = PanelItem::Kind;
    for (const auto& item : layout.items) {
        CAPTURE(item.index);
        const bool jack = item.kind == Kind::Input || item.kind == Kind::Output;
        if (jack)
            ++(item.kind == Kind::Input ? inputs : outputs).at(item.index);
        else if (item.kind != Kind::Display)
            ++knobs.at(item.index);
        // A knob or jack is positioned at its centre. Reserve its label below it.
        const double r = jack ? kJackSize / 2 : item.kind == Kind::Knob ? item.w / 2 : 0;
        const Box box{item.x - r, item.y - r, item.x + (r ? r : item.w),
                      item.y + (r ? r + 12 : item.h)};
        CAPTURE(box.x);
        CAPTURE(box.y);
        CHECK(box.x >= 0);
        CHECK(box.y >= kTitleHeight);
        CHECK(box.right <= layout.width);
        CHECK(box.bottom <= layout.height);
        for (const auto& other : occupied)
            if (box.x < other.right && other.x < box.right && box.y < other.bottom &&
                other.y < box.bottom) {
                CAPTURE(other.x);
                CAPTURE(other.y);
                FAIL_CHECK("panel controls overlap");
            }
        occupied.push_back(box);
    }
    for (const auto* counts : {&knobs, &inputs, &outputs})
        for (int count : *counts) CHECK(count == 1);
}

inline void sameLayout(const PanelLayout& a, const PanelLayout& b) {
    CHECK(a.width == b.width);
    CHECK(a.height == b.height);
    CHECK(a.custom == b.custom);
    REQUIRE(a.items.size() == b.items.size());
    auto item = [](const PanelItem& p) { return std::tie(p.kind, p.index, p.x, p.y, p.w, p.h); };
    for (std::size_t i = 0; i < a.items.size(); ++i) {
        CAPTURE(i);
        CHECK(item(a.items[i]) == item(b.items[i]));
    }
}

// Use the harness's instance with its real parameter bindings and snapshots.
// A recorder observes drawing and edit calls without needing a graphics device.
inline std::vector<std::string> panelCalls(ModuleHarness& h, const ModuleType& type) {
    const auto& code = *type.code();
    if (!code.draw() && !code.pointer()) return {};
    const auto& layout = type.layout();
    auto* self = &h.as<script::Plugin>();
    scriptc::test::EditorRecorder recorder(layout.width, layout.height);
    sd::Instance ui;
    ui.editor = &recorder;
    sd::CurrentScope scope(&ui);
    script::Canvas canvas;
    sd::Layout::bind(canvas, &recorder);
    if (code.draw()) code.draw()(&ui, self, &canvas);
    if (code.pointer()) {
        using Action = script::PointerAction;
        for (const auto& item : layout.items) {
            if (item.kind != PanelItem::Kind::Display) continue;
            // Sample clickable cells, seams and drags beyond the display.
            for (int k = 0; k < 17; ++k) {
                const double x = item.x + item.w * k / 17.0;
                const double y = item.y + item.h * ((7 * k) % 17) / 17.0;
                auto send = [&](Action action, double dx, double dy) {
                    script::Pointer p;
                    sd::Layout::set(p, action, x + dx, y + dy, dx, dy, 1, k == 8, k % 3 == 1, false,
                                    false);
                    code.pointer()(&ui, self, &p);
                };
                send(Action::Move, 0, 0);
                send(Action::Press, 0, 0);
                send(Action::Drag, 32, -7);
                send(Action::Release, 32, -7);
                send(Action::Wheel, 0, 0);
                send(Action::Leave, 0, 0);
            }
        }
    }
    if (code.draw()) code.draw()(&ui, self, &canvas);
    CHECK(ui.status.outOfRange.load() == 0);
    CHECK(ui.status.budgetExceeded.load() == 0);
    return std::move(recorder.calls);
}

}  // namespace supple::rack::test

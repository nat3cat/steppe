// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <string>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE(
    "Draw Curve reaches all seven heights and holds the endpoints without slope beyond them") {
    ModuleHarness h(stock("curve"));
    h.set("p4", 0.12);
    h.input("in", 1, [](int, std::int64_t n) { return (n - 4.0) / 3.0; });
    h.run(9);
    const double expected[] = {-0.94, -0.94, -0.84, -0.54, 0.12, 0.54, 0.84, 0.94, 0.94};
    for (int n = 0; n < 9; ++n) CHECK(h.output("out")[n] == doctest::Approx(expected[n]));
    CHECK(h.output("slope")[0] == 0.0);
    CHECK(h.output("slope")[8] == 0.0);
}

TEST_CASE("Draw Curve preserves lines and avoids overshoot on adjacent steep and flat spans") {
    ModuleHarness h(stock("curve"));
    const double heights[] = {-1, -0.99, 1, 1, -0.8, -0.76, 0.54};
    for (int j = 0; j < 7; ++j) h.set("p" + std::to_string(j + 1), heights[j]);
    h.modulate("smooth", 2, [](int c, std::int64_t) { return c == 0 ? -1.0 : 0.0; }, 100);
    h.input("in", 1, [](int, std::int64_t n) { return n / 600.0 - 1.0; });
    h.run(1200);
    const auto& line = h.output("out", 0);
    const auto& smooth = h.output("out", 1);
    double worst = 0, excess = 0;
    for (int n = 0; n < 1200; ++n) {
        const double a = heights[n / 200], b = heights[n / 200 + 1];
        const double expected = std::lerp(a, b, (n % 200) / 200.0);
        worst = std::max(worst, std::abs(line[n] - expected));
        const double bound = std::clamp(smooth[n], std::min(a, b), std::max(a, b));
        excess = std::max(excess, std::abs(smooth[n] - bound));
    }
    CHECK(worst < 1e-12);
    CHECK(excess < 1e-12);
    CHECK(h.output("slope", 1)[500] == 0.0);
    CHECK(h.output("slope", 1)[700] == -1.0);
    const double measured = 300.0 * (smooth[901] - smooth[899]);
    CHECK(h.output("slope", 1)[900] == doctest::Approx(measured).epsilon(0.0001));
}

namespace {
// Reflect edits into the UI copy immediately, as the real editor does.
struct CurveEditor final : sd::EditorServices {
    const sd::ModuleCode& code = stock("curve");
    ModuleHarness h{code};
    unsigned char* self = &h.as<unsigned char>();

    ss::Param& param(int slot) {
        return *reinterpret_cast<ss::Param*>(self + code.params().at(slot).offset);
    }
    void editParam(int slot, Edit edit, double value) override {
        const double x = edit == Edit::Default ? code.params().at(slot).def : value;
        sd::ParamBinding::setValue(param(slot), x, true);
    }
    char* text(int) override { return nullptr; }
    const char* paramText(int, double) override { return ""; }
    const char* paramName(int) override { return ""; }
    double paramNormalized(int, double value) override { return value; }
    void playNote(int, double, bool) override {}
};
}  // namespace

TEST_CASE("Draw Curve paints over skipped points, shift edits just one, double click resets it") {
    CurveEditor editor;
    REQUIRE(editor.code.pointer());
    editor.h.run(1);
    sd::Instance ctx;
    ctx.editor = &editor;
    sd::CurrentScope scope(&ctx);
    using Action = ss::PointerAction;
    const auto send = [&](Action action, double x, double y, double dy = 0, bool shift = false,
                          bool twice = false) {
        ss::Pointer p;
        sd::Layout::set(p, action, x, y, 0, dy, 0, twice, shift, false, false);
        editor.code.pointer()(&ctx, editor.self, &p);
    };
    send(Action::Press, 30, 176);
    send(Action::Drag, 306, 44);
    send(Action::Release, 306, 44);
    for (int j = 0; j < 7; ++j) CHECK(editor.param(j).value() == doctest::Approx((j - 3.0) / 3.0));
    send(Action::Press, 168, 110, 0, true);
    send(Action::Drag, 306, 30, -80, true);
    send(Action::Release, 306, 30);
    CHECK(editor.param(3).value() == doctest::Approx(0.2));
    CHECK(editor.param(6).value() == 1.0);
    send(Action::Press, 168, 95, 0, false, true);
    CHECK(editor.param(3).value() == 0.0);
}

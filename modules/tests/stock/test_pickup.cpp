// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("pickup: DC sees only the coil resistance and loaded volume control") {
    ModuleHarness h(stock("pickup"));
    h.input("in", 1, constant(1.0));
    h.modulate("volume", 3, [](int c, std::int64_t) { return 0.5 * c - 0.85; }, 100);
    h.run(4800);
    for (int c = 0; c < 3; ++c) {
        const double lower = 125.0 * c;
        const double r = lower * 470.0 / (lower + 470.0);
        const double load = 250.0 - lower + r;
        CHECK(h.output("out", c).back() == doctest::Approx(r / (load + 7.5)));
        CHECK(h.output("coil_out", c).back() == doctest::Approx(load / (load + 7.5)));
    }
}
TEST_CASE("pickup: longer cable moves the electrical resonance down and loading damps it") {
    ModuleHarness h(stock("pickup"));
    h.input("in", 1, [](int, std::int64_t n) { return n == 0 ? 1.0 : 0.0; });
    h.set("volume", 100);
    h.modulate("cable", 3, [](int c, std::int64_t) { return c == 1 ? 1.0 : 0.0; }, 940);
    h.modulate("input_z", 3, [](int c, std::int64_t) { return c == 2 ? -1.0 : 0.0; }, 455);
    h.run(512);
    const auto& a = h.output("out");
    const auto& b = h.output("out", 1);
    const auto& d = h.output("out", 2);
    CHECK(binPower(a, 48) > binPower(a, 27));
    CHECK(binPower(b, 48) < binPower(b, 27));
    CHECK(binPower(d, 48) < 0.1 * binPower(a, 48));
}

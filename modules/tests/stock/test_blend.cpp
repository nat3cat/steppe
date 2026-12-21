// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("blend: mono normals, stereo overrides and direct CV endpoints") {
    ModuleHarness h(stock("blend"));
    h.input("a", 1, constant(0.25));
    h.input("b", 1, constant(-0.5));
    h.input("right_b", 1, constant(0.5));
    h.input("cv", 3, [](int c, std::int64_t) { return 0.5 * c; });
    h.run(1);
    CHECK(h.output("right")[0] == 0.25);
    CHECK(h.output("left", 1)[0] == -0.125);
    CHECK(h.output("right", 1)[0] == 0.375);
    CHECK(h.output("right", 2)[0] == 0.5);
}
TEST_CASE("blend: equal-power weights stay on the unit circle") {
    ModuleHarness h(stock("blend"));
    h.set("power", 100);
    h.input("cv", 1, [](int, std::int64_t n) { return n / 64.0; });
    h.run(65);
    for (std::size_t i = 0; i <= 64; ++i) {
        const double a = h.output("first")[i], b = h.output("second")[i];
        CHECK(a * a + b * b == doctest::Approx(1.0));
    }
}

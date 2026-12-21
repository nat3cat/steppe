// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("fir: programmable impulse response and exact single-sample delays") {
    ModuleHarness h(stock("fir"));
    h.set("direct", 0);
    h.set("weight_1", 50);
    h.set("weight_3", -25);
    h.input("in", 1, [](int, std::int64_t n) { return n == 256 ? 1.0 : 0.0; });
    h.run(300);
    CHECK(h.output("out")[257] == 0.5);
    CHECK(h.output("out")[259] == -0.25);
    CHECK(h.output("tap_2")[258] == 1);
    CHECK(h.output("delta")[256] == 0.5);
    CHECK(h.output("delta")[257] == -0.5);
}
TEST_CASE("fir: the farthest tap addresses the right voice through ring wrap") {
    ModuleHarness h(stock("fir"));
    h.set("spacing", 64);
    h.input("in", 3, [](int c, std::int64_t n) { return (n + c) * 0.01; });
    h.runSplit(800, {7, 31, 1});
    CHECK(h.output("tap_4", 2)[799] == doctest::Approx(5.45));
    CHECK(h.output("tap_4", 2)[255] == 0);
    CHECK(h.status().outOfRange.load() == 0);
}

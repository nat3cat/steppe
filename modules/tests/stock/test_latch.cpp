// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("latch: clock alone alternates, producing complementary edges") {
    ModuleHarness h(stock("latch"));
    h.input("clock", 1, clockOf(200));
    h.run(800);
    CHECK(rises(h.output("q")) == std::vector<std::int64_t>{0, 400});
    CHECK(rises(h.output("on_edge")) == std::vector<std::int64_t>{0, 400});
    CHECK(rises(h.output("off_edge")) == std::vector<std::int64_t>{200, 600});
    CHECK(h.output("inverse")[244] == 1);
}
TEST_CASE("latch: reset has priority and the next clock samples a fresh decision per voice") {
    ModuleHarness h(stock("latch"));
    h.input("clock", 1, clockOf(240));
    h.input("data", 2, [](int c, std::int64_t) { return c == 0 ? 0.0 : 1.0; });
    h.input("set_high", 1, constant(1));
    h.input("reset", 1, pulseAt(0));
    h.run(200);
    h.disconnect("set_high");
    h.run(100);
    CHECK(h.output("q")[0] == 0);
    CHECK(h.output("q")[48] == 1);
    CHECK(h.output("q")[200] == 1);
    CHECK(h.output("q")[240] == 0);
    CHECK(h.output("q", 1)[240] == 1);
}

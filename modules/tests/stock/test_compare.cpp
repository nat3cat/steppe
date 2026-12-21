// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("compare: hysteresis separates an edge from chatter and releases outside the window") {
    ModuleHarness h(stock("compare"));
    h.set("dead", 0.05);
    h.input("a", 1, [](int, std::int64_t n) {
        if (n < 100) return -0.5;
        if (n < 200) return 0.0;
        if (n < 300) return -0.04;
        if (n < 400) return -0.13;
        return -0.16;
    });
    h.run(500);
    CHECK(rises(h.output("enter")) == std::vector<std::int64_t>{100});
    CHECK(rises(h.output("rise")) == std::vector<std::int64_t>{100});
    CHECK(rises(h.output("fall")) == std::vector<std::int64_t>{300});
    CHECK(h.output("inside")[399] == 1.0);
    CHECK(h.output("inside")[400] == 0.0);
    CHECK(h.output("below")[300] == 1.0);
    CHECK(h.output("fall")[347] == 1.0);
    CHECK(h.output("fall")[348] == 0.0);
}
TEST_CASE("compare: a moving poly reference offsets each comparison") {
    ModuleHarness h(stock("compare"));
    h.input("a", 1, constant(0.25));
    h.set("center", 0.25);
    h.input("b", 2, [](int c, std::int64_t) { return c * 0.5; });
    h.run(8);
    CHECK(h.output("above")[0] == 1.0);
    CHECK(h.output("above", 1)[0] == 0.0);
}

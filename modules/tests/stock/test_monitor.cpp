// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("monitor: external sync starts a complete sweep and hold never interrupts thru") {
    ModuleHarness h(stock("monitor"));
    h.set("time", 5);
    h.set("channel", 3);
    h.set("hold", 1);
    h.input("in", 4, [](int c, std::int64_t n) { return sine(n, 333 + c); });
    h.input("sync", 3, [](int c, std::int64_t n) { return n % 100 == c ? 1.0 : 0.0; });
    h.runSplit(950, {1, 23, 11, 7});
    CHECK(h.channels("out") == 4);
    CHECK(h.channels("start") == 1);
    CHECK(rises(h.output("start")) == std::vector<std::int64_t>{2, 302, 602, 902});
    for (int c = 0; c < 4; ++c)
        for (int i = 0; i < 950; ++i) REQUIRE(h.output("out", c)[i] == sine(i, 333 + c));
}
TEST_CASE("monitor: the internal trigger catches rising crossings and falls back on DC") {
    ModuleHarness h(stock("monitor"));
    h.set("time", 10);
    h.set("level", 0.4);
    h.input("in", 1, [](int, std::int64_t n) { return n >= 30 && n < 70 ? 0.8 : 0.0; });
    h.run(1300);
    CHECK(rises(h.output("start")) == std::vector<std::int64_t>{30, 990});
}

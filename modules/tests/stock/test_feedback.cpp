// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("feedback: a single peak limits both sides on that sample and preserves their ratio") {
    ModuleHarness h(stock("feedback"));
    h.input("in_l", 1, constant(0.5));
    h.input("in_r", 1, [](int, std::int64_t n) { return n == 5 ? -2.0 : 0.1; });
    h.run(24000);
    const double g = std::pow(10.0, -3.0 / 20.0);
    CHECK(h.output("out_l")[4] == 0.5);
    CHECK(h.output("out_r")[5] == -g);
    CHECK(h.output("out_l")[5] == doctest::Approx(g * 0.25));
    CHECK(h.output("gain")[6] < 0.36);
    CHECK(h.output("gain").back() > 0.99);
}
TEST_CASE("feedback: sustained overload trips only the return and Kill re-arms it") {
    ModuleHarness h(stock("feedback"));
    h.set("trip", 2);
    h.input("in_l", 1, constant(0.05));
    h.input("loop_l", 2,
            [](int c, std::int64_t n) { return c == 0 ? (n % 2 ? 12.0 : -12.0) : 0.0; });
    h.input("kill", 1, pulseAt(200));
    h.run(310);
    CHECK(h.output("muted")[95] == 0.0);
    CHECK(h.output("muted")[96] == 1.0);
    CHECK(h.output("out_l")[96] == doctest::Approx(0.05 * h.output("gain")[96]));
    CHECK(h.output("muted")[247] == 1.0);
    CHECK(h.output("muted")[248] == 0.0);
    CHECK(h.output("muted", 1)[150] == 0.0);
    CHECK(peak(h.output("out_l")) < 0.708);
}
TEST_CASE("feedback: the return rejects DC and a dry path passes unchanged") {
    ModuleHarness h(stock("feedback"));
    h.input("in_l", 1, constant(-0.1));
    h.input("loop_l", 1, constant(0.5));
    h.run(24000);
    CHECK(h.output("out_r")[0] > 0.14);
    CHECK(h.output("out_l").back() == doctest::Approx(-0.1));
}

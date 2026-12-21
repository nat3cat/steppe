// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("powers: signed fractional curves and finite logarithmic floors") {
    ModuleHarness h(stock("powers"));
    h.set("exponent", 0.5);
    h.input("in", 2, [](int c, std::int64_t) { return c == 0 ? -0.25 : 0.0; });
    h.run(2);
    CHECK(h.output("power")[0] == -0.5);
    CHECK(h.output("logarithm")[0] == -2);
    CHECK(h.output("logarithm", 1)[0] == -20);
    CHECK(h.output("level", 1)[0] == doctest::Approx(-6));
}
TEST_CASE("powers: level and pitch ratios round trip through physical control signals") {
    ModuleHarness h(stock("powers")), back(stock("powers"));
    h.input("in", 1, constant(-0.75));
    h.run(1);
    back.input("in", 2,
               [&](int c, std::int64_t) { return h.output(c == 0 ? "gain" : "exponential")[0]; });
    back.run(1);
    CHECK(back.output("level")[0] == doctest::Approx(-0.75));
    CHECK(back.output("logarithm", 1)[0] == doctest::Approx(-0.75));
}

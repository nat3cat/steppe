// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("algebra: signed arithmetic and exact envelope intersections") {
    ModuleHarness h(stock("algebra"));
    h.input("a", 1, constant(0.75));
    h.input("b", 3, [](int c, std::int64_t) { return c == 0 ? -0.5 : c == 1 ? 0.0 : 1e-14; });
    h.run(1);
    CHECK(h.output("sum")[0] == 0.25);
    CHECK(h.output("delta")[0] == 1.25);
    CHECK(h.output("product")[0] == -0.375);
    CHECK(h.output("quotient")[0] == -1.5);
    CHECK(h.output("quotient", 1)[0] == 0.0);
    CHECK(h.output("quotient", 2)[0] == 64.0);
    CHECK(h.output("lower")[0] == -0.5);
    CHECK(h.output("upper")[0] == 0.75);
    CHECK(h.output("distance")[0] == 1.25);
    CHECK(h.output("mean")[0] == 0.125);
}
TEST_CASE("algebra: multiplying tones produces both sidebands and no carrier") {
    ModuleHarness h(stock("algebra"));
    h.input("a", 1, [](int, std::int64_t n) { return sine(n, 1000); });
    h.input("b", 1, [](int, std::int64_t n) { return sine(n, 250); });
    h.run(4800);
    CHECK(amplitudeAt(h.output("product"), 750, 48000) == doctest::Approx(0.5));
    CHECK(amplitudeAt(h.output("product"), 1250, 48000) == doctest::Approx(0.5));
    CHECK(amplitudeAt(h.output("product"), 1000, 48000) < 1e-5);
}

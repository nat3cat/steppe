// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("polar: the unpatched radius describes quadrature at unit amplitude") {
    ModuleHarness h(stock("polar"));
    h.input("phase", 1, [](int, std::int64_t n) { return 0.25 * n; });
    h.run(8);
    CHECK(h.output("real")[2] == doctest::Approx(-1));
    CHECK(h.output("imag")[1] == doctest::Approx(1));
    CHECK(h.output("turn")[4] == 0);
}
TEST_CASE("polar: a quarter turn preserves the vector length and wraps negative angles") {
    ModuleHarness h(stock("polar"));
    h.set("angle", -90);
    h.input("x", 1, constant(0.3));
    h.input("y", 1, constant(0.4));
    h.run(1);
    CHECK(h.output("real")[0] == doctest::Approx(0.4));
    CHECK(h.output("imag")[0] == doctest::Approx(-0.3));
    CHECK(h.output("radius")[0] == doctest::Approx(0.5));
    CHECK(h.output("turn")[0] == doctest::Approx(0.75 + std::atan2(0.4, 0.3) / (2 * kPi)));
}

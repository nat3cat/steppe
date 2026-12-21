// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("resistors: a grounded arm, a second supply and the output load obey Kirchhoff's law") {
    ModuleHarness h(stock("resistors"));
    h.set("ra", 30);
    h.set("rb", 10);
    h.input("a", 2, [](int c, std::int64_t) { return c == 0 ? 1.0 : -1.0; });
    h.run(5);
    CHECK(h.output("node")[0] == doctest::Approx(0.25));
    CHECK(h.output("drop", 1)[0] == doctest::Approx(-0.75));
    h.set("loaded", 1);
    h.input("b", 1, constant(0.4));
    h.run(5);
    const double v = h.output("node", 1).back();
    CHECK((-1.0 - v) / 30.0 + (0.4 - v) / 10.0 == doctest::Approx(v / 100.0));
    CHECK(h.output("share").back() == doctest::Approx(1.0 / (1.0 + 3.0 + 0.3)));
}
TEST_CASE("resistors: a moving impedance can crossfade at audio rate") {
    ModuleHarness h(stock("resistors"));
    h.input("a", 1, constant(1.0));
    h.input("b", 1, constant(-1.0));
    h.modulate("ra", 1, [](int, std::int64_t n) { return n % 2 ? 1.0 : -0.5; }, 10);
    h.run(2);
    CHECK(h.output("node")[0] == doctest::Approx(1.0 / 3.0));
    CHECK(h.output("node")[1] == doctest::Approx(-1.0 / 3.0));
}

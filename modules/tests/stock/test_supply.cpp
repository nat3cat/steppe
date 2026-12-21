// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE(
    "supply: drain and refill have independent time constants and the taps conserve voltage") {
    ModuleHarness h(stock("supply"));
    h.set("sag", 60);
    h.set("attack", 10);
    h.set("release", 100);
    h.input("load", 1, [](int, std::int64_t n) { return n < 480 ? 1.0 : 0.0; });
    h.run(5280);
    const double dip = 0.6 * (1.0 - std::exp(-1.0));
    CHECK(h.output("drop")[479] == doctest::Approx(dip));
    CHECK(h.output("drop").back() == doctest::Approx(dip * std::exp(-1.0)));
    CHECK(h.output("rail").back() + h.output("drop").back() == doctest::Approx(1.0));
}
TEST_CASE("supply: both polarities draw power and mains ripple requires a load") {
    ModuleHarness h(stock("supply"));
    h.input("sense", 3, [](int c, std::int64_t) { return c - 1.0; });
    h.set("mains", 1);
    h.set("ripple", 10);
    h.run(12000);
    CHECK(h.output("rail") == h.output("rail", 2));
    CHECK(h.output("rail", 1).back() == 1);
    CHECK(amplitudeAt(slice(h.output("drop"), 4800), 120, 48000) ==
          doctest::Approx(0.05).epsilon(0.001));
}

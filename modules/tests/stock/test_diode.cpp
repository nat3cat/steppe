// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE(
    "diode: the forward voltage is calibrated at one milliamp, separately for each polarity") {
    ModuleHarness h(stock("diode"));
    h.set("drive", 0);
    h.set("skew", 25);
    h.set("knee", 0.6);
    h.set("resistance", 0.25);
    h.input("in", 3, [](int c, std::int64_t) { return c == 0 ? 1.0 : c == 1 ? -0.7 : 0.0; });
    h.run(1);
    CHECK(h.output("out")[0] == doctest::Approx(0.75));
    CHECK(h.output("out", 1)[0] == doctest::Approx(-0.45));
    CHECK(h.output("out", 2)[0] == 0.0);
    CHECK(h.output("load")[0] == doctest::Approx(1.0));
}
TEST_CASE("diode: a load line across the knee and into deep clipping") {
    for (double k : {0.14, 0.55, 1.6}) {
        ModuleHarness h(stock("diode"));
        h.set("knee", k);
        h.set("drive", 0);
        h.set("resistance", 1.5);
        h.input("in", 1, [](int, std::int64_t n) { return n * 0.01; });
        h.run(800);
        double worst = 0;
        for (std::size_t i = 0; i < 800; ++i) {
            const double v = h.output("out")[i];
            const double drop = 1.5 * std::expm1(v / 0.04) / std::expm1(k / 0.04);
            worst = std::max(worst, std::abs(v + drop - 0.01 * i));
        }
        CHECK(worst < 1e-9);
    }
}
TEST_CASE("diode: optional fourfold processing reduces folded harmonics") {
    double alias[2] = {};
    for (int high : {0, 1}) {
        ModuleHarness h(stock("diode"));
        h.set("drive", 10);
        h.set("oversample", high);
        h.input("in", 1, [](int, std::int64_t n) { return sine(n, 7200.0); });
        h.run(3000);
        alias[high] = amplitudeAt(slice(h.output("out"), 600), 12000, 48000);
        CHECK(amplitudeAt(slice(h.output("out"), 600), 7200, 48000) > 0.5);
    }
    CHECK(alias[0] > 0.02);
    CHECK(alias[1] < alias[0] * 0.06);
}

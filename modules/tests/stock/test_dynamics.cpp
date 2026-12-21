// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Gain Map provides independent downward compression and expansion in the same sample") {
    ModuleHarness h(stock("dynamics"));
    h.set("threshold", -20);
    h.set("ratio", 4);
    h.set("floor", -40);
    h.set("expand_ratio", 3);
    h.set("knee", 0);
    h.set("range", 30);
    const double db[] = {-8, -20, -33, -40, -50, -80};
    const double reduction[] = {9, 0, 0, 0, 20, 30};
    h.input("level", 1, [&](int, std::int64_t n) { return std::pow(10.0, db[n] / 20); });
    h.run(6);
    for (int n = 0; n < 6; ++n) {
        const double g = std::pow(10.0, -reduction[n] / 20);
        CHECK(h.output("gain")[n] == doctest::Approx(g));
        CHECK(h.output("compress")[n] == doctest::Approx(n == 0 ? g : 1.0));
        CHECK(h.output("expand")[n] == doctest::Approx(n >= 4 ? g : 1.0));
        CHECK(h.output("mapped")[n] == doctest::Approx(g * std::pow(10.0, db[n] / 20)));
    }
}

TEST_CASE("Gain Map softens each knee, permits full bypass and rectifies negative envelopes") {
    ModuleHarness h(stock("dynamics"));
    h.set("threshold", -18);
    h.set("floor", -48);
    h.set("knee", 8);
    h.modulate("range", 3, [](int c, std::int64_t) { return c == 2 ? -1.0 : 0.0; }, 60);
    h.input("level", 3, [](int c, std::int64_t n) {
        return n == 0 ? std::pow(10.0, (c == 0 ? -18.0 : -48.0) / 20.0) : -1.0;
    });
    h.run(2);
    CHECK(h.output("gain", 0)[0] == doctest::Approx(std::pow(10.0, -0.75 / 20)));
    CHECK(h.output("gain", 1)[0] == doctest::Approx(std::pow(10.0, -1.0 / 20)));
    CHECK(h.output("gain", 2)[0] == 1.0);
    CHECK(h.output("mapped", 2)[1] == 0.0);
    CHECK(h.output("gain", 1)[1] == doctest::Approx(std::pow(10.0, -36.0 / 20)));
}

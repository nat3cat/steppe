// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Tilt EQ holds the pivot as the shelves move and mirrors their gain") {
    const double tones[] = {40, 1200, 18000};
    for (const double span : {0.0, 2.0, 5.0}) {
        ModuleHarness h(stock("tilt"));
        h.set("pivot", 1200);
        h.set("tilt", 12);
        h.set("span", span);
        h.input("in", 3, [&](int c, std::int64_t n) { return sine(n, tones[c], 0.25); });
        h.run(20000);
        for (int c = 0; c < 3; ++c) {
            const double direct = gainAt(h.output("out", c), tones[c], 48000, 4000) / 0.25;
            const double mirror = gainAt(h.output("mirror", c), tones[c], 48000, 4000) / 0.25;
            CHECK(direct * mirror == doctest::Approx(1.0).epsilon(0.0001));
            if (c == 0) CHECK(direct == doctest::Approx(std::pow(10.0, -0.3)).epsilon(0.04));
            if (c == 1) CHECK(direct == doctest::Approx(1.0).epsilon(0.00001));
            if (c == 2) CHECK(direct == doctest::Approx(std::pow(10.0, 0.3)).epsilon(0.04));
        }
    }
}

TEST_CASE("Tilt EQ leaves a flat setting transparent and opens the midrange with Span") {
    ModuleHarness h(stock("tilt"));
    h.set("pivot", 1000);
    h.set("span", 0);
    h.set("tilt", 0);
    h.modulate("tilt", 3, [](int c, std::int64_t) { return c == 0 ? 0.0 : 1.0; }, 12);
    h.modulate("span", 3, [](int c, std::int64_t) { return c == 2 ? 1.0 : 0.0; }, 6);
    h.input("in", 1, [](int, std::int64_t n) { return sine(n, 2000); });
    h.run(8192);
    const auto& y = h.output("out");
    CHECK(y[29] == sine(29, 2000));
    CHECK(y == h.output("mirror"));
    CHECK(gainAt(h.output("out", 1), 2000, 48000, 2048) > 1.4);
    CHECK(gainAt(h.output("out", 2), 2000, 48000, 2048) < 1.06);
}

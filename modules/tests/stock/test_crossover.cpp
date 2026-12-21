// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Crossover hands each edge over at half amplitude and sums flat across the spectrum") {
    ModuleHarness h(stock("crossover"));
    h.set("low_cut", 300);
    h.set("high_cut", 3600);
    const double tones[] = {50, 300, 1000, 3600, 12000};
    h.input("in", 5, [&](int c, std::int64_t n) { return sine(n, tones[c]); });
    h.run(16384);
    for (int c = 0; c < 5; ++c) {
        const auto gain = [&](const char* key) {
            return gainAt(h.output(key, c), tones[c], 48000, 4096);
        };
        CHECK(gain("aligned") == doctest::Approx(1.0).epsilon(0.0001));
        CHECK(gain("low") + gain("mid") + gain("high") == doctest::Approx(1.0).epsilon(0.0001));
        if (c == 0) CHECK(gain("low") > 0.999);
        if (c == 1) CHECK(gain("low") == doctest::Approx(0.5));
        if (c == 2) CHECK(gain("mid") > 0.98);
        if (c == 3) CHECK(gain("high") == doctest::Approx(0.5).epsilon(0.0001));
        if (c == 4) CHECK(gain("high") > 0.99);
    }
}

TEST_CASE("Crossover phase matches an independent parallel signal through crossing sweeps") {
    for (const double sr : {8000.0, 48000.0, 384000.0}) {
        ModuleHarness h(stock("crossover"), sr);
        h.input("in", 1, [](int, std::int64_t n) { return sine(n, 271) + sine(n, 3717, 0.4); });
        h.input("ref", 2, [](int c, std::int64_t n) {
            return c == 0 ? -sine(n, 271) - sine(n, 3717, 0.4) : 0.0;
        });
        h.modulate("low_cut", 1, [](int, std::int64_t n) { return sine(n, 70); }, 6);
        h.modulate("high_cut", 1, [](int, std::int64_t n) { return sine(n, 95); }, 4);
        h.runSplit(8192, {7, 29, 34});
        REQUIRE(h.channels("low") == 2);
        CHECK(peak(h.output("aligned", 1)) == 0.0);
        const auto& a = h.output("low");
        const auto& b = h.output("mid");
        const auto& c = h.output("high");
        const auto& d = h.output("aligned");
        double err = 0;
        for (std::size_t n = 0; n < a.size(); ++n)
            err = std::max(err, std::abs(a[n] + b[n] + c[n] + d[n]));
        CHECK(err < 1e-11);
    }
}

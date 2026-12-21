// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <cmath>
#include <numeric>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Phase Ladder tunes the first notch to the keyboard while every raw tap stays flat") {
    ModuleHarness h(stock("phasestage"));
    h.set("center", 700);
    h.set("spread", 6);
    h.set("scan", 0);
    h.input("pitch", 3, [](int c, std::int64_t) { return c - 1.0; });
    h.input("in", 3, [](int c, std::int64_t n) { return sine(n, 350.0 * (1 << c)); });
    h.run(12288);
    for (int c = 0; c < 3; ++c) {
        for (const auto key : {"pair", "four", "eight", "minus"})
            CHECK(gainAt(h.output(key, c), 350.0 * (1 << c), 48000, 4096) ==
                  doctest::Approx(1.0).epsilon(0.0001));
        CHECK(peak(slice(h.output("plus", c), 4096)) < 1e-12);
    }
}

TEST_CASE("Phase Ladder conserves energy through fast modulation and returns the dry sum") {
    ModuleHarness h(stock("phasestage"));
    h.input("in", 1, [](int, std::int64_t n) { return n == 0 ? 1.0 : 0.0; });
    h.modulate("center", 1, [](int, std::int64_t n) { return sine(n, 1500); }, 4);
    h.modulate("scan", 1, [](int, std::int64_t n) { return sine(n, 1100); }, 50);
    h.run(8192);
    for (const auto key : {"pair", "four", "eight"}) {
        const auto& tap = h.output(key);
        CHECK(std::inner_product(tap.begin(), tap.end(), tap.begin(), 0.0) ==
              doctest::Approx(1.0).epsilon(1e-11));
    }
    CHECK(h.output("plus")[0] + h.output("minus")[0] == doctest::Approx(1.0));
    CHECK(h.output("plus")[1] == -h.output("minus")[1]);
}

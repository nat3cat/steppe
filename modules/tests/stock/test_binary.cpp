// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <string>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("binary: all 256 Gray-coded steps round trip with only one changed bit per step") {
    ModuleHarness h(stock("binary"));
    h.set("gray", 1);
    h.input("in", 1, [](int, std::int64_t n) { return n / 255.0; });
    h.run(256);
    for (std::size_t n = 1; n < 256; ++n) {
        int changed = 0;
        for (int k = 1; k <= 8; ++k) {
            const auto& v = h.output("bits_" + std::to_string(k));
            if (v[n] != v[n - 1]) ++changed;
        }
        CHECK(changed == 1);
        CHECK(h.output("out")[n] == doctest::Approx(n / 255.0));
    }
}
TEST_CASE("binary: gate overrides and inversion happen before clocked storage") {
    ModuleHarness h(stock("binary"));
    h.set("word", 7);
    h.set("mask", 1);
    h.input("pin_2", 1, constant(0));
    h.input("pin_8", 1, [](int, std::int64_t n) { return n < 100 ? 1.0 : 0.0; });
    h.input("clock", 1, clockOf(200));
    h.run(300);
    CHECK(h.output("out")[180] == doctest::Approx(132.0 / 255.0));
    CHECK(h.output("count")[180] == 0.25);
    CHECK(h.output("out")[200] == doctest::Approx(4.0 / 255.0));
}

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Pure Intervals finds the bass before tuning a whole chord of upper harmonics") {
    ModuleHarness h(stock("interval"));
    h.input("in", 4, [](int c, std::int64_t) {
        const int chord[] = {10, 4, 7, 0};
        return chord[c] / 12.0;
    });
    h.run(1);
    const double ratios[] = {7.0 / 4.0, 5.0 / 4.0, 3.0 / 2.0, 1.0};
    for (int c = 0; c < 4; ++c) {
        CHECK(std::exp2(h.output("pitch", c)[0]) == doctest::Approx(ratios[c]));
        CHECK(h.output("match", c)[0] == 1.0);
    }
    CHECK(h.channels("bass") == 1);
    CHECK(h.output("bass")[0] == 0.0);
    CHECK(h.output("bend", 1)[0] == doctest::Approx(std::log2(1.25) * 12.0 - 4.0));
    h.set("method", 1);
    h.run(1);
    CHECK(std::exp2(h.output("pitch", 0)[1]) == doctest::Approx(9.0 / 5.0));
}

TEST_CASE("Pure Intervals retunes held voices when the bass leaves unless Lock is on") {
    for (int lock = 0; lock < 2; ++lock) {
        ModuleHarness h(stock("interval"));
        h.set("lock", lock);
        h.input("in", 3, [](int c, std::int64_t) {
            return (c == 0 ? 0.0 : c == 1 ? 4.0 : 7.0) / 12.0;
        });
        h.input("strike", 3, [](int c, std::int64_t n) { return c == 0 && n >= 70 ? 0.0 : 1.0; });
        h.run(100);
        CHECK(h.output("bass")[70] == doctest::Approx(4.0 / 12.0));
        CHECK(h.output("gate", 0)[70] == 0.0);
        CHECK(rises(h.output("gate", 2)) == std::vector<std::int64_t>{0});
        const double fifth = std::log2(1.5);
        const double third = 4.0 / 12.0 + std::log2(6.0 / 5.0);
        CHECK(h.output("pitch", 2)[69] == doctest::Approx(fifth));
        CHECK(h.output("pitch", 2)[70] == doctest::Approx(lock ? fifth : third));
    }
}

TEST_CASE("Pure Intervals rejects distant ratios and tunes notes below an external bass") {
    ModuleHarness h(stock("interval"));
    h.input("root", 1, constant(1.0));
    h.input("in", 1, constant(-8.0 / 12.0));
    h.set("window", 10);
    h.run(1);
    CHECK(h.output("pitch")[0] == doctest::Approx(-8.0 / 12.0));
    CHECK(h.output("match")[0] == 0.0);
    h.set("window", 18);
    h.set("amount", 50);
    h.run(1);
    CHECK(h.output("pitch")[1] == doctest::Approx((-8.0 / 12.0 - 1.0 + std::log2(1.25)) * 0.5));
    CHECK(h.output("match")[1] == 1.0);
}

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Vowel Plane moves the three peaks independently through Oo, Ee, Ah and Ae") {
    const double hz[] = {300, 820, 2260, 275, 2300, 3080, 780, 1140, 2440, 830, 1680, 2940};
    ModuleHarness h(stock("vowelbank"));
    h.set("open", 0);
    h.set("front", 0);
    h.set("focus", 10);
    h.modulate("front", 12, [](int c, std::int64_t) { return (c / 3) % 2; }, 100);
    h.modulate("open", 12, [](int c, std::int64_t) { return c / 6; }, 100);
    h.input("in", 12, [&](int c, std::int64_t n) { return sine(n, hz[c], 0.5); });
    h.run(12000);
    const char* keys[] = {"first", "second", "third"};
    for (int c = 0; c < 12; ++c) {
        const double desired = gainAt(h.output(keys[c % 3], c), hz[c], 48000, 6000);
        const double adjacent = gainAt(h.output(keys[(c + 1) % 3], c), hz[c], 48000, 6000);
        CHECK(desired == doctest::Approx(0.5).epsilon(0.0001));
        CHECK(adjacent < 0.08);
    }
}

TEST_CASE("Vowel Plane sends Breath only to F3 and transposes the whole shape with Pitch") {
    ModuleHarness h(stock("vowelbank"));
    h.set("front", 0);
    h.set("open", 0);
    h.set("shift", 12);
    h.input("pitch", 2, [](int c, std::int64_t) { return c - 1.0; });
    h.input("breath", 1, [](int, std::int64_t n) { return sine(n, 2260); });
    h.run(8192);
    CHECK(peak(h.output("first")) == 0.0);
    CHECK(peak(h.output("second")) == 0.0);
    CHECK(gainAt(h.output("out"), 2260, 48000, 2048) == doctest::Approx(0.4));
    CHECK(gainAt(h.output("third", 1), 2260, 48000, 2048) < 0.1);
}

TEST_CASE("Vowel Plane opens its resonances without an accent on the moving focus cable") {
    ModuleHarness h(stock("vowelbank"));
    h.set("open", 0);
    h.set("front", 0);
    h.set("focus", 20);
    h.modulate("focus", 1, [](int, std::int64_t n) { return n < 8000 ? 0.0 : -1.0; }, 20);
    h.input("in", 1, [](int, std::int64_t n) { return sine(n, 300, 0.5); });
    h.run(10000);
    CHECK(peak(slice(h.output("first"), 8000)) < 0.55);
    CHECK(peak(slice(h.output("first"), 8000)) > 0.49);
}

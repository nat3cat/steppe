// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Pitch Pair locks the splice to the input note on each channel") {
    ModuleHarness h(stock("transposefx"));
    h.set("tune", 7);
    h.set("window", 31);
    h.input("in", 2, [](int c, std::int64_t n) { return sine(n, 321.0 + 92 * c); });
    h.input("root", 2, [](int c, std::int64_t) { return octaveOf(321.0 + 92 * c); });
    h.run(24000);
    for (int c = 0; c < 2; ++c) {
        const double hz = 321.0 + 92 * c;
        const double step = std::exp2(7.0 / 12);
        CHECK(gainAt(h.output("out", c), hz * step, 48000, 3200) > 0.995);
        CHECK(gainAt(h.output("twin", c), hz / step, 48000, 3200) > 0.995);
        CHECK(gainAt(h.output("out", c), hz, 48000, 3200) < 0.0001);
    }
}

TEST_CASE("Pitch Pair has a sample-exact centre and starts at unison without combing") {
    ModuleHarness h(stock("transposefx"));
    h.set("window", 10);
    h.set("tune", 0);
    h.input("in", 1, [](int, std::int64_t n) { return n == 17 ? 1.0 : 0.0; });
    h.run(500);
    CHECK(h.output("out")[259] == 1.0);
    CHECK(h.output("out") == h.output("centre"));
    CHECK(h.output("twin") == h.output("centre"));
}

TEST_CASE("Pitch Pair attenuates frequencies that would fold back on an upward octave") {
    ModuleHarness h(stock("transposefx"));
    h.set("tune", 12);
    h.input("in", 1, [](int, std::int64_t n) { return sine(n, 18000); });
    h.run(12000);
    CHECK(gainAt(h.output("out"), 12000, 48000, 2400) < 0.025);
    CHECK(gainAt(h.output("twin"), 9000, 48000, 2400) > 0.71);
}

TEST_CASE("Pitch Pair follows extreme split-rate notes without filter runaway") {
    for (double sr : {8000.0, 384000.0}) {
        ModuleHarness h(stock("transposefx"), sr);
        h.set("tune", 0);
        h.set("window", 60);
        h.input("in", 1, [](int, std::int64_t n) { return sine(n, 5100, 0.5); });
        h.input("shift", 1, [](int, std::int64_t n) { return (n / 16) % 2 == 0 ? 2.0 : 0.0; });
        h.input("root", 1, constant(-5));
        h.run(52000);
        const auto& out = h.output("out");
        CHECK(std::all_of(out.begin(), out.end(), [](double x) { return std::isfinite(x); }));
        CHECK(peak(out) < 2.0);
        CHECK(h.status().outOfRange.load() == 0);
    }
}

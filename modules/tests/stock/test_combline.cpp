// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Tuned Comb puts signed repeats one period apart and clears on the requested frame") {
    ModuleHarness h(stock("combline"));
    h.set("tune", 240);
    h.set("feedback", -50);
    h.set("damp", 0);
    h.input("in", 1, [](int, std::int64_t n) { return n == 0 || n == 400 ? 1.0 : 0.0; });
    h.input("pitch", 2, [](int c, std::int64_t) { return double(c); });
    h.input("clear", 1, pulseAt(400));
    h.runSplit(801, {1, 28, 75});
    for (int c = 0; c < 2; ++c) {
        const auto& y = h.output("tap", c);
        const int period = c == 0 ? 200 : 100;
        CHECK(y[period - 1] == 0.0);
        CHECK(y[period] == doctest::Approx(0.5));
        if (c == 1) CHECK(y[period * 2] == doctest::Approx(-0.25));
        CHECK(y[400] == 0.0);
        CHECK(y[400 + period] == doctest::Approx(0.5));
        CHECK(y[400 + 2 * period] == doctest::Approx(-0.25));
    }
}

TEST_CASE("Tuned Comb separates fractional-period harmonics from the intervening gaps") {
    ModuleHarness h(stock("combline"), 44100);
    h.set("tune", 440);
    h.set("feedback", 0);
    h.set("damp", 0);
    h.input("in", 1, [](int, std::int64_t n) {
        return std::sin(2 * kPi * 440 * n / 44100.0) + std::sin(2 * kPi * 660 * n / 44100.0);
    });
    h.run(16384);
    CHECK(gainAt(h.output("out"), 440, 44100, 1024) > 0.999);
    CHECK(gainAt(h.output("out"), 660, 44100, 1024) < 0.0001);
    CHECK(gainAt(h.output("gaps"), 440, 44100, 1024) < 0.0001);
    CHECK(gainAt(h.output("gaps"), 660, 44100, 1024) > 0.999);
}

TEST_CASE("Tuned Comb centres damping on the tap and lets an external return replace feedback") {
    ModuleHarness h(stock("combline"));
    h.set("tune", 480);
    h.set("feedback", 50);
    h.set("damp", 100);
    h.input("insert", 1, [](int, std::int64_t n) { return n == 0 ? 1.0 : 0.0; });
    h.run(400);
    const auto& y = h.output("tap");
    CHECK(y[99] == doctest::Approx(0.125));
    CHECK(y[100] == doctest::Approx(0.25));
    CHECK(y[101] == doctest::Approx(0.125));
    CHECK(peak(slice(y, 102)) == 0.0);
}

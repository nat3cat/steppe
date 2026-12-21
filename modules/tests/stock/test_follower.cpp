// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("follower: Peak and RMS hear a sine differently on the same cable") {
    ModuleHarness h(stock("follower"));
    h.input("in", 2, [](int, std::int64_t n) { return n < 24000 ? sine(n, 1000, 0.5) : 0.0; });
    h.modulate("detector", 2, [](int c, std::int64_t) { return c; }, 1);
    h.run(48000);
    CHECK(h.output("envelope")[23999] == doctest::Approx(0.5).epsilon(0.05));
    CHECK(h.output("envelope", 1)[23999] == doctest::Approx(std::sqrt(0.125)).epsilon(0.02));
    CHECK(h.output("envelope")[47999] < 0.02);
    CHECK(h.output("inverted")[47999] + h.output("envelope")[47999] == doctest::Approx(1));
}

TEST_CASE("follower: two thresholds keep a soft tail from chattering and Gain leaves onset alone") {
    ModuleHarness h(stock("follower"), 44100);
    h.set("threshold", -12);
    h.set("hysteresis", 6);
    h.set("gain", 12);
    h.set("attack", 0.1);
    h.set("release", 1);
    h.input("in", 1, [](int, std::int64_t n) {
        if (n < 1000 || (n >= 2000 && n < 3000)) return 0.2;
        if (n < 2000 || n >= 4000) return -0.5;
        return 0.05;
    });
    h.run(5000);
    const auto& gate = h.output("gate");
    CHECK(gate[900] == 0);
    CHECK(gate[1100] == 1);
    CHECK(gate[2900] == 1);
    CHECK(gate[3900] == 0);
    CHECK(h.output("envelope")[1900] > 1);
    CHECK(h.output("inverted")[1900] == 0);
    const auto& onset = h.output("onset");
    CHECK(rises(onset) == rises(gate));
    CHECK(rises(onset).size() == 2);
    CHECK(std::count(onset.begin(), onset.end(), 1.0) == 90);
}

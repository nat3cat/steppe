// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE(
    "Accent Pair remembers a velocity until the next attack and recovers in real milliseconds") {
    for (double rate : {8000.0, 44100.0, 384000.0}) {
        const int period = int(rate * 0.100);
        ModuleHarness h(stock("accent"), rate);
        h.input("a", 1, clockOf(period));
        h.set("recover", 100);
        h.set("effort", 100);
        h.set("minimum", 0);
        h.run(period + 50);
        CHECK(h.output("ready_a").front() == 0.0);
        CHECK(h.output("velocity_a")[period - 1] == 1.0);
        CHECK(h.output("velocity_a")[period] == doctest::Approx(1.0 - std::exp(-1.0)));
        CHECK(rises(h.output("strong")) == std::vector<std::int64_t>{0});
    }
}

TEST_CASE("Accent Pair can share effort or recover by taking turns, independently per channel") {
    ModuleHarness h(stock("accent"), 8000);
    h.set("link", 0);
    h.set("effort", 100);
    h.modulate("link", 3, [](int c, std::int64_t) { return double(c - 1); }, 100);
    h.input("a", 1, pulseAt(0));
    h.input("b", 1, pulseAt(100));
    h.run(120);
    CHECK(h.output("ready_a", 0)[100] == 1.0);
    CHECK(h.output("ready_a", 1)[100] > 0.0);
    CHECK(h.output("ready_a", 1)[100] < 0.1);
    CHECK(h.output("ready_a", 2)[100] == 0.0);
    CHECK(h.output("velocity_b", 0)[100] == 1.0);
    CHECK(h.output("velocity_b", 2)[100] < 0.4);
}

TEST_CASE("Accent Pair hears two simultaneous hits before spending either player's strength") {
    ModuleHarness h(stock("accent"));
    h.set("link", 100);
    h.set("effort", 100);
    h.input("a", 1, clockOf(240));
    h.input("b", 1, clockOf(240));
    h.input("touch_b", 1, constant(0.75));
    h.input("reset", 1, pulseAt(480));
    h.run(600);
    CHECK(h.output("velocity_a")[0] == 1.0);
    CHECK(h.output("velocity_b")[0] == 0.75);
    CHECK(h.output("velocity_b")[240] < 0.2);
    CHECK(h.output("velocity_a")[480] == 1.0);
    CHECK(h.output("velocity_b")[480] == 0.75);
    CHECK(rises(h.output("strong")) == std::vector<std::int64_t>{0, 480});
}

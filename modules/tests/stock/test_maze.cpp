// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Turnstile Maze visits every tile, then takes the path it made and resets exactly") {
    ModuleHarness h(stock("maze"));
    h.input("clock", 1, clockOf(160));
    h.input("reset", 1, pulseAt(3200));
    h.run(6400);
    constexpr std::array<int, 18> route = {0, 1, 2, 3,  7,  11, 15, 14, 10,
                                           6, 5, 9, 13, 12, 8,  4,  0,  4};
    for (std::size_t i = 0; i < route.size(); ++i) {
        CAPTURE(i);
        auto n = i * 160;
        CHECK(h.output("x")[n] == doctest::Approx((route[i] % 4) / 3.0));
        CHECK(h.output("y")[n] == doctest::Approx((route[i] / 4) / 3.0));
        CHECK(h.output("fresh")[n] == (i < 16 ? 1.0 : 0.0));
        CHECK(h.output("velocity")[n] == (i < 16 ? 1.0 : 0.875));
    }
    CHECK(h.output("pitch")[4 * 160] == doctest::Approx(5.0 / 12));
    CHECK(rises(h.output("fresh")).size() == 32);
    for (const char* key : {"pitch", "gate", "velocity", "x", "y", "heading", "fresh", "cross"}) {
        const auto& v = h.output(key);
        CHECK(std::equal(v.begin(), v.begin() + 3200, v.begin() + 3200));
    }
}

TEST_CASE("Turnstile Maze can steer each voice across a different seam and rest by bearing") {
    ModuleHarness h(stock("maze"));
    h.set("arrow_1", 3);
    h.set("rest", 4);
    h.input("clock", 1, clockOf(180));
    h.input("steer", 2, [](int c, std::int64_t) { return c * 0.5; });
    h.run(360);
    CHECK(h.output("gate", 0)[0] == 0);
    CHECK(h.output("gate", 1)[0] == 1);
    CHECK(h.output("x", 0)[180] == 1);
    CHECK(h.output("y", 0)[180] == 0);
    CHECK(h.output("x", 1)[180] == 0);
    CHECK(h.output("y", 1)[180] == 1);
    CHECK(h.output("cross", 0)[180] == 1);
    CHECK(h.output("cross", 1)[180] == 1);
}

TEST_CASE("Turnstile Maze freeze leaves arrows fixed without stopping the walker") {
    ModuleHarness h(stock("maze"));
    h.input("clock", 1, clockOf(120));
    h.input("freeze", 1, constant(1));
    h.run(32 * 120);
    const auto& line = h.output("pitch");
    CHECK(std::equal(line.begin(), line.begin() + 16 * 120, line.begin() + 16 * 120));
    CHECK(rises(h.output("fresh")).size() == 16);
    CHECK(rises(h.output("gate")).size() == 32);
}

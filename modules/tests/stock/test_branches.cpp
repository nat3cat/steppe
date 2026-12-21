// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Gate Branches latches a route through changing odds, reset and input hysteresis") {
    ModuleHarness h(stock("branches"));
    h.set("weight_a", 0);
    h.set("weight_b", 0);
    h.set("weight_c", 100);
    h.input("gate", 1, [](int, std::int64_t n) {
        return n < 100 ? 0.5 : n < 260 ? 0.25 : n < 300 ? 0.24 : 0.6;
    });
    h.input("reset", 1, pulseAt(170));
    h.run(128);
    h.set("weight_c", 0);
    h.run(300);
    CHECK(h.output("c")[0] == 1);
    CHECK(h.output("c")[259] == 1);
    CHECK(h.output("c")[260] == 0);
    CHECK(h.output("a")[259] == 0);
    CHECK(h.output("a")[300] == 1);
    CHECK(h.output("odds")[300] == 1);
    CHECK(rises(h.output("change")) == std::vector<std::int64_t>{0, 300});
}

TEST_CASE("Gate Branches caps a certain run and never routes to a zero weight at the endpoints") {
    ModuleHarness h(stock("branches"));
    h.set("repeat", 100);
    h.set("limit", 2);
    h.input("gate", 1, clockOf(160));
    h.input("draw", 2, [](int c, std::int64_t) { return c; });
    h.run(8 * 160);
    CHECK(rises(h.output("a")) == std::vector<std::int64_t>{0, 160, 640, 800});
    CHECK(rises(h.output("b", 1)) == std::vector<std::int64_t>{0, 160, 640, 800});
    CHECK(rises(h.output("c", 1)).empty());
    CHECK(h.output("odds", 1)[0] == 0.5);
    CHECK(h.output("odds", 1)[160] == 1);
    CHECK(h.output("odds", 1)[320] == 1);
}

TEST_CASE("Gate Branches avoids runs, preserves every high time and repeats its random stream") {
    ModuleHarness h(stock("branches"));
    h.set("repeat", -100);
    h.set("weight_c", 50);
    h.input("gate", 2, clockOf(200));
    h.input("reset", 1, pulseAt(8000));
    h.run(16000);
    CHECK(h.output("roll") != h.output("roll", 1));
    const auto& r = h.output("route");
    CHECK(std::equal(r.begin(), r.begin() + 8000, r.begin() + 8000));
    for (std::size_t i = 0; i < 8000; i += 200) {
        if (i != 0) CHECK(r[i] != r[i - 200]);
        for (std::size_t delta : {0U, 99U, 100U}) {
            auto n = i + delta;
            CHECK(h.output("a")[n] + h.output("b")[n] + h.output("c")[n] ==
                  (delta < 100 ? 1.0 : 0.0));
        }
    }
}

TEST_CASE(
    "Gate Branches turns weights into exact probability intervals before applying repeat bias") {
    ModuleHarness h(stock("branches"));
    h.set("weight_a", 25);
    h.set("weight_b", 25);
    h.set("weight_c", 50);
    h.input("gate", 1, clockOf(200));
    h.input("draw", 1, [](int, std::int64_t n) { return n < 200 ? 0.25 : 0.5; });
    h.run(200);
    CHECK(h.output("b")[0] == 1);
    CHECK(h.output("odds")[0] == 0.25);
    h.set("repeat", 50);
    h.run(200);
    CHECK(h.output("b")[200] == 1);
    CHECK(h.output("odds")[200] == 0.625);
    h.set("repeat", -50);
    h.run(200);
    CHECK(h.output("c")[400] == 1);
    CHECK(h.output("odds")[400] == doctest::Approx(0.5 / 0.875));
}

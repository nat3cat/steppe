// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE(
    "Ratchet Roll uses one absolute timeline over a span that is not divisible by the hit count") {
    ModuleHarness h(stock("burst"), 8000);
    h.set("time", 125.25);
    h.set("count", 7);
    h.input("gate", 1, pulseAt(33));
    h.runSplit(1200, {9, 1, 32, 45});
    CHECK(rises(h.output("hit")) == std::vector<std::int64_t>{33, 176, 319, 462, 606, 749, 892});
    CHECK(rises(h.output("end")) == std::vector<std::int64_t>{1035});
    CHECK(h.output("phase")[1034] == doctest::Approx(1001.0 / 1002.0));
    CHECK(h.output("phase")[1035] == 0.0);
}

TEST_CASE(
    "Ratchet Roll reads a simultaneous clock edge before the attack and latches its gesture") {
    ModuleHarness h(stock("burst"), 8000);
    h.input("clock", 1,
            [](int, std::int64_t n) { return n == 10 || n == 810 || n == 900 ? 1.0 : 0.0; });
    h.input("gate", 1, pulseAt(810));
    h.input("touch", 1, [](int, std::int64_t n) { return n == 810 ? 0.7 : 0.0; });
    h.set("span", 50);
    h.set("swell", 100);
    h.set("bend", 80);
    h.modulate("count", 1, [](int, std::int64_t n) { return n > 810 ? 1.0 : 0.0; }, 10);
    h.run(1600);
    CHECK(rises(h.output("hit")) == std::vector<std::int64_t>{810, 970, 1090, 1170});
    CHECK(rises(h.output("end")) == std::vector<std::int64_t>{1210});
    CHECK(h.output("velocity")[810] == doctest::Approx(0.035));
    CHECK(h.output("velocity")[970] < h.output("velocity")[1090]);
    CHECK(h.output("velocity")[1170] == doctest::Approx(0.7));
    CHECK(h.output("out")[881] == 1.0);
    CHECK(h.output("out")[882] == 0.0);
}

TEST_CASE("Ratchet Roll shortens the count before letting trigger pulses merge") {
    ModuleHarness h(stock("burst"), 8000);
    h.input("gate", 1, pulseAt(0));
    h.set("time", 4);
    h.set("count", 32);
    h.set("bend", 95);
    h.run(60);
    CHECK(rises(h.output("hit")) == std::vector<std::int64_t>{0, 14, 23});
    CHECK(rises(h.output("out")) == rises(h.output("hit")));
    CHECK(rises(h.output("end")) == std::vector<std::int64_t>{32});
}

TEST_CASE("Ratchet Roll resets and replaces unfinished rolls without extra end pulses") {
    ModuleHarness h(stock("burst"), 8000);
    h.input("gate", 2, [](int c, std::int64_t n) {
        return n == 0 || n == 130 || (c == 1 && n == 270) ? 1.0 : 0.0;
    });
    h.input("reset", 1, pulseAt(270));
    h.set("time", 50);
    h.run(800);
    CHECK(rises(h.output("hit")) == std::vector<std::int64_t>{0, 100, 130, 230});
    CHECK(rises(h.output("end")).empty());
    CHECK(rises(h.output("hit", 1)) ==
          std::vector<std::int64_t>{0, 100, 130, 230, 270, 370, 470, 570});
    CHECK(rises(h.output("end", 1)) == std::vector<std::int64_t>{670});
}

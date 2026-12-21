// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <algorithm>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("garden: rule 90 is left XOR right, including the wrap, and supports a one-row hold") {
    ModuleHarness h(stock("garden"));
    h.set("initial", 1);
    h.set("length", 5);
    h.set("rule", 90);
    h.input("clock", 1, clockOf(200));
    h.input("hold", 1, pulseAt(2000));
    h.runSplit(4000, {1, 15, 200, 9});
    CHECK(rises(h.output("gate")) ==
          std::vector<std::int64_t>{0, 1200, 1800, 2200, 2800, 3400, 3600});
    CHECK(rises(h.output("born")) == std::vector<std::int64_t>{0, 1200, 1800, 3400, 3600});
    CHECK(rises(h.output("start")) == std::vector<std::int64_t>{0, 1000, 2000, 3000});
    CHECK(h.output("value")[0] == doctest::Approx(132.0 / 255));
    CHECK(h.output("density")[1199] == 0.4);
}
TEST_CASE("garden: a simultaneous reset replays seeded mutations on every voice") {
    ModuleHarness h(stock("garden"));
    h.set("length", 7);
    h.set("flip", 50);
    h.input("clock", 2, clockOf(160));
    h.input("reset", 1, pulseAt(5600));
    h.run(11200);
    for (int c = 0; c < 2; ++c) {
        const auto& notes = h.output("pitch", c);
        CHECK(std::equal(notes.begin(), notes.begin() + 5600, notes.begin() + 5600));
    }
    CHECK(h.output("value") != h.output("value", 1));
}
TEST_CASE("garden: punch a new pattern onto the running row even during Hold") {
    ModuleHarness h(stock("garden"));
    h.set("length", 4);
    h.input("clock", 1, clockOf(240));
    h.input("hold", 1, constant(1));
    h.input("data", 1, pulseAt(480));
    h.run(960);
    h.disconnect("data");
    h.run(960);
    CHECK(rises(h.output("gate")) == std::vector<std::int64_t>{480, 1440});
}

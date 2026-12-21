// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Meter Wheel moves the long beat around a seven-tick bar without moving the bar") {
    ModuleHarness h(stock("wheel"));
    h.input("clock", 1, clockOf(200));
    h.set("advance", 1);
    h.run(4200);
    CHECK(rises(h.output("bar")) == std::vector<std::int64_t>{0, 1400, 2800});
    CHECK(rises(h.output("a")) == std::vector<std::int64_t>{0, 2200, 3200});
    CHECK(rises(h.output("b")) == std::vector<std::int64_t>{600, 1400, 3800});
    CHECK(rises(h.output("c")) == std::vector<std::int64_t>{1000, 1800, 2800});
    CHECK(rises(h.output("d")).empty());
    CHECK(rises(h.output("pickup")) ==
          std::vector<std::int64_t>{400, 800, 1200, 1600, 2000, 2600, 3000, 3600, 4000});
    CHECK(h.output("position")[200] == doctest::Approx(0.5));
    CHECK(h.output("position")[400] == 1.0);
    CHECK(h.output("position")[600] == 0.0);
    CHECK(h.output("velocity")[0] > h.output("velocity")[600]);
    CHECK(h.output("velocity")[600] > h.output("velocity")[400]);
    CHECK(h.output("velocity")[400] > h.output("velocity")[200]);
}

TEST_CASE("Meter Wheel skips zero groups and restarts the two voices from their own order") {
    ModuleHarness h(stock("wheel"));
    h.input("clock", 1, clockOf(200));
    h.input("reset", 1, pulseAt(1000));
    h.set("length_a", 1);
    h.set("length_b", 0);
    h.set("length_c", 0);
    h.set("length_d", 2);
    h.modulate("turn", 2, [](int c, std::int64_t) { return double(c); }, 1);
    h.run(1550);
    CHECK(rises(h.output("a")) == std::vector<std::int64_t>{0, 600, 1000});
    CHECK(rises(h.output("a", 1)) == std::vector<std::int64_t>{400, 1400});
    CHECK(rises(h.output("d")) == std::vector<std::int64_t>{200, 800, 1200});
    CHECK(rises(h.output("d", 1)) == std::vector<std::int64_t>{0, 600, 1000});
    CHECK(h.output("position")[0] == 0.0);
    CHECK(h.output("pickup")[0] == 1.0);
}

TEST_CASE("Meter Wheel locates a backwards rotation by song bar index") {
    ModuleHarness h(stock("wheel"), 8000);
    song(h, 120, 7.0);
    h.set("advance", -1);
    h.run(7000);
    CHECK(rises(h.output("beat")) == std::vector<std::int64_t>{0, 2000, 5000});
    CHECK(rises(h.output("c")) == std::vector<std::int64_t>{0});
    CHECK(rises(h.output("a")) == std::vector<std::int64_t>{2000});
    CHECK(rises(h.output("b")) == std::vector<std::int64_t>{5000});
}

TEST_CASE("Meter Wheel honours reset on a song tick rounded up to the next audio frame") {
    ModuleHarness h(stock("wheel"), 8000);
    song(h, 130);
    // The second sixteenth starts at frame 923.0769. A reset on the first
    // frame of the new cell must include its clock edge.
    h.input("reset", 1, pulseAt(924));
    h.runSplit(2000, {7, 15, 12, 49});
    CHECK(rises(h.output("bar")) == std::vector<std::int64_t>{0, 924});
}

TEST_CASE("Meter Wheel starts on a group pickup just beyond an off-grid fractional boundary") {
    ModuleHarness h(stock("wheel"), 8000);
    h.set("length_a", 2);
    h.startAt(924);
    song(h, 130, 924.0 * 130.0 / 60.0 / 8000.0);
    h.run(1000);
    CHECK(rises(h.output("pickup")) == std::vector<std::int64_t>{0});
    CHECK(rises(h.output("beat")) == std::vector<std::int64_t>{923});
}

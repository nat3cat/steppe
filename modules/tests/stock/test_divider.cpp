// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE(
    "Clock Tree composes local offsets in the source's units and gives one input tick of notice") {
    ModuleHarness h(stock("divider"));
    h.input("clock", 1, clockOf(150));
    h.set("route", 2);
    h.set("delay_a", 1);
    h.set("delay_b", 1);
    h.set("delay_c", 2);
    h.run(6200);
    CHECK(rises(h.output("b")) ==
          std::vector<std::int64_t>{450, 1350, 2250, 3150, 4050, 4950, 5850});
    CHECK(rises(h.output("c")) == std::vector<std::int64_t>{2250, 5850});
    CHECK(rises(h.output("cue")) == std::vector<std::int64_t>{2100, 5700});
    CHECK(h.output("progress")[2100] == 1.0);
    CHECK(h.output("progress")[2250] == 0.0);
}

TEST_CASE("Clock Tree branches have independent rates and coincident reset plays step one") {
    ModuleHarness h(stock("divider"));
    h.input("clock", 1, clockOf(150));
    h.input("reset", 1, pulseAt(1350));
    h.set("route", 1);
    h.modulate("div_c", 2, [](int c, std::int64_t) { return c == 1 ? 1.0 : 0.0; }, -2);
    h.run(2600);
    CHECK(rises(h.output("a")) ==
          std::vector<std::int64_t>{0, 300, 600, 900, 1200, 1350, 1650, 1950, 2250, 2550});
    CHECK(rises(h.output("b")) == std::vector<std::int64_t>{0, 900, 1350, 2250});
    CHECK(rises(h.output("c")) == std::vector<std::int64_t>{0, 1200, 1350, 2550});
    CHECK(rises(h.output("c", 1)) == std::vector<std::int64_t>{0, 600, 1200, 1350, 1950, 2550});
}

TEST_CASE("Clock Tree places song sixteenths on a negative pickup and across a mid-step reset") {
    ModuleHarness h(stock("divider"), 8000);
    song(h, 120, -0.375);
    h.input("reset", 1, pulseAt(2700));
    h.run(8000);
    CHECK(rises(h.output("cue")) == std::vector<std::int64_t>{500, 6500});
    CHECK(rises(h.output("c")) == std::vector<std::int64_t>{1500, 3500, 7500});
    CHECK(rises(h.output("b")) == std::vector<std::int64_t>{1500, 3500, 6500});
}

TEST_CASE("Clock Tree retains exact counts at long song positions") {
    ModuleHarness h(stock("divider"), 8000);
    h.set("route", 2);
    h.set("div_a", 32);
    h.set("div_b", 32);
    h.set("div_c", 32);
    song(h, 120, 1073741824.0 - 0.25);
    h.run(1001);
    CHECK(rises(h.output("cue")) == std::vector<std::int64_t>{0});
    CHECK(rises(h.output("c")) == std::vector<std::int64_t>{1000});
}

TEST_CASE("Clock Tree honours reset on a song tick rounded up to the next audio frame") {
    ModuleHarness h(stock("divider"), 8000);
    song(h, 130);
    // The second sixteenth starts at frame 923.0769. A reset on the first
    // frame of the new cell must include its clock edge.
    h.input("reset", 1, pulseAt(924));
    h.runSplit(2000, {7, 15, 12, 49});
    CHECK(rises(h.output("c")) == std::vector<std::int64_t>{0, 924});
}

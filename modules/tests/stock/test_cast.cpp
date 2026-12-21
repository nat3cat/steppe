// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("cast: changing the section admits only new attacks and lets the old section finish") {
    ModuleHarness h(stock("cast"));
    h.set("row_a", 1);
    h.set("row_b", 2);
    h.input("part_1", 3, clockOf(120));
    h.input("part_2", 6, clockOf(120));
    h.input("select", 1, [](int, std::int64_t i) { return i >= 50 ? 1.0 / 3 : 0.0; });
    h.run(200);
    CHECK(h.channels("play_1") == 3);
    CHECK(h.channels("play_2") == 6);
    CHECK(h.channels("play_3") == 1);
    CHECK(h.output("play_1", 2)[99] == 1);
    CHECK(h.output("play_1", 2)[100] == 0);
    CHECK(h.output("play_1", 2)[120] == 0);
    CHECK(h.output("play_2", 5)[99] == 0);
    CHECK(h.output("play_2", 5)[120] == 1);
    CHECK(rises(h.output("change")) == std::vector<std::int64_t>{0, 50});
}
TEST_CASE("cast: latch select on clock and let All audition held gates when Finish is off") {
    ModuleHarness h(stock("cast"));
    h.set("finish", 0);
    h.input("clock", 1, pulseAt(96));
    h.input("all", 1, pulseAt(25));
    h.input("select", 1, [](int, std::int64_t i) { return i >= 10 ? 1.0 : 0.0; });
    h.input("part_4", 1, constant(1));
    h.run(144);
    CHECK(h.output("count")[0] == 0.25);
    CHECK(h.output("count")[25] == 1.0);
    CHECK(h.output("play_4")[25] == 1);
    CHECK(h.output("play_4")[73] == 0);
    CHECK(h.output("play_3")[95] == 0);
    CHECK(h.output("count")[96] == 0.75);
    CHECK(h.output("play_3")[96] == 1);
}

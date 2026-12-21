// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE(
    "kit: evenly aligned note cables, silent gaps, individual accents and a retrigger break") {
    ModuleHarness h(stock("kit"));
    h.set("vary", 0);
    h.set("emphasis", 50);
    h.input("accent", 3, [](int c, std::int64_t) { return 0.5 - c * 0.5; });
    h.input("hit_1", 1, clockOf(192));
    h.input("hit_3", 1, pulseAt(0));
    h.run(320);
    for (auto p : {"pitch", "gate", "velocity"}) CHECK(h.channels(p) == 3);
    CHECK(h.output("pitch")[0] == -2.0);
    CHECK(h.output("pitch", 2)[0] == -1.5);
    CHECK(h.output("velocity")[0] == 1.0);
    CHECK(h.output("velocity", 2)[0] == 0.5);
    CHECK(h.output("together")[0] == doctest::Approx(2.0 / 3));
    CHECK(h.output("together").back() == doctest::Approx(1.0 / 3));
    CHECK(rises(h.output("gate")) == std::vector<std::int64_t>{0, 193});
    CHECK(rises(h.output("gate", 1)).empty());
    CHECK(rises(h.output("any")) == std::vector<std::int64_t>{0, 192});
}
TEST_CASE("kit: reset repeats the same dynamics and zero strength mutes even accented notes") {
    ModuleHarness h(stock("kit"));
    h.input("hit_1", 1, clockOf(160));
    h.input("hit_2", 1, clockOf(240));
    h.input("reset", 1, pulseAt(960));
    h.input("accent", 1, constant(0.1));
    h.set("level_2", 0.0);
    h.set("time", 0);
    h.runSplit(1920, {17, 61, 31});
    CHECK(h.output("velocity")[0] != h.output("velocity")[160]);
    for (int i = 0; i < 960; ++i) CHECK(h.output("velocity")[i] == h.output("velocity")[960 + i]);
    CHECK(peak(h.output("gate", 1)) == 0.0);
    CHECK(h.output("gate")[100] == 0.0);
}

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Arpeggio picks complementary ranks with original velocities from an unsorted chord") {
    ModuleHarness h(stock("arpeggio"));
    h.set("order", 3);
    h.set("accent", 0);
    h.set("length", 2);
    h.input("chord", 4, [](int c, std::int64_t) {
        const int notes[] = {7, 0, 11, 4};
        return notes[c] / 12.0;
    });
    h.input("touch", 4, [](int c, std::int64_t) { return 0.2 + 0.2 * c; });
    h.input("clock", 1, clockOf(200));
    h.input("reset", 1, pulseAt(1000));
    h.run(1300);
    const int up[] = {0, 11, 4, 7, 0, 0, 11};
    const int down[] = {11, 0, 7, 4, 11, 11, 0};
    const double levels[] = {0.4, 0.6, 0.8, 0.2, 0.4, 0.4, 0.6};
    REQUIRE(h.channels("pitch") == 1);
    for (std::size_t j = 0; j < 7; ++j) {
        CHECK(h.output("pitch")[200 * j] * 12.0 == doctest::Approx(up[j]));
        CHECK(h.output("mirror")[200 * j] * 12.0 == doctest::Approx(down[j]));
        CHECK(h.output("velocity")[200 * j] == doctest::Approx(levels[j]));
    }
    CHECK(rises(h.output("cycle")) == std::vector<std::int64_t>{0, 800, 1000});
}

TEST_CASE("Arpeggio retains the full key group through staggered releases until reset") {
    ModuleHarness h(stock("arpeggio"));
    h.set("latch", 1);
    h.set("length", 1);
    h.input("clock", 1, clockOf(200));
    h.input("active", 4, [](int c, std::int64_t n) { return n < 100 + c * 11 ? 1.0 : 0.0; });
    h.input("reset", 1, pulseAt(800));
    h.run(1100);
    CHECK(h.output("pitch")[600] * 12.0 == doctest::Approx(11.0));
    CHECK(rises(h.output("gate")) == std::vector<std::int64_t>{0, 200, 400, 600});
}

TEST_CASE(
    "Arpeggio clocks only at actual song boundaries and clips overlapping notes for Capture") {
    ModuleHarness h(stock("arpeggio"), 8000);
    h.startAt(7);
    h.set("order", 5);
    h.set("length", 300);
    song(h, 120, 0.125);
    h.runSplit(3800, {1, 9, 42, 100});
    CHECK(rises(h.output("gate")) == std::vector<std::int64_t>{500, 1501, 2501, 3501});
    CHECK(h.output("pitch")[2501] == 0.0);
    CHECK(h.output("pitch")[3501] * 12.0 == doctest::Approx(7.0));
    h.transport({});
    h.run(1150);
    CHECK(h.output("gate")[3800] == 0.0);
    CHECK(h.output("gate").back() == 0.0);
}

TEST_CASE("Arpeggio has a one-note route in every order") {
    for (int order = 0; order < 7; ++order) {
        ModuleHarness h(stock("arpeggio"));
        h.set("order", order);
        h.set("rotate", -11);
        h.input("chord", 1, constant(-0.375));
        h.input("clock", 1, clockOf(121));
        h.run(400);
        CHECK(h.output("pitch").back() == -0.375);
        CHECK(h.output("mirror").back() == -0.375);
        CHECK(h.status().outOfRange.load() == 0);
    }
}

TEST_CASE("Arpeggio can catch an already held chord when the player turns on Latch") {
    ModuleHarness h(stock("arpeggio"));
    h.input("active", 4,
            [](int c, std::int64_t n) { return (c == 1 || c == 3) && n < 64 ? 1.0 : 0.0; });
    h.input("clock", 1, pulseAt(100));
    h.run(32);
    h.set("latch", 1);
    h.run(110);
    CHECK(rises(h.output("gate")) == std::vector<std::int64_t>{100});
    CHECK(h.output("pitch")[100] * 12.0 == doctest::Approx(4.0));
}

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE(
    "Event Album folds a recorded phrase, preserving rests, tags and the oldest pitch as an axis") {
    ModuleHarness h(stock("memory"));
    h.set("order", 2);
    h.set("spread", -100);
    h.set("transpose", 12);
    h.input("write", 1, clockOf(160));
    h.input("in", 2, [](int c, std::int64_t n) { return c + static_cast<double>(n / 160) / 12; });
    h.input("mark", 1,
            [](int, std::int64_t n) { return (static_cast<double>(n / 160) - 2.0) * 0.5; });
    h.input("touch", 1, [](int, std::int64_t n) { return n == 160 ? 0.0 : 0.7; });
    h.run(800);
    h.input("freeze", 1, constant(1));
    h.input("clock", 1, clockOf(160));
    h.run(960);
    CHECK(rises(h.output("gate")) == std::vector<std::int64_t>{800, 960, 1280, 1440, 1600});
    CHECK(rises(h.output("start")) == std::vector<std::int64_t>{800, 1600});
    CHECK(h.output("pitch", 1)[800] == 2);
    CHECK(h.output("pitch", 1)[960] == doctest::Approx(2 - 4.0 / 12));
    CHECK(h.output("tag")[960] == 1);
    CHECK(h.output("tag")[1120] == -0.5);
    CHECK(h.output("velocity")[1120] == 0);
    CHECK(h.output("tag")[1280] == 0.5);
    CHECK(h.output("age")[1440] == doctest::Approx(2.0 / 31));
}

TEST_CASE("Event Album keeps the newest 32 events, selects a subrange and clears before writing") {
    ModuleHarness h(stock("memory"));
    h.input("write", 1, clockOf(120));
    h.input("in", 1, [](int, std::int64_t n) { return static_cast<double>(n / 120) * 0.1; });
    h.run(120 * 40);
    h.disconnect("write");
    h.input("clock", 1, clockOf(120));
    h.set("skip", 28);
    h.set("length", 8);
    h.set("order", 3);
    h.run(480);
    const auto& y = h.output("pitch");
    CHECK(y[4800] == doctest::Approx(0.8));
    CHECK(y[4920] == doctest::Approx(1.0));
    CHECK(y[5040] == doctest::Approx(0.9));
    CHECK(y[5160] == doctest::Approx(1.1));
    h.input("pick", 1, constant(1.5));
    h.input("reset", 1, pulseAt(5280));
    h.run(120);
    CHECK(y[5280] == doctest::Approx(1.1));
    h.input("clear", 1, clockOf(120));
    h.run(120);
    CHECK(h.output("gate")[5400] == 0);
    h.set("skip", 0);
    h.input("write", 1, clockOf(120));
    h.run(120);
    CHECK(y[5520] == doctest::Approx(4.6));
    CHECK(h.output("gate")[5520] == 1);
    CHECK(h.output("velocity")[5520] == 0.8);
}

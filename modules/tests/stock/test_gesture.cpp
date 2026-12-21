// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <algorithm>
#include <vector>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

namespace {
void recordLine(ModuleHarness& h, int duration) {
    h.set("join", 0);
    h.input("record", 1, [duration](int, std::int64_t n) { return n < duration ? 1.0 : 0.0; });
    h.input("x_in", 1,
            [duration](int, std::int64_t n) { return n < duration ? n / 1000.0 : -1.0; });
    h.input("y_in", 1,
            [duration](int, std::int64_t n) { return n < duration ? 1.0 - n / 1000.0 : -1.0; });
}
}  // namespace

TEST_CASE("gesture: monitor both axes and loop a take whose length misses the control grid") {
    ModuleHarness h(stock("gesture"));
    recordLine(h, 517);
    h.runSplit(1552, {5, 13, 31, 128});
    CHECK(h.output("x")[516] == doctest::Approx(0.516));
    CHECK(h.output("y")[516] == doctest::Approx(0.484));
    CHECK(h.output("phase")[517] == 0.0);
    CHECK(h.output("phase")[1033] == 1.0);
    for (std::size_t i = 0; i < 517; ++i) {
        REQUIRE(h.output("x")[517 + i] == doctest::Approx(h.output("x")[i]));
        REQUIRE(h.output("y")[1034 + i] == doctest::Approx(h.output("y")[i]));
    }
    const std::vector<std::int64_t> edges = {1034, 1551};
    CHECK(rises(h.output("end")) == edges);
}

TEST_CASE("gesture: reverse at half speed, stop at the start, then rewind") {
    ModuleHarness h(stock("gesture"));
    recordLine(h, 201);
    h.set("play", 2);
    h.set("speed", -50);
    h.input("reset", 1, pulseAt(710));
    h.run(750);
    CHECK(h.output("x")[201] == doctest::Approx(0.2));
    CHECK(h.output("x")[402] == doctest::Approx(0.0995));
    CHECK(h.output("x")[601] == 0.0);
    CHECK(h.output("x")[709] == 0.0);
    CHECK(h.output("x")[710] == doctest::Approx(0.2));
    CHECK(rises(h.output("end")).size() == 1);
}

TEST_CASE("gesture: direct phase scans two short independent captures, even a one-frame tap") {
    ModuleHarness h(stock("gesture"));
    h.input("x_in", 2, [](int c, std::int64_t n) { return c == 0 ? -0.4 : n * 0.1; });
    h.input("record", 2, [](int c, std::int64_t n) { return n <= 10 * c ? 1.0 : 0.0; });
    h.input("scan", 1, [](int, std::int64_t n) { return n < 14 ? 1.0 : 0.25; });
    h.run(20);
    CHECK(h.output("x")[19] == doctest::Approx(-0.4));
    CHECK(h.output("x", 1)[13] == 1);
    CHECK(h.output("x", 1)[14] == doctest::Approx(0.25));
    CHECK(h.status().outOfRange.load() == 0);
}

TEST_CASE(
    "gesture: an overlong gate closes the tape at 16 seconds and leaves the first sample intact") {
    ModuleHarness h(stock("gesture"), 8000);
    h.input("record", 1, constant(1));
    h.input("x_in", 1, [](int, std::int64_t n) { return n == 0 ? 0.75 : 0.0; });
    h.run(128004);
    CHECK(h.output("phase")[127999] == 1);
    CHECK(h.output("x")[128000] == 0.75);
    CHECK(h.status().outOfRange.load() == 0);
    CHECK(h.status().budgetExceeded.load() == 0);
}

TEST_CASE("gesture: bounce reflects at both ends without repeating an endpoint") {
    ModuleHarness h(stock("gesture"));
    recordLine(h, 9);
    h.set("play", 1);
    h.run(28);
    CHECK(h.output("phase")[17] == 1);
    CHECK(h.output("phase")[18] == 0.875);
    CHECK(h.output("phase")[25] == 0);
    CHECK(h.output("phase")[26] == 0.125);
}

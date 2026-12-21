// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE(
    "Memory Chord takes the latest distinct notes, skips octave doubles and preserves attacks") {
    ModuleHarness h(stock("round"));
    h.set("voices", 3);
    h.set("fade", 0);
    h.input("strike", 1, clockOf(150));
    h.input("in", 1, [](int, std::int64_t n) {
        const int line[] = {0, 4, 16, 7};
        return line[n / 150] / 12.0;
    });
    h.input("touch", 1,
            [](int, std::int64_t n) { return 0.2 + 0.2 * static_cast<double>(n / 150); });
    h.run(500);
    CHECK(h.output("ready")[400] == 0.0);
    CHECK(h.output("ready")[450] == 1.0);
    CHECK(h.output("pitch")[451] * 12.0 == doctest::Approx(7.0));
    CHECK(h.output("pitch", 1)[451] * 12.0 == doctest::Approx(16.0));
    CHECK(h.output("velocity", 1)[451] == doctest::Approx(0.6));
    CHECK(h.output("oldest")[451] == 0.0);
    CHECK(h.output("gate", 2)[450] == 1.0);
}

TEST_CASE("Memory Chord separates writing, freezing, transposed recall and reset") {
    ModuleHarness h(stock("round"));
    h.set("voices", 2);
    h.input("strike", 1, clockOf(140));
    h.input("in", 1, [](int, std::int64_t n) { return static_cast<double>(n / 140) * 0.25; });
    h.input("clock", 1, clockOf(280));
    h.input("freeze", 1, [](int, std::int64_t n) { return n >= 200 && n < 620 ? 1.0 : 0.0; });
    h.input("root", 1, [](int, std::int64_t n) { return n < 500 ? 1.0 : 2.0; });
    h.input("reset", 1, pulseAt(840));
    h.run(900);
    CHECK(h.output("ready")[200] == 0.0);
    CHECK(h.output("ready")[281] == 1.0);
    CHECK(h.output("pitch", 1)[281] == doctest::Approx(0.75));
    CHECK(h.output("pitch", 1)[561] == doctest::Approx(1.75));
    CHECK(h.output("ready")[840] == 0.0);
    CHECK(h.output("gate", 1)[841] == 0.0);
    CHECK(h.output("oldest")[840] == 2.0);
}

TEST_CASE("Memory Chord reads a full wrapped history at maximum age and spacing") {
    ModuleHarness h(stock("round"));
    h.set("voices", 8);
    h.set("stride", 8);
    h.set("age", 16);
    h.set("unique", 0);
    h.input("in", 1, [](int, std::int64_t n) { return static_cast<double>(n / 150) / 100.0; });
    h.input("clock", 1, clockOf(150));
    h.runSplit(150 * 101, {3, 11, 111, 200});
    REQUIRE(h.channels("pitch") == 8);
    for (int c = 0; c < 8; ++c)
        CHECK(h.output("pitch", c).back() == doctest::Approx((100 - 16 - 8 * c) / 100.0));
    CHECK(h.output("ready").back() == 1.0);
    CHECK(h.status().outOfRange.load() == 0);
}

TEST_CASE("Memory Chord remembers simultaneous attacks in channel order as voices return") {
    ModuleHarness h(stock("round"));
    h.set("voices", 3);
    h.input("in", 2, [](int c, std::int64_t) { return c * 0.25; });
    h.input("strike", 2, constant(1.0));
    h.run(32);
    h.input("in", 1, constant(0.0));
    h.input("strike", 1, constant(0.0));
    h.run(32);
    h.input("in", 2, constant(0.5));
    h.input("strike", 2, [](int c, std::int64_t) { return c; });
    h.run(32);
    CHECK(h.output("pitch", 0)[0] == 0.0);
    CHECK(h.output("pitch", 1)[0] == 0.25);
    CHECK(h.output("pitch", 0)[65] == 0.5);
    CHECK(h.output("pitch", 1)[65] == 0.0);
    CHECK(h.output("pitch", 2)[65] == 0.25);
    CHECK(h.output("ready")[65] == 1.0);
}

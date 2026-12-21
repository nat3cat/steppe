// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE(
    "Guided Walk lands on time, bounds every leap and lets each voice push against the route") {
    ModuleHarness h(stock("walk"));
    h.set("length", 13);
    h.set("from", -5);
    h.set("to", 10);
    h.set("leap", 3);
    h.set("room", 4);
    h.input("clock", 1, clockOf(180));
    h.input("steer", 3, [](int c, std::int64_t) { return c - 1.0; });
    h.run(26 * 180);
    CHECK(rises(h.output("start")) == std::vector<std::int64_t>{0, 2340});
    CHECK(rises(h.output("land")) == std::vector<std::int64_t>{2160, 4500});
    CHECK(h.output("pitch", 0)[180] < h.output("pitch", 2)[180]);
    for (int c = 0; c < 3; ++c) {
        const auto& notes = h.output("pitch", c);
        for (std::size_t k = 0; k < 26; ++k) {
            auto i = k * 180;
            double semitones = 12 * notes[i];
            CHECK(semitones >= -9.0);
            CHECK(semitones <= 14.0);
            if (k > 0) CHECK(std::abs(notes[i] - notes[i - 180]) <= 3.00001 / 12);
            CHECK(12 * h.output("target", c)[i] == doctest::Approx(k < 13 ? 10.0 : -5.0));
        }
        CHECK(12 * notes[2160] == doctest::Approx(10));
        CHECK(12 * notes[4500] == doctest::Approx(-5));
        CHECK(h.output("offset", c)[4500] == 0.0);
        CHECK(h.output("progress", c)[4500] == 1.0);
    }
}

TEST_CASE(
    "Guided Walk uses the minimum necessary leap and latches the plan and base at departure") {
    ModuleHarness h(stock("walk"));
    h.set("length", 4);
    h.set("leap", 1);
    h.set("from", -12);
    h.set("to", 12);
    h.input("clock", 1, clockOf(160));
    h.input("root", 1, [](int, std::int64_t n) { return n < 160 ? 0.0 : 1.0; });
    h.run(160);
    h.set("length", 2);
    h.run(960);
    const auto& notes = h.output("pitch");
    CHECK(notes[0] == -1);
    CHECK(notes[160] == doctest::Approx(-1.0 / 3));
    CHECK(notes[320] == doctest::Approx(1.0 / 3));
    CHECK(notes[480] == 1);
    CHECK(notes[640] == 2);
    CHECK(notes[800] == 0);
    CHECK(h.output("land")[800] == 1);
}

TEST_CASE("Guided Walk can replay a seeded excursion or pull it straight") {
    ModuleHarness h(stock("walk"));
    h.input("clock", 1, clockOf(200));
    h.input("reset", 1, pulseAt(3200));
    h.run(6400);
    const auto& notes = h.output("pitch");
    CHECK(std::equal(notes.begin(), notes.begin() + 3200, notes.begin() + 3200));
    h.set("pull", 100);
    h.set("shuttle", 0);
    h.set("length", 8);
    h.run(1600);
    for (std::size_t k = 0; k < 8; ++k) CHECK(notes[6400 + 200 * k] == doctest::Approx(k / 12.0));
}

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Motif Book develops a theme through echoes, inversion and a rest at the cadence") {
    ModuleHarness h(stock("motifs"));
    h.input("clock", 1, clockOf(150));
    h.run(150 * 33);
    constexpr std::array<int, 32> notes = {0, 2, 7, 5, 0, 2,  0,  2,  5, 7, 12, 10, 5, 7, 2, 0,
                                           0, 2, 7, 5, 0, -2, -7, -5, 0, 0, 7,  7,  7, 2, 0, 0};
    for (std::size_t j = 0; j < notes.size(); ++j) {
        CAPTURE(j);
        CHECK(h.output("pitch")[150 * j] == doctest::Approx(notes[j] / 12.0));
        CHECK(h.output("theme")[150 * j] == doctest::Approx(notes[j % 4] / 12.0));
        bool rest = j == 25 || j == 27 || j == 31;
        CHECK(h.output("gate")[150 * j] == (rest ? 0 : 1));
    }
    CHECK(h.output("velocity")[150 * 6] < h.output("velocity")[150 * 4]);
    CHECK(rises(h.output("start")) == std::vector<std::int64_t>{0, 4800});
    CHECK(rises(h.output("phrase")).size() == 9);
}

TEST_CASE(
    "Motif Book selects cards only on boundaries and keeps playing its inner theme in silence") {
    ModuleHarness h(stock("motifs"));
    h.set("length", 2);
    h.set("card_2", 8);
    h.input("clock", 1, clockOf(160));
    h.input("select", 2, [](int c, std::int64_t n) { return c == 0 && n >= 160 ? 1.0 : 0.0; });
    h.input("root", 2, [](int c, std::int64_t) { return -0.5 * c; });
    h.run(8 * 160);
    CHECK(rises(h.output("gate")).size() == 4);
    CHECK(rises(h.output("gate", 1)).size() == 8);
    CHECK(h.output("position")[480] == 0);
    CHECK(h.output("position")[640] == 1);
    CHECK(h.output("theme")[960] == doctest::Approx(7.0 / 12));
    CHECK(h.output("pitch", 1)[960] == doctest::Approx(1.0 / 12));
    CHECK(h.output("velocity")[960] == 0);
}

TEST_CASE("Motif Book holds complete passes and resets before a new phrase") {
    ModuleHarness h(stock("motifs"));
    h.set("length", 2);
    h.set("repeats", 2);
    h.set("card_2", 5);
    h.input("clock", 1, clockOf(200));
    h.input("hold", 1, pulseAt(1600));
    h.input("reset", 1, pulseAt(2800));
    h.run(3100);
    CHECK(h.output("position")[1600] == 0);
    CHECK(h.output("position")[2400] == 1);
    CHECK(h.output("pitch")[2600] == doctest::Approx(2.0 / 12));
    CHECK(h.output("position")[2800] == 0);
    CHECK(rises(h.output("start")) == std::vector<std::int64_t>{0, 2800});
}

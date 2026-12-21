// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("CV Loom snakes through a cropped rectangle and reads a transposed twin") {
    ModuleHarness h(stock("loom"));
    h.set("columns", 3);
    h.set("rows", 2);
    h.set("snake", 1);
    h.input("clock", 1, clockOf(160));
    h.run(1050);
    CHECK(rises(h.output("seam")) == std::vector<std::int64_t>{0, 480, 960});
    CHECK(h.output("cv")[0] == -0.8);
    CHECK(h.output("cv")[320] == 0.3);
    CHECK(h.output("mirror")[320] == 0);
    CHECK(h.output("cv")[480] == -0.5);
    CHECK(h.output("x")[480] == 1);
    CHECK(h.output("y")[480] == 1);
    CHECK(h.output("cv")[800] == 0.9);
    CHECK(h.output("cv")[960] == -0.8);
}

TEST_CASE("CV Loom handles independent row clocks, sliding voices and simultaneous reset") {
    ModuleHarness h(stock("loom"));
    h.input("clock", 1, clockOf(180));
    h.input("weft", 1, clockOf(300));
    h.input("reset", 1, pulseAt(900));
    h.input("slide_x", 2, [](int c, std::int64_t) { return 0.5 * c; });
    h.input("slide_y", 2, [](int c, std::int64_t) { return -0.5 * c; });
    h.run(1050);
    CHECK(h.output("cv")[180] == 0.2);
    CHECK(h.output("cv")[300] == 0.0);
    CHECK(h.output("cv")[720] == 0.0);
    CHECK(h.output("cv")[900] == -0.8);
    CHECK(h.output("cv", 1)[900] == doctest::Approx((-0.8 + 0.2 + 0.4 + 0.7) * 0.25));
    CHECK(h.output("mirror", 1)[900] == doctest::Approx((-0.8 + 0.9 + 0.8 + 0.25) * 0.25));
    h.set("rows", 1);
    h.set("columns", 1);
    h.run(300);
    CHECK(h.output("cv", 1).back() == -0.8);
    CHECK(h.output("x").back() == 0.0);
}

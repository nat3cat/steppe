// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Ratio Lattice flips a pure major triad to its pure minor neighbour") {
    ModuleHarness h(stock("lattice"));
    h.input("flip", 1, [](int, std::int64_t n) { return n >= 80 && n < 160 ? 1.0 : 0.0; });
    h.run(210);
    CHECK(h.channels("pitch") == 3);
    CHECK(h.channels("tonic") == 1);
    CHECK(std::exp2(h.output("pitch", 1)[0]) == doctest::Approx(5.0 / 4.0));
    CHECK(std::exp2(h.output("pitch", 1)[80]) == doctest::Approx(6.0 / 5.0));
    CHECK(std::exp2(h.output("pitch", 2)[80]) == doctest::Approx(3.0 / 2.0));
    CHECK(rises(h.output("gate", 1)) == std::vector<std::int64_t>{0, 80, 160});
}

TEST_CASE("Ratio Lattice combines signed powers before octave placement and temperament") {
    ModuleHarness h(stock("lattice"));
    h.set("column", -2);
    h.set("row", 1);
    h.set("range", 2);
    h.run(1);
    CHECK(std::exp2(h.output("tonic")[0]) == doctest::Approx(5.0 / 9.0));
    h.set("range", 1);
    h.run(1);
    CHECK(std::exp2(h.output("tonic")[1]) == doctest::Approx(10.0 / 9.0));
    h.set("temper", 100);
    h.run(1);
    CHECK(h.output("tonic")[2] * 12.0 == doctest::Approx(2.0));
    CHECK(h.output("pitch", 1)[2] * 12.0 == doctest::Approx(6.0));
    CHECK(h.output("pitch", 2)[2] * 12.0 == doctest::Approx(9.0));
}

TEST_CASE("Ratio Lattice samples the position, colour and three touches together on Strike") {
    ModuleHarness h(stock("lattice"));
    h.input("strike", 1, clockOf(150));
    h.input("flip", 1, [](int, std::int64_t n) { return n >= 50 ? 1.0 : 0.0; });
    h.input("touch", 3, [](int c, std::int64_t n) { return (n >= 50 ? 0.4 : 0.2) + c * 0.1; });
    h.modulate("column", 1, [](int, std::int64_t n) { return n >= 50 ? 1.0 : 0.0; }, 1.0);
    h.run(180);
    CHECK(h.output("tonic")[90] == 0.0);
    CHECK(h.output("velocity", 2)[90] == doctest::Approx(0.4));
    CHECK(std::exp2(h.output("tonic")[150]) == doctest::Approx(0.75));
    CHECK(std::exp2(h.output("pitch", 1)[150]) == doctest::Approx(0.9));
    CHECK(h.output("velocity", 2)[150] == doctest::Approx(0.6));
}

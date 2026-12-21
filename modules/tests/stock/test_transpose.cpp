// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Transpose adds exact ratios to equal intervals and supplies the reciprocal") {
    ModuleHarness h(stock("transpose"));
    h.set("numerator", 7);
    h.set("denominator", 4);
    h.set("octave", -1);
    h.set("semi", 3);
    h.set("fine", -12.5);
    h.input("in", 2, [](int c, std::int64_t) { return c - 0.25; });
    h.run(1);
    const double d = std::log2(7.0 / 4.0) - 1.0 + 3.0 / 12.0 - 12.5 / 1200.0;
    for (int c = 0; c < 2; ++c) {
        CHECK(h.output("pitch", c)[0] == doctest::Approx(c - 0.25 + d));
        CHECK(h.output("inverse", c)[0] == doctest::Approx(c - 0.25 - d));
        CHECK(h.output("interval", c)[0] == doctest::Approx(d));
    }
}

TEST_CASE("Transpose remembers the reference on an attack and locks only the moving interval") {
    ModuleHarness h(stock("transpose"));
    h.set("lock", 1);
    h.set("follow", -50);
    h.input("reference", 1, [](int, std::int64_t n) { return n < 40 ? 0.75 : 0.25; });
    h.input("anchor", 1, pulseAt(0));
    h.input("strike", 1, clockOf(140));
    h.input("in", 1, [](int, std::int64_t n) { return n < 80 ? 0.0 : 0.1; });
    h.runSplit(200, {1, 17, 65});
    CHECK(h.output("interval")[0] == 0.0);
    CHECK(h.output("interval")[60] == 0.0);
    CHECK(h.output("pitch")[90] == doctest::Approx(0.1));
    CHECK(h.output("pitch")[140] == doctest::Approx(0.35));
    CHECK(rises(h.output("gate")) == std::vector<std::int64_t>{0, 140});
}

TEST_CASE("Transpose builds a separately tuned interval per modulation channel") {
    ModuleHarness h(stock("transpose"), 44100);
    h.modulate("numerator", 4, [](int c, std::int64_t n) { return (n < 100 ? 0.0 : 1.0) + c; }, 1);
    h.run(180);
    CHECK(h.channels("pitch") == 4);
    for (int c = 0; c < 4; ++c) {
        CHECK(std::exp2(h.output("pitch", c)[0]) == doctest::Approx(1 + c));
        CHECK(std::exp2(h.output("pitch", c)[100]) == doctest::Approx(2 + c));
    }
    CHECK(h.output("gate")[44] == 1.0);
    CHECK(h.output("gate")[45] == 0.0);
    CHECK(rises(h.output("gate")) == std::vector<std::int64_t>{0, 100});
}

TEST_CASE("Transpose samples a fresh locked interval on a returning channel") {
    ModuleHarness h(stock("transpose"));
    h.set("lock", 1);
    h.input("reference", 2, constant(-0.25));
    h.input("strike", 2, constant(1.0));
    h.run(32);
    h.input("reference", 1, constant(0.0));
    h.input("strike", 1, constant(1.0));
    h.run(32);
    h.input("reference", 2, constant(0.25));
    h.input("strike", 2, constant(1.0));
    h.run(32);
    CHECK(h.output("pitch", 0)[64] == -0.25);
    CHECK(h.output("pitch", 1)[64] == 0.25);
}

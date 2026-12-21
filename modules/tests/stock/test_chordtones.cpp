// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Chord Pull gives a suspension a distinct second attack and keeps the first velocity") {
    ModuleHarness h(stock("chordtones"));
    h.input("in", 1, [](int, std::int64_t n) { return n < 10 ? 5.0 / 12.0 : 1.0; });
    h.input("touch", 1, [](int, std::int64_t n) { return n < 10 ? 0.35 : 0.95; });
    h.input("strike", 1, clockOf(190));
    h.input("resolve", 1, pulseAt(51));
    h.input("chord", 3, [](int c, std::int64_t) {
        return (c == 0 ? 0.0 : c == 1 ? 4.0 : 7.0) / 12.0;
    });
    h.run(150);
    CHECK(h.channels("pitch") == 1);
    CHECK(h.output("pitch")[50] == doctest::Approx(5.0 / 12.0));
    CHECK(h.output("interval")[0] == doctest::Approx(-1.0 / 12.0));
    CHECK(rises(h.output("gate")) == std::vector<std::int64_t>{0, 52});
    CHECK(h.output("pitch")[52] == doctest::Approx(4.0 / 12.0));
    CHECK(h.output("velocity")[52] == 0.35);
    CHECK(h.output("inside")[52] == 0.0);
    CHECK(h.output("gate")[100] == 0.0);
}

TEST_CASE("Chord Pull separates melody channels, held voices, octave folding and exact registers") {
    ModuleHarness h(stock("chordtones"));
    const double third = std::log2(1.25);
    h.input("chord", 3, [third](int c, std::int64_t) {
        return c == 1 ? third : c == 0 ? 0.0 : -1.0;
    });
    h.input("active", 3, [](int c, std::int64_t n) { return c == 1 && n < 20 ? 1.0 : 0.0; });
    h.input("in", 2, [third](int c, std::int64_t) { return (c == 0 ? -1.0 : 2.0) + third + 0.01; });
    h.run(5);
    CHECK(h.channels("gate") == 2);
    for (int c = 0; c < 2; ++c) {
        CHECK(h.output("pitch", c)[0] == doctest::Approx((c == 0 ? -1.0 : 2.0) + third));
        CHECK(h.output("inside", c)[0] == 1.0);
    }
    h.set("voiced", 1);
    h.run(30);
    CHECK(h.output("pitch")[5] == doctest::Approx(third));
    CHECK(h.output("pitch", 1)[5] == doctest::Approx(third));
    CHECK(h.output("inside", 1)[5] == 0.0);
    CHECK(h.output("gate")[20] == 0.0);
    CHECK(h.output("inside")[20] == 0.0);
}

TEST_CASE("Chord Pull chooses a direction per voice and can leave some of a bend") {
    ModuleHarness h(stock("chordtones"));
    h.input("in", 3, constant(2.0 / 12.0));
    h.modulate("aim", 3, [](int c, std::int64_t) { return c; }, 1);
    h.set("pull", 50);
    h.run(1);
    CHECK(h.output("pitch")[0] * 12.0 == doctest::Approx(3.0));
    CHECK(h.output("pitch", 1)[0] * 12.0 == doctest::Approx(1.0));
    CHECK(h.output("pitch", 2)[0] * 12.0 == doctest::Approx(3.0));
}

TEST_CASE("Chord Pull treats a returning melody voice as a fresh key press") {
    ModuleHarness h(stock("chordtones"));
    h.input("in", 2, constant(4.0 / 12.0));
    h.input("strike", 2, constant(1.0));
    h.run(32);
    h.input("in", 1, constant(0.0));
    h.input("strike", 1, constant(0.0));
    h.run(32);
    h.input("in", 2, constant(8.0 / 12.0));
    h.input("strike", 2, constant(1.0));
    h.run(1);
    CHECK(h.output("pitch", 1)[64] * 12.0 == doctest::Approx(7.0));
    CHECK(h.output("gate", 1)[64] == 1.0);
}

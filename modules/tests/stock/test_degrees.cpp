// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Degree Stack hangs diatonic parts below a soprano without changing her attacks") {
    ModuleHarness h(stock("degrees"));
    h.set("voices", 4);
    h.set("place", 6);
    h.set("tilt", 50);
    h.input("in", 1, [](int, std::int64_t n) { return n < 50 ? 0.0 : 2.0 / 12.0; });
    h.input("strike", 1, clockOf(140));
    h.run(150);
    REQUIRE(h.channels("pitch") == 4);
    const int first[] = {-10, -7, -3, 0};
    const int second[] = {-8, -5, -1, 2};
    for (int c = 0; c < 4; ++c) {
        CHECK(h.output("pitch", c)[90] * 12.0 == doctest::Approx(first[c]));
        CHECK(h.output("pitch", c)[140] * 12.0 == doctest::Approx(second[c]));
        CHECK(rises(h.output("gate", c)) == std::vector<std::int64_t>{0, 140});
    }
    CHECK(h.output("velocity")[0] == doctest::Approx(0.4));
    CHECK(h.output("velocity", 3)[0] == doctest::Approx(0.8));
    CHECK(h.output("lead")[140] == h.output("pitch", 3)[140]);
}

TEST_CASE("Degree Stack keeps microtonal intervals and counts octave doubles once") {
    ModuleHarness h(stock("degrees"));
    h.input("scale", 4, [](int c, std::int64_t) {
        return c == 0 ? std::log2(1.5) : c == 1 ? 1.0 : c == 2 ? std::log2(1.25) : 0.0;
    });
    h.set("stride", 1);
    h.set("shift", -1);
    h.run(1);
    CHECK(h.output("pitch")[0] == doctest::Approx(std::log2(1.5) - 1.0));
    CHECK(h.output("pitch", 1)[0] == 0.0);
    CHECK(h.output("pitch", 2)[0] == doctest::Approx(std::log2(1.25)));
}

TEST_CASE("Degree Stack changes width on the same grid edge after an off-grid start") {
    ModuleHarness h(stock("degrees"));
    h.startAt(13);
    h.modulate("voices", 1, [](int, std::int64_t n) { return n >= 3 ? 1.0 : 0.0; }, 3.0);
    h.runSplit(19, {1, 2, 10});
    CHECK(h.channels("gate") == 3);
    h.run(2);
    CHECK(h.channels("gate") == 6);
    CHECK(h.output("gate", 5)[19] == 0.0);
    CHECK(h.output("gate", 5)[20] == 1.0);
    CHECK(h.output("pitch", 5)[20] * 12.0 == doctest::Approx(17.0));
}

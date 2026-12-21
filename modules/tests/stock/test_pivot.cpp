// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Triad Moves changes just one part at a time and lets its neighbours ring") {
    ModuleHarness h(stock("pivot"));
    h.input("clock", 1, pulseAt(0));
    h.input("reset", 1, pulseAt(0));
    h.input("parallel", 1, pulseAt(120));
    h.input("relative", 1, pulseAt(240));
    h.input("exchange", 1, pulseAt(360));
    h.input("touch", 1, [](int, std::int64_t n) { return n < 120 ? 0.8 : 0.45; });
    h.run(480);
    const int triads[][3] = {{0, 4, 7}, {0, 3, 7}, {-2, 3, 7}, {-2, 2, 7}};
    const int keys[] = {0, 0, 3, 7};
    for (int j = 0; j < 4; ++j) {
        const auto at = static_cast<std::size_t>(j * 120);
        CHECK(h.output("tonic")[at] * 12.0 == doctest::Approx(keys[j]));
        CHECK(h.output("minor")[at] == (j % 2));
        for (int c = 0; c < 3; ++c)
            CHECK(h.output("pitch", c)[at] * 12.0 == doctest::Approx(triads[j][c]));
    }
    CHECK(rises(h.output("gate", 0)) == std::vector<std::int64_t>{0, 241});
    CHECK(rises(h.output("gate", 1)) == std::vector<std::int64_t>{0, 121, 361});
    CHECK(rises(h.output("gate", 2)) == std::vector<std::int64_t>{0});
    CHECK(rises(h.output("moved", 0)) == std::vector<std::int64_t>{0, 240});
    CHECK(h.output("velocity", 0)[130] == 0.8);
    CHECK(h.output("velocity", 1)[130] == 0.45);
}

TEST_CASE("Triad Moves composes gate gestures, resets on the beat and keeps a bounded register") {
    ModuleHarness h(stock("pivot"));
    h.input("clock", 1, clockOf(128));
    h.input("parallel", 1, pulseAt(128));
    h.input("reset", 1, pulseAt(256));
    h.modulate(
        "move", 1,
        [](int, std::int64_t n) { return n < 256 ? 0.0 : static_cast<double>((n / 128) % 3 - 1); },
        1);
    h.runSplit(128 * 128, {1, 19, 4, 8});
    CHECK(h.output("tonic")[128] * 12.0 == doctest::Approx(9.0));
    CHECK(h.output("minor")[128] == 0.0);
    CHECK(h.output("tonic")[256] == 0.0);
    CHECK(h.output("minor")[256] == 0.0);
    int errors = 0;
    for (std::size_t n = 0; n < 128 * 128; n += 128) {
        const int key = static_cast<int>(std::round(h.output("tonic")[n] * 12.0));
        const int third = h.output("minor")[n] > 0.0 ? 3 : 4;
        int mask = 0;
        for (int c = 0; c < 3; ++c) {
            const double v = h.output("pitch", c)[n];
            if (std::abs(v) > 1.0) ++errors;
            const int k = static_cast<int>(std::round(v * 12.0));
            mask |= 1 << ((k - key + 24) % 12);
        }
        if (mask != (1 | (1 << third) | (1 << 7))) ++errors;
    }
    CHECK(errors == 0);
}

TEST_CASE("Triad Moves measures articulation in milliseconds independently of the clock") {
    ModuleHarness h(stock("pivot"), 8000.0);
    h.set("length", 5);
    h.input("clock", 1, pulseAt(4));
    h.run(52);
    CHECK(h.output("gate")[3] == 0.0);
    CHECK(h.output("gate")[43] == 1.0);
    CHECK(h.output("gate")[44] == 0.0);
    CHECK(h.output("moved")[11] == 1.0);
    CHECK(h.output("moved")[12] == 0.0);
}

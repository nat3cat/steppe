// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Hocket hands a melody back and forth, even with overlapping note lengths") {
    ModuleHarness h(stock("hocket"));
    h.input("chord", 1, [](int, std::int64_t n) { return static_cast<double>(n / 200) / 12.0; });
    h.input("active", 1, clockOf(200));
    h.input("reset", 1, pulseAt(600));
    h.set("balance", -50);
    h.run(1000);
    CHECK(rises(h.output("gate")) == std::vector<std::int64_t>{0, 400, 601});
    CHECK(rises(h.output("reply")) == std::vector<std::int64_t>{200, 800});
    CHECK(h.output("pitch")[800] * 12.0 == doctest::Approx(4.0));
    CHECK(h.output("velocity")[200] == doctest::Approx(0.4));
    CHECK(h.output("velocity")[601] == doctest::Approx(0.8));
}

TEST_CASE("Hocket divides by pitch rank and never doubles or loses a held note") {
    for (int style = 0; style < 5; ++style) {
        ModuleHarness h(stock("hocket"));
        h.set("style", style);
        h.set("length", 1);
        h.input("clock", 1, clockOf(150));
        h.input("chord", 5, [](int c, std::int64_t) {
            const int keys[] = {7, 0, 4, 11, 9};
            return keys[c] / 12.0;
        });
        h.input("active", 5, [](int c, std::int64_t) { return c == 4 ? 0.0 : 1.0; });
        h.run(650);
        for (std::size_t n = 0; n <= 600; n += 150) {
            for (int c = 0; c < 5; ++c)
                CHECK(h.output("gate", c)[n] + h.output("reply", c)[n] == (c == 4 ? 0.0 : 1.0));
        }
        if (style == 0) {
            CHECK(h.output("gate", 1)[0] == 1.0);
            CHECK(h.output("gate", 2)[0] == 0.0);
            CHECK(h.output("gate", 0)[0] == 1.0);
            CHECK(h.output("reply", 1)[150] == 1.0);
        }
        if (style == 2) {
            const int sorted[] = {1, 2, 0, 3};
            for (std::size_t j = 0; j < 4; ++j) CHECK(h.output("gate", sorted[j])[150 * j] == 1.0);
        }
    }
}

TEST_CASE("Hocket counts sounding strokes and rests do not consume a turn") {
    ModuleHarness h(stock("hocket"));
    h.set("stay", 2);
    h.set("length", 1);
    h.input("clock", 1, clockOf(150));
    h.input("active", 1, [](int, std::int64_t n) { return n < 100 || n > 200 ? 1.0 : 0.0; });
    h.run(850);
    CHECK(rises(h.output("pass")) == std::vector<std::int64_t>{0, 450, 750});
}

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("capacitor: kOhm times nF gives the charging time in microseconds at any sample rate") {
    for (int rate : {8000, 44100, 96000, 384000}) {
        ModuleHarness h(stock("capacitor"), rate);
        h.set("resistance", 100);
        h.set("capacitance", 100);
        h.input("in", 1, constant(1));
        h.run(rate / 100);
        CHECK(h.output("dc").back() == doctest::Approx(1.0 - std::exp(-1.0)).epsilon(1e-10));
        CHECK(h.output("ac").back() == doctest::Approx(std::exp(-1.0)).epsilon(1e-10));
    }
}
TEST_CASE("capacitor: a drain shunts one channel until its gate falls below the low threshold") {
    ModuleHarness h(stock("capacitor"));
    h.input("in", 1, constant(0.75));
    h.input("drain", 2, [](int c, std::int64_t n) {
        return c == 1 && n >= 64 && n < 120 ? (n == 64 ? 0.6 : 0.35) : 0.0;
    });
    h.run(144);
    CHECK(h.output("dc", 1)[63] > 0.2);
    CHECK(h.output("dc", 1)[119] == 0.0);
    CHECK(h.output("dc", 1)[120] == h.output("dc")[0]);
    CHECK(h.output("dc")[120] > 0.4);
    for (int c = 0; c < 2; ++c)
        for (std::size_t n = 0; n < 144; ++n)
            CHECK(h.output("dc", c)[n] + h.output("ac", c)[n] == doctest::Approx(0.75));
}

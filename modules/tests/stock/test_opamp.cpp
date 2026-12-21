// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("opamp: hard slew in volts per millisecond, followed by a moving rail") {
    for (int rate : {16000, 48000, 192000}) {
        ModuleHarness h(stock("opamp"), rate);
        h.set("slew", 0.5);
        h.set("gain", 20);
        h.input("in", 1, constant(1));
        h.input("rail", 2, [](int c, std::int64_t) { return c == 0 ? 1.0 : 0.25; });
        h.run(rate / 1000);
        CHECK(h.output("out").back() == doctest::Approx(0.5));
        CHECK(h.output("out", 1).back() == doctest::Approx(0.25));
        CHECK(h.output("error", 1).back() == doctest::Approx(0.975));
        CHECK(h.output("clip").back() == 0);
        CHECK(h.output("clip", 1).back() == 1);
    }
}
TEST_CASE("opamp: common input cancellation and asymmetric rails") {
    ModuleHarness h(stock("opamp"));
    h.set("split", 25);
    h.set("gain", 24);
    h.input("in", 1, constant(0.5));
    h.input("minus", 3, [](int c, std::int64_t) { return 0.5 * c; });
    h.run(128);
    CHECK(h.output("out").back() == 1.25);
    CHECK(peak(h.output("out", 1)) == 0);
    CHECK(h.output("out", 2).back() == -0.75);
}

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("accumulator: fractional steps, wrap and simultaneous reset") {
    ModuleHarness h(stock("accumulator"));
    h.set("speed", 0.25);
    h.input("clock", 1, clockOf(240));
    h.input("reset", 1, pulseAt(480));
    h.run(1500);
    CHECK(h.output("out")[0] == 0.25);
    CHECK(h.output("out")[479] == 0.5);
    CHECK(h.output("out")[480] == 0.25);
    CHECK(h.output("out")[1200] == 0);
    CHECK(rises(h.output("carry")) == std::vector<std::int64_t>{1200});
}
TEST_CASE("accumulator: normalized backward travel, hard stops and discrete leakage") {
    ModuleHarness h(stock("accumulator"));
    h.set("speed", -0.25);
    h.set("bipolar", 1);
    h.set("leak", 50);
    h.set("wrap_mode", 0);
    h.input("clock", 1, clockOf(150));
    h.input("in", 2, [](int c, std::int64_t) { return 1 + 3.0 * c; });
    h.run(600);
    CHECK(h.output("phase")[150] == doctest::Approx(0.3125));
    CHECK(h.output("out", 1).back() == -1);
    CHECK(rises(h.output("carry", 1)).size() == 1);
}
TEST_CASE("accumulator: integration speed is in seconds and signed wrapping works") {
    ModuleHarness h(stock("accumulator"), 16000);
    h.set("speed", -1);
    h.run(4000);
    CHECK(h.output("out").back() == doctest::Approx(0.75));
    CHECK(h.output("carry")[0] == 1);
}

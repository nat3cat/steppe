// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("stereo: encoder taps stay pre-insert and mid-side decoding is reversible") {
    ModuleHarness h(stock("stereo"));
    h.input("in_l", 1, constant(0.75));
    h.input("in_r", 1, constant(-0.25));
    h.run(1);
    CHECK(h.output("left")[0] == 0.75);
    CHECK(h.output("right")[0] == -0.25);
    h.input("mid_in", 1, constant(-0.125));
    h.run(1);
    CHECK(h.output("mid")[1] == 0.25);
    CHECK(h.output("side")[1] == 0.5);
    CHECK(h.output("left")[1] == 0.375);
    CHECK(h.output("right")[1] == -0.625);
}
TEST_CASE("stereo: mono normal and per-voice polarity") {
    ModuleHarness h(stock("stereo"));
    h.input("in_l", 1, constant(0.25));
    h.modulate("width", 2, [](int c, std::int64_t) { return -2.0 * c; }, 100);
    h.run(1);
    CHECK(h.output("side", 1)[0] == 0);
    h.input("in_r", 1, constant(0));
    h.run(1);
    CHECK(h.output("right", 1)[1] == 0.25);
    CHECK(h.output("left", 1)[1] == 0.0);
}

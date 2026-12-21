// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("crosspoint: identity at insertion and signed, polyphonic columns") {
    ModuleHarness h(stock("crosspoint"));
    h.input("row_a", 1, constant(0.8));
    h.input("row_c", 1, constant(0.25));
    h.modulate("c1", 2, [](int c, std::int64_t) { return c == 1 ? -1.0 : 0.0; }, 100);
    h.run(32);
    CHECK(h.output("out_1").back() == 0.8);
    CHECK(h.output("out_1", 1).back() == doctest::Approx(0.55));
    CHECK(h.output("out_3", 1).back() == 0.25);
    CHECK(peak(h.output("out_2")) == 0);
}
TEST_CASE(
    "crosspoint: normalization uses absolute weights per column and preserves a quiet route") {
    ModuleHarness h(stock("crosspoint"));
    h.set("normalize", 1);
    h.set("a2", -100);
    h.set("b2", 50);
    h.set("a1", 20);
    h.input("row_a", 1, constant(1));
    h.input("row_b", 1, constant(-1));
    h.run(8);
    CHECK(h.output("out_1")[0] == doctest::Approx(0.2));
    CHECK(h.output("out_2")[0] == doctest::Approx(-1));
}

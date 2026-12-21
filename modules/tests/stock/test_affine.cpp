// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("affine: offset comes after scaling, including for unpatched rows") {
    ModuleHarness h(stock("affine"));
    h.set("gain_a", -200);
    h.set("bias_a", 1);
    h.set("gain_b", 50);
    h.set("bias_b", -0.5);
    h.input("a", 1, constant(0.75));
    h.run(64);
    CHECK(h.output("out_a")[0] == -0.5);
    CHECK(h.output("out_b")[0] == -0.5);
    CHECK(h.output("sum")[0] == -1.0);
    CHECK(h.output("difference")[0] == 0);
}
TEST_CASE("affine: a poly control cable fans out an unbounded mono signal") {
    ModuleHarness h(stock("affine"));
    h.input("b", 1, constant(3));
    h.modulate("gain_b", 4, [](int c, std::int64_t) { return 0.25 * c; }, 400);
    h.run(2);
    CHECK(h.channels("out_b") == 4);
    CHECK(h.output("difference", 3)[1] == -12);
}

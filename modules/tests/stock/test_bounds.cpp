// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("bounds: clipping, periodic and reflected maps have distinct boundary values") {
    ModuleHarness h(stock("bounds"));
    h.input("in", 4, [](int c, std::int64_t) { return -1.5 + c * 1.25; });
    h.run(1);
    CHECK(h.output("out")[0] == 0);
    CHECK(h.output("cycle")[0] == 0.75);
    CHECK(h.output("bounce")[0] == 0.25);
    CHECK(h.output("inside")[0] == 0);
    CHECK(h.output("out", 2)[0] == 1);
    CHECK(h.output("cycle", 2)[0] == 0);
    CHECK(h.output("bounce", 2)[0] == 1);
    CHECK(h.output("inside", 2)[0] == 1);
}
TEST_CASE("bounds: crossing input limits inverts the mapping without a singularity") {
    ModuleHarness h(stock("bounds"));
    h.input("in", 1, constant(0.5));
    h.modulate("from", 2, [](int c, std::int64_t) { return c + 2.0; }, 1);
    h.run(1);
    CHECK(h.output("out")[0] == 0);
    CHECK(h.output("cycle")[0] == 0);
    CHECK(h.output("out", 1)[0] == 1);
    CHECK(h.output("inside", 1)[0] == 0);
}

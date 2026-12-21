// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("pack: a silent hole preserves gate and pitch alignment") {
    ModuleHarness h(stock("pack"));
    h.input("in_1", 3, [](int c, std::int64_t) { return 0.1 + c; });
    h.input("in_3", 1, constant(-0.25));
    h.run(1);
    CHECK(h.channels("out") == 3);
    CHECK(h.output("out")[0] == 0.1);
    CHECK(h.output("out", 1)[0] == 0.0);
    CHECK(h.output("out", 2)[0] == -0.25);
    CHECK(h.output("lanes", 1)[0] == 0.5);
}
TEST_CASE("pack: chain a second bank to address all sixteen voices") {
    ModuleHarness h(stock("pack"));
    h.input("more", 8, [](int c, std::int64_t) { return 0.125 * c; });
    h.run(1);
    CHECK(h.channels("out") == 16);
    CHECK(h.output("out", 15)[0] == 0.875);
    CHECK(h.output("lanes", 15)[0] == 1.0);
    CHECK(h.status().outOfRange.load() == 0);
}

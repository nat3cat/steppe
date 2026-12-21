// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("router: a rotated three-step window, reset and one-hot decoding") {
    ModuleHarness h(stock("router"));
    h.set("first", 4);
    h.set("length", 3);
    h.input("clock", 1, clockOf(200));
    h.input("reset", 1, pulseAt(800));
    h.input("source_4", 1, constant(0.75));
    h.run(900);
    CHECK(h.output("out")[0] == 0.75);
    CHECK(h.output("dest_1")[200] == 1);
    CHECK(h.output("dest_2")[400] == 1);
    CHECK(h.output("dest_4")[600] == 1);
    CHECK(h.output("dest_4")[800] == 1);
    CHECK(peak(h.output("dest_3")) == 0);
}
TEST_CASE("router: a poly scan is complementary in both directions") {
    ModuleHarness h(stock("router"));
    h.set("smooth", 1);
    h.input("address", 2, [](int c, std::int64_t) { return c == 0 ? 0.5 : 1.0; });
    h.input("source_2", 1, constant(-0.25));
    h.input("source_3", 1, constant(0.75));
    h.input("send", 1, constant(-0.75));
    h.run(1);
    CHECK(h.output("out")[0] == 0.25);
    CHECK(h.output("dest_2")[0] == -0.375);
    CHECK(h.output("dest_3")[0] == -0.375);
    CHECK(h.output("dest_4", 1)[0] == -0.75);
}

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("bucket: two entire gate periods mean two edges later, even across a long rest") {
    ModuleHarness h(stock("bucket"));
    h.set("cells", 2);
    h.set("loss", 0);
    h.set("smooth", 0);
    h.input("in", 1, [](int, std::int64_t n) { return n == 0 ? -0.7 : 0.3; });
    h.input("clock", 1, [](int, std::int64_t n) {
        return n < 30 || n == 77 || n == 3000 || n == 3090 ? 1.0 : 0.0;
    });
    h.input("reset", 1, pulseAt(3040));
    h.run(3200);
    CHECK(h.output("half")[77] == -0.7);
    CHECK(h.output("raw")[2999] == 0);
    CHECK(h.output("out")[3000] == -0.7);
    CHECK(h.output("out")[3039] == -0.7);
    CHECK(h.output("out")[3090] == 0.0);
}
TEST_CASE("bucket: the last cell survives ring wrap and per-stage charge loss") {
    ModuleHarness h(stock("bucket"));
    h.set("cells", 1024);
    h.set("loss", 50);
    h.set("smooth", 0);
    h.input("in", 1, [](int, std::int64_t n) { return n == 0 ? 1.0 : 0.0; });
    h.input("clock", 1, [](int, std::int64_t n) { return n % 2 == 0 ? 1.0 : 0.0; });
    h.run(2200);
    CHECK(h.output("half")[1024] == doctest::Approx(0.25));
    CHECK(h.output("raw")[2048] == doctest::Approx(0.0625));
    CHECK(h.output("raw")[2050] == 0);
}
TEST_CASE("bucket: internal transfer clock changes delay in whole time steps") {
    ModuleHarness h(stock("bucket"));
    h.set("speed", 12000);
    h.set("cells", 5);
    h.set("loss", 0);
    h.set("smooth", 0);
    h.input("in", 1, constant(0.75));
    h.run(32);
    CHECK(h.output("raw")[22] == 0);
    CHECK(h.output("raw")[23] == 0.75);
}

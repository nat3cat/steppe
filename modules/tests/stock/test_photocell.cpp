// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("photocell: a long exposure fills the slow reservoir") {
    ModuleHarness h(stock("photocell"));
    h.set("memory", 100);
    h.set("decay", 50);
    h.input("light", 2,
            [](int c, std::int64_t n) { return n < 24000 && (c == 1 || n >= 23520) ? 1.0 : 0.0; });
    h.run(33600);
    CHECK(h.output("glow")[23999] > 0.98);
    CHECK(h.output("glow", 1).back() > 0.40);
    CHECK(h.output("glow").back() < 0.1);
}
TEST_CASE("photocell: one ping makes one pluck and its tone dies before the broadband tap") {
    ModuleHarness h(stock("photocell"));
    h.input("in", 1, [](int, std::int64_t n) { return sine(n, 4800); });
    h.input("ping", 1, constant(1));
    h.run(30000);
    CHECK(peak(h.output("glow")) > 0.9);
    CHECK(h.output("glow").back() < 0.05);
    CHECK(rms(slice(h.output("out"), 7500, 8500)) <
          0.25 * rms(slice(h.output("clear"), 7500, 8500)));
}

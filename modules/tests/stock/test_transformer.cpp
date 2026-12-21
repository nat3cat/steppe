// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("transformer: DC leaves flux but no secondary voltage, with exact phase inversion") {
    ModuleHarness h(stock("transformer"));
    h.input("in", 2, [](int c, std::int64_t) { return c == 0 ? 0.75 : 0.0; });
    h.run(10000);
    CHECK(peak(h.output("out")) > 0.4);
    CHECK(std::abs(h.output("out").back()) < 1e-10);
    CHECK(h.output("flux").back() > 0.8);
    CHECK(peak(h.output("out", 1)) == 0.0);
    for (std::size_t i = 0; i < 256; ++i) CHECK(h.output("cold")[i] == -h.output("out")[i]);
}
TEST_CASE("transformer: high drive selectively saturates the low end") {
    ModuleHarness h(stock("transformer"));
    h.set("drive", 24);
    h.input("in", 2, [](int c, std::int64_t n) { return sine(n, c == 0 ? 80 : 4000, 0.6); });
    h.run(24000);
    const auto low = slice(h.output("out"), 6000);
    const auto high = slice(h.output("out", 1), 6000);
    CHECK(amplitudeAt(low, 80, 48000) < 0.25);
    CHECK(amplitudeAt(low, 240, 48000) > 0.01);
    CHECK(amplitudeAt(high, 4000, 48000) > 0.45);
}
TEST_CASE("transformer: a slow reversal retains the core's recent trajectory") {
    ModuleHarness h(stock("transformer"));
    h.modulate("memory", 2, [](int c, std::int64_t) { return c == 0 ? -1.0 : 1.0; }, 100);
    h.input("in", 1, [](int, std::int64_t n) { return sine(n, 110, 0.7); });
    h.run(800);
    CHECK(std::abs(h.output("flux", 0)[218] - h.output("flux", 1)[218]) > 0.05);
}

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Fine Delay is exact on ramps down to zero including its feedback tap") {
    ModuleHarness h(stock("head"));
    h.set("samples", 0);
    h.modulate("samples", 4, [](int c, std::int64_t) { return 0.625 * c; }, 1);
    h.input("in", 1, [](int, std::int64_t n) { return static_cast<double>(n) / 64; });
    h.run(32);
    for (int c = 0; c < 4; ++c) {
        CHECK(h.output("out", c)[24] == (24 - c * 0.625) / 64);
        CHECK(h.output("loop", c)[24] == (24 - std::max(0.0, c * 0.625 - 1)) / 64);
    }
    CHECK(h.output("out", 0)[0] == 0);
    CHECK(h.output("out", 0)[1] == 1.0 / 64);
}

TEST_CASE("Fine Delay tunes polyphonic loops in octaves and adds fractional trim") {
    ModuleHarness h(stock("head"));
    h.input("in", 1, [](int, std::int64_t n) { return n == 0 ? 1.0 : 0.0; });
    h.input("pitch", 3, [](int c, std::int64_t) { return octaveOf(250) + c; });
    h.set("trim", -2);
    h.set("time", 0.5);
    h.run(256);
    for (int c = 0; c < 3; ++c) {
        const int delay = (192 >> c) + 22;
        CHECK(h.output("out", c)[delay] == doctest::Approx(1));
        CHECK(h.output("loop", c)[delay - 1] == doctest::Approx(1));
        CHECK(peak(slice(h.output("loop", c), 0, delay - 1)) < 1e-12);
    }
}

TEST_CASE("Fine Delay keeps the full distance at high rates") {
    ModuleHarness h(stock("head"), 384000);
    h.input("in", 1, [](int, std::int64_t n) { return n == 0 ? 0.5 : 0.0; });
    h.set("samples", 4096);
    h.set("trim", 8);
    h.set("time", 10);
    h.run(8000);
    CHECK(h.output("out")[7944] == 0.5);
    CHECK(h.output("loop")[7943] == 0.5);
}

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <vector>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("segments: free playback visits the four points and turns exactly on the loop grid") {
    ModuleHarness h(stock("segments"), 8000);
    h.set("time", 125);
    h.set("smooth", 0);
    h.run(2050);
    const auto& curve = h.output("out");
    CHECK(curve[0] == 0);
    CHECK(curve[40] == doctest::Approx(0.5));
    CHECK(curve[80] == doctest::Approx(1));
    CHECK(curve[320] == doctest::Approx(0.35));
    CHECK(curve[640] == doctest::Approx(0.8));
    CHECK(curve[840] == doctest::Approx(0.15));
    CHECK(curve[1000] == doctest::Approx(0.0).epsilon(1e-10));
    const std::vector<std::int64_t> ends = {1000, 2000};
    CHECK(rises(h.output("end")) == ends);
}

TEST_CASE("segments: gated playback shuttles between B and C then leaves at its current height") {
    ModuleHarness h(stock("segments"), 8000);
    h.set("time", 125);
    h.set("mode", 2);
    h.input("gate", 2, [](int c, std::int64_t i) { return i < 801 + c * 300 ? 1.0 : 0.0; });
    h.run(1510);
    CHECK(h.output("phase")[800] == doctest::Approx(0.48));
    CHECK(h.output("phase")[799] > h.output("phase")[800]);
    CHECK(h.output("phase", 1)[1099] < h.output("phase", 1)[1100]);
    for (int c = 0; c < 2; ++c) {
        const std::size_t off = 801 + 300 * c;
        const auto& out = h.output("out", c);
        CHECK(out[off] == doctest::Approx(out[off - 1]));
        CHECK(h.output("middle", c)[off] == 0);
        CHECK(out[off + 200] == doctest::Approx(0.15));
        CHECK(out[off + 360] == 0);
        CHECK(h.output("end", c)[off + 360] == 1);
    }
}

TEST_CASE("segments: the shortest segments still reach their modulated levels when scrubbed") {
    ModuleHarness h(stock("segments"));
    h.set("mode", 1);
    h.set("time_a", 24);
    h.set("time_b", 26);
    h.set("smooth", 100);
    h.modulate("level_b", 2, [](int c, std::int64_t) { return c; }, 25);
    h.input("scan", 1, [](int, std::int64_t n) { return n * 0.01; });
    h.run(110);
    CHECK(h.output("out")[24] == 1);
    CHECK(h.output("out")[25] == doctest::Approx(0.675));
    CHECK(h.output("out", 1)[26] == doctest::Approx(0.6));
    CHECK(h.output("out")[109] == 0);
    CHECK(rises(h.output("end")).empty());
}

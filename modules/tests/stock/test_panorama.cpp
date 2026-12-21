// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("panorama: stereo and quad each conserve power around a full turn") {
    ModuleHarness h(stock("panorama"));
    h.input("in", 1, constant(0.5));
    h.input("orbit", 1, [](int, std::int64_t n) { return n / 128.0; });
    h.run(128);
    for (int n = 0; n < 128; ++n) {
        double power = 0;
        for (auto p : {"front_l", "front_r", "rear_l", "rear_r"})
            power += std::pow(h.output(p)[n], 2);
        CHECK(power == doctest::Approx(0.25));
        CHECK(std::hypot(h.output("left")[n], h.output("right")[n]) == doctest::Approx(0.5));
    }
    CHECK(h.output("right")[32] == 0.5);
    CHECK(h.output("left")[96] == 0.5);
    CHECK(h.output("rear_l")[64] == doctest::Approx(0.5 / std::sqrt(2)));
}
TEST_CASE("panorama: spreads chord voices without collapsing the poly cable") {
    ModuleHarness h(stock("panorama"));
    h.set("spread", 100);
    h.input("in", 3, constant(1.0));
    h.run(1);
    CHECK(h.channels("left") == 3);
    CHECK(h.output("left", 0)[0] == 1.0);
    CHECK(h.output("left", 1)[0] == doctest::Approx(1 / std::sqrt(2)));
    CHECK(h.output("right", 2)[0] == 1.0);
    CHECK(h.output("right", 0)[0] == 0.0);
}

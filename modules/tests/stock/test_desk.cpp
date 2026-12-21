// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("desk: mix poly voices without multiplying a mono neighbour and pan before summing") {
    ModuleHarness h(stock("desk"));
    h.input("in_1", 2, [](int c, std::int64_t) { return 0.1 + c * 0.1; });
    h.modulate("pan_1", 2, [](int c, std::int64_t) { return c == 0 ? -1.0 : 1.0; }, 100);
    h.input("in_2", 1, constant(0.3));
    h.set("master", 0);
    h.set("send_2", 50);
    h.run(1);
    CHECK(h.channels("left") == 1);
    CHECK(h.output("left")[0] == doctest::Approx(0.1 + 0.3 / std::sqrt(2.0)));
    CHECK(h.output("right")[0] == doctest::Approx(0.2 + 0.3 / std::sqrt(2.0)));
    CHECK(h.output("mono")[0] == doctest::Approx(0.6));
    CHECK(h.output("aux")[0] == doctest::Approx(0.15));
}
TEST_CASE("desk: post-fader send survives a closed master and follows a soft mute") {
    ModuleHarness h(stock("desk"));
    h.input("in_4", 1, constant(0.8));
    h.set("level_4", -6);
    h.set("send_4", 100);
    h.set("master", -60);
    h.run(64);
    h.set("mute_4", 1);
    h.run(200);
    CHECK(h.output("aux")[63] == doctest::Approx(0.8 * std::pow(10.0, -0.3)));
    CHECK(h.output("aux")[64] > 0.39);
    CHECK(h.output("aux")[64] < h.output("aux")[63]);
    CHECK(h.output("aux").back() == 0.0);
    CHECK(peak(h.output("left")) == 0.0);
}

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("wander: a seven-landmark loop repeats exactly at every detail scale") {
    ModuleHarness h(stock("wander"), 8000);
    h.set("repeat", 1);
    h.set("length", 7);
    h.set("rate", 8);
    h.set("detail", 94);
    h.set("voices", 4);
    h.run(14000);
    CHECK(h.channels("out") == 4);
    CHECK(h.output("out", 1) != h.output("out", 2));
    for (const auto* key : {"out", "trend", "slope", "phase"}) {
        const auto& v = h.output(key, 3);
        CHECK(slice(v, 0, 7000) == slice(v, 7000));
        CHECK(peak(v) <= 1);
    }
    const auto& out = h.output("out");
    const double before = out[7000] - out[6999];
    const double after = out[7001] - out[7000];
    CHECK(std::abs(before - after) < 0.0003);
    CHECK(std::abs(before) < 0.015);
    CHECK(std::abs(h.output("slope")[7000]) > 0.001);
    CHECK(rms(out) > 0.1);
    CHECK(out != h.output("trend"));
}

TEST_CASE("wander: hold pauses time and a reset during the pause restores the first point") {
    ModuleHarness h(stock("wander"));
    h.set("rate", 12);
    h.set("detail", 0);
    h.input("hold", 1, [](int, std::int64_t n) { return n >= 2500 && n < 4500 ? 1.0 : 0.0; });
    h.input("reset", 1, pulseAt(3500));
    h.run(6000);
    const auto& v = h.output("out");
    CHECK(v == h.output("trend"));
    CHECK(v[2500] != v[0]);
    CHECK(v[2500] == v[3499]);
    CHECK(v[3500] == v[0]);
    CHECK(slice(v, 4500) == slice(v, 0, 1500));
}

TEST_CASE("wander: phase scanning closes the seam and slope predicts the direction of travel") {
    ModuleHarness h(stock("wander"));
    h.set("length", 5);
    h.set("detail", 80);
    h.input("scan", 1, [](int, std::int64_t n) { return n / 2000.0; });
    h.run(2001);
    const auto& y = h.output("out");
    CHECK(y.front() == y.back());
    for (std::size_t i = 1; i < 2000; i += 11) {
        const double gradient = h.output("slope")[i];
        if (std::abs(gradient) > 0.02) REQUIRE(gradient * (y[i + 1] - y[i - 1]) > 0);
    }
}

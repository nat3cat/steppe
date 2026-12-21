// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("pendulum: a full pull trades sides each second at half coupling and conserves energy") {
    ModuleHarness h(stock("pendulum"), 8000);
    h.set("rate", 1);
    h.set("link", 50);
    h.set("pull", 100);
    h.run(80001);
    CHECK(h.output("left")[0] == 1);
    CHECK(h.output("right")[0] == 0);
    CHECK(std::abs(h.output("left")[8000]) < 1e-10);
    CHECK(h.output("right")[8000] == doctest::Approx(1));
    CHECK(h.output("left")[16000] == doctest::Approx(1));
    CHECK(h.output("left")[80000] == doctest::Approx(1));
    const auto& e = h.output("energy");
    CHECK(*std::min_element(e.begin(), e.end()) > 0.99999999);
}

TEST_CASE("pendulum: hold pins the bob and one half-life quarters its energy") {
    ModuleHarness h(stock("pendulum"));
    h.set("pull", -80);
    h.set("side", 100);
    h.set("rate", 4);
    h.set("link", 0);
    h.set("decay", 250);
    h.set("grab", 1);
    h.run(256);
    CHECK(h.output("right")[255] == doctest::Approx(-0.8));
    h.set("grab", 0);
    h.run(12001);
    CHECK(h.output("right")[12256] == doctest::Approx(-0.4));
    CHECK(h.output("energy")[12256] == doctest::Approx(0.16));
    CHECK(peak(h.output("left")) == 0);
}

TEST_CASE("pendulum: a cable starts at rest and repeated kicks plus sustained force stay bounded") {
    ModuleHarness h(stock("pendulum"), 8000);
    h.input("kick", 2,
            [](int c, std::int64_t n) { return n >= 500 + c * 1000 && n % 25 == 0 ? 1.0 : 0.0; });
    h.input("push", 1, [](int, std::int64_t n) { return n < 5000 ? 0.0 : 3.0; });
    h.set("rate", 15);
    h.set("link", 100);
    h.run(24000);
    CHECK(h.output("energy")[499] == 0);
    CHECK(h.output("energy")[501] > 0.5);
    CHECK(h.output("energy", 1)[1499] == 0);
    for (const auto* key : {"left", "right", "speed", "energy"}) {
        const auto& v = h.output(key);
        CHECK(peak(v) <= 1.0);
        CHECK(peak(v) > 0.1);
        CHECK(std::all_of(v.begin(), v.end(), [](double x) { return std::isfinite(x); }));
    }
}

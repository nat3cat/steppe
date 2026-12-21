// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Peak EQ isolates a moving band and applies signed depth in dB") {
    ModuleHarness h(stock("peak"));
    h.set("center", 600);
    h.set("gain", 12);
    h.set("trim", -6);
    h.input("pitch", 3, [](int c, std::int64_t) { return c - 1.0; });
    h.input("depth", 3, [](int c, std::int64_t) { return 1.0 - c; });
    h.input("in", 3, [](int c, std::int64_t n) { return sine(n, 300.0 * (1 << c), 0.2); });
    h.run(12000);
    for (int c = 0; c < 3; ++c) {
        const double hz = 300.0 * (1 << c);
        const double target = 0.2 * std::pow(10.0, (6.0 - c * 12.0) / 20.0);
        CHECK(gainAt(h.output("out", c), hz, 48000, 4000) ==
              doctest::Approx(target).epsilon(0.00001));
        CHECK(gainAt(h.output("band", c), hz, 48000, 4000) ==
              doctest::Approx(0.2).epsilon(0.00001));
        CHECK(peak(slice(h.output("rest", c), 4000)) < 1e-10);
    }
}

TEST_CASE("Peak EQ's opposite gains cancel and its band and rest reconstruct the dry signal") {
    ModuleHarness boost(stock("peak")), cut(stock("peak"));
    boost.set("gain", 15);
    cut.set("gain", -15);
    auto dry = [](int, std::int64_t n) {
        return sine(n, 630, 0.1) + sine(n, 2440, 0.15) + sine(n, 1200, 0.1);
    };
    boost.input("in", 1, dry);
    boost.run(6000);
    const auto& y = boost.output("out");
    cut.input("in", 1, [&](int, std::int64_t n) { return y[n]; });
    cut.run(6000);
    const auto& z = cut.output("out");
    const auto& a = boost.output("band");
    const auto& b = boost.output("rest");
    double inverse = 0, split = 0;
    for (std::size_t n = 0; n < z.size(); ++n) {
        inverse = std::max(inverse, std::abs(z[n] - dry(0, n)));
        split = std::max(split, std::abs(a[n] + b[n] - dry(0, n)));
    }
    CHECK(inverse < 1e-12);
    CHECK(split < 1e-15);
}

TEST_CASE("Peak EQ keeps the band at unity when an audio-rate Q cable suddenly widens it") {
    ModuleHarness h(stock("peak"));
    h.set("center", 1200);
    h.set("gain", 24);
    h.set("q", 32);
    h.modulate("q", 1, [](int, std::int64_t n) { return n < 12000 ? 0.0 : -1.0; }, 32);
    h.input("in", 1, [](int, std::int64_t n) { return sine(n, 1200, 0.05); });
    h.run(14000);
    const auto band = slice(h.output("band"), 12000);
    CHECK(peak(band) < 0.055);
    CHECK(peak(band) > 0.0499);
    CHECK(peak(h.output("out")) < 0.85);
}

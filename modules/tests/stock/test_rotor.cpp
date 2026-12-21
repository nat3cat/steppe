// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Phase Rotor integrates a rational ratio across forward and reverse wraps") {
    ModuleHarness h(stock("rotor"));
    h.set("times", 3);
    h.set("divide", 2);
    h.set("angle", 90);
    h.input("drive", 1, [](int, std::int64_t n) { return static_cast<double>(n % 32) / 32.0; });
    h.input("speed", 2, [](int c, std::int64_t) { return c == 0 ? 1.0 : -1.0; });
    h.run(256);
    for (int c = 0; c < 2; ++c) {
        double error = 0.0;
        for (int n = 0; n < 256; ++n) {
            const double t = 0.25 + (c == 0 ? 3.0 : -3.0) * n / 64.0;
            error = std::max(error, std::abs(h.output("phase", c)[n] - (t - std::floor(t))));
            error = std::max(error, std::abs(h.output("sine", c)[n] - std::sin(2 * kPi * t)));
            error = std::max(error, std::abs(h.output("cosine", c)[n] - std::cos(2 * kPi * t)));
        }
        CHECK(error < 1e-12);
    }
}

TEST_CASE("Phase Rotor bends without folding and can stop on a reset") {
    ModuleHarness h(stock("rotor"));
    h.set("bend", 100);
    h.input("pitch", 1, constant(octaveOf(375.0)));
    h.input("speed", 1, [](int, std::int64_t n) { return n >= 200 && n < 240 ? 0.0 : 1.0; });
    h.input("reset", 1, pulseAt(205));
    h.run(512);
    const auto& p = h.output("phase");
    const auto& y = h.output("bent");
    CHECK(p[31] == doctest::Approx(0.25));
    CHECK(y[31] == doctest::Approx(0.25 + 0.5 / kPi));
    CHECK(y[95] == doctest::Approx(0.75 - 0.5 / kPi));
    CHECK(std::is_sorted(y.begin(), y.begin() + 127));
    CHECK(p[199] == p[204]);
    CHECK(p[205] == 0.0);
    CHECK(p[239] == 0.0);
    CHECK(p[240] == doctest::Approx(1.0 / 128.0));
}

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE(
    "Biquad: normalized lattice agrees with the difference equation including real and complex "
    "poles") {
    for (double second : {-0.3, 0.0, 0.82}) {
        ModuleHarness h(stock("biquad"));
        h.set("b0", 0.2);
        h.set("b1", -0.05);
        h.set("b2", 0.13);
        h.set("a1", -0.51);
        h.set("a2", second);
        h.input("in", 1, [](int, std::int64_t i) { return sine(i, 1067) + 0.1 * sine(i, 123); });
        h.run(8192);
        double error = 0, passError = 0;
        double y1 = 0, y2 = 0, x1 = 0, x2 = 0, u1 = 0, u2 = 0;
        for (int i = 0; i < 8192; ++i) {
            const double x = sine(i, 1067) + 0.1 * sine(i, 123);
            const double y = 0.2 * x - 0.05 * x1 + 0.13 * x2 + 0.51 * y1 - second * y2;
            const double u = second * x - 0.51 * x1 + x2 + 0.51 * u1 - second * u2;
            error = std::max(error, std::abs(y - h.output("out")[i]));
            passError = std::max(passError, std::abs(u - h.output("phase")[i]));
            x2 = x1;
            x1 = x;
            y2 = y1;
            y1 = y;
            u2 = u1;
            u1 = u;
        }
        CHECK(error < 1e-11);
        CHECK(passError < 1e-11);
        CHECK(peak(h.output("guard")) == 0);
    }
}
TEST_CASE("Biquad: moving coefficients cannot mint energy in the all-pass state") {
    ModuleHarness h(stock("biquad"));
    h.input("in", 1, [](int, std::int64_t n) { return n == 0 ? 1.0 : 0.0; });
    h.modulate("a1", 1, [](int, std::int64_t i) { return i < 1500 ? sine(i, 10401) : 0.0; }, 4.0);
    h.modulate("a2", 1, [](int, std::int64_t i) { return i < 1500 ? sine(i, 603) : 0.0; }, 2.0);
    h.run(4096);
    double energy = 0;
    for (double x : h.output("phase")) energy += x * x;
    CHECK(energy == doctest::Approx(1.0).epsilon(1e-11));
    CHECK(peak(h.output("guard")) == 1.0);
    CHECK(peak(h.output("out")) <= 8.0);
    CHECK(std::abs(h.output("out").back()) < 1e-12);
}
TEST_CASE("Biquad: the clear jack forgets a ringing impulse before a new one") {
    ModuleHarness h(stock("biquad"));
    h.input("in", 2,
            [](int c, std::int64_t n) { return n == 11 || (c == 0 && n == 0) ? 1.0 : 0.0; });
    h.input("reset", 1, pulseAt(11));
    h.run(100);
    CHECK(h.output("out")[10] > 0.01);
    CHECK(h.output("out")[11] == 0.0625);
    CHECK(slice(h.output("out", 0), 11) == slice(h.output("out", 1), 11));
}

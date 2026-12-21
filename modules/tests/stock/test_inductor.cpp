// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("inductor: resonance at the bilinear image of 1 over the LC time scale") {
    for (double rate : {22050.0, 48000.0, 96000.0}) {
        ModuleHarness h(stock("inductor"), rate);
        const double center = rate / kPi * std::atan(0.5 / (rate * std::sqrt(0.01 * 0.000001)));
        h.set("loss", 25.0);  // sqrt(L/C) = 100 ohm, Q = 4
        h.input("in", 1,
                [=](int, std::int64_t n) { return 0.1 * std::sin(n * 2 * kPi * center / rate); });
        h.run(6000);
        CHECK(gainAt(h.output("low"), center, rate, 1024) == doctest::Approx(0.4).epsilon(0.001));
        CHECK(peak(slice(h.output("notch"), static_cast<std::size_t>(0.025 * rate))) < 1e-7);
        CHECK(gainAt(h.output("band"), center, rate, 1024) == doctest::Approx(0.1).epsilon(0.001));
    }
}
TEST_CASE("inductor: three taps reconstruct the source while the circuit retunes") {
    ModuleHarness h(stock("inductor"));
    h.input("in", 1, [](int, std::int64_t n) { return sine(n, 500); });
    h.modulate(
        "cap", 2, [](int c, std::int64_t n) { return sine(n, c == 0 ? 2400.0 : 350.0); }, 20);
    h.run(6000);
    for (int c = 0; c < 2; ++c) {
        double err = 0;
        for (std::size_t i = 0; i < 6000; ++i)
            err = std::max(
                err, std::abs(h.output("low", c)[i] + h.output("band", c)[i] +
                              h.output("high", c)[i] - sine(static_cast<std::int64_t>(i), 500)));
        CHECK(err < 1e-10);
        CHECK(peak(h.output("high", c)) < 10.0);
    }
}

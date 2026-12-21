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
    "JFET Shunt solves the current balance in cutoff, triode and saturation, both polarities") {
    for (double track : {0.0, 33.0, 100.0}) {
        ModuleHarness h(stock("jfet"));
        h.set("bridge", track);
        h.set("volts", 3);
        h.set("series", 2);
        h.set("bias", -3);
        h.set("sweep", 4);
        h.input("in", 1, [](int, std::int64_t i) { return (i - 512) / 512.0; });
        h.input("cv", 16, [](int c, std::int64_t) { return c / 15.0; });
        h.run(1025);
        const auto charge = [](double v) { return v > 0 ? v * v : 0.0; };
        for (int c = 0; c < 16; ++c) {
            double residual = 0;
            double sum = 0;
            for (int i = 0; i <= 1024; ++i) {
                const double x = (i - 512) / 512.0;
                const double y = h.output("out", c)[i];
                const double v = y * 3;
                const double t = std::min(-3.0 + 4 * c / 15.0, 0.0) + 2.0 + track * 0.005 * v;
                const double amps = (charge(t) - charge(t - v)) * 0.001;
                residual = std::max(residual, std::abs((3 * x - v) / 2000 - amps));
                sum = std::max(sum, std::abs(x - y - h.output("drop", c)[i]));
            }
            CHECK(residual < 1e-14);
            CHECK(sum < 1e-14);
        }
    }
}
TEST_CASE("JFET Shunt turns a follower into attenuation and tracks both halves of a small signal") {
    ModuleHarness h(stock("jfet"));
    h.input("in", 1, [](int, std::int64_t i) { return (i % 2 == 0) ? 0.5 : -0.5; });
    h.input("cv", 2, [](int c, std::int64_t) { return static_cast<double>(c); });
    h.run(2);
    CHECK(h.output("out")[0] == 0.5);
    CHECK(h.output("out")[1] == -0.5);
    const double g = 1.0 / (1 + 4.7 * 4);
    CHECK(h.output("gain", 1)[0] == doctest::Approx(g));
    CHECK(h.output("out", 1)[0] == doctest::Approx(0.5 * g));
    CHECK(h.output("out", 1)[1] == doctest::Approx(-0.5 * g));
}
TEST_CASE("JFET Shunt can leave one half wave clean") {
    ModuleHarness h(stock("jfet"));
    h.set("bridge", 0);
    h.set("volts", 4);
    h.input("in", 1, [](int, std::int64_t i) { return i == 0 ? 0.8 : -0.8; });
    h.run(2);
    CHECK(h.output("out")[0] == 0.8);
    CHECK(h.output("out")[1] > -0.3);
    CHECK(h.output("out")[1] < 0.0);
}

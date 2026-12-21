// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("vca: exponential and linear split a poly signal without losing any of it") {
    for (int mode : {0, 1}) {
        ModuleHarness h(stock("vca"));
        h.set("response", mode);
        h.set("level", -6);
        h.input("in", 1, constant(0.6));
        h.input("cv", 3, [](int c, std::int64_t) { return c * 0.5; });
        h.run(3);
        const double scale = 0.6 * std::pow(10.0, -0.3);
        CHECK(h.channels("out") == 3);
        for (int c = 0; c < 3; ++c)
            CHECK(h.output("out", c)[1] + h.output("rest", c)[1] == doctest::Approx(scale));
        CHECK(h.output("out", 0)[1] == 0);
        CHECK(h.output("out", 2)[1] == doctest::Approx(scale));
        CHECK(h.output("factor", 1)[1] ==
              doctest::Approx(mode == 0 ? (std::sqrt(1000.0) - 1.0) / 999.0 : 0.5));
    }
}
TEST_CASE("vca: per-voice response, audio-rate polarity and constant power") {
    ModuleHarness h(stock("vca"));
    h.input("in", 1, constant(1.0));
    h.input("cv", 1, [](int, std::int64_t n) { return n == 0 ? -0.25 : 0.3; });
    h.modulate("response", 2, [](int c, std::int64_t) { return 2.0 + c; }, 1.0);
    h.run(2);
    CHECK(h.output("out")[0] == -0.25);
    const double a = h.output("out", 1)[1], b = h.output("rest", 1)[1];
    CHECK(a * a + b * b == doctest::Approx(1.0));
}
TEST_CASE("vca: a disconnected control leaves a precision gain, including true off") {
    ModuleHarness h(stock("vca"));
    h.input("in", 1, constant(0.8));
    h.modulate("level", 2, [](int c, std::int64_t) { return c == 0 ? -1.0 : -5.0; }, 12);
    h.run(64);
    CHECK(h.output("out")[63] == doctest::Approx(0.8 * std::pow(10.0, -0.6)));
    CHECK(h.output("out", 1)[2] == 0.0);
    CHECK(h.output("rest")[63] == doctest::Approx(0.0));
}

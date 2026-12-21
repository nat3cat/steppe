// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("transistor: common mode cancellation survives deliberate bias and a moving tail") {
    ModuleHarness h(stock("transistor"));
    h.set("bias", 60);
    for (auto key : {"in", "reference"})
        h.input(key, 1, [](int, std::int64_t n) { return sine(n, 440); });
    h.input("tail", 2, [](int c, std::int64_t n) { return c == 0 ? 0.0 : std::abs(sine(n, 67)); });
    h.run(4096);
    CHECK(peak(h.output("out", 1)) == 0);
    CHECK(peak(h.output("other", 0)) == 0);
    CHECK(h.output("steer", 1)[100] > 0.5);
}
TEST_CASE("transistor: emitter degeneration solves the exponential current split") {
    for (double re : {0.0, 47.0, 500.0}) {
        ModuleHarness h(stock("transistor"));
        h.set("current", 2);
        h.set("emitter", re);
        h.set("drive", 0);
        h.input("in", 1, [](int, std::int64_t n) { return 0.01 * n - 1.0; });
        h.run(201);
        double worst = 0;
        for (std::size_t i = 0; i < 201; ++i) {
            const double q = h.output("other")[i];
            const double v = 0.01 * i - 1.0;
            worst = std::max(worst, std::abs(q - std::tanh((v - re * 0.002 * q) / 0.052)));
        }
        CHECK(worst < 1.0e-7);
        CHECK(h.output("out")[120] == -h.output("other")[120]);
        CHECK(h.output("out")[120] < 0);
        CHECK(h.output("other")[120] == doctest::Approx(2.0 * h.output("steer")[120] - 1.0));
    }
}
TEST_CASE("transistor: a silent tail mutes even a very large differential input") {
    ModuleHarness h(stock("transistor"));
    h.input("in", 1, constant(5));
    h.input("tail", 2, [](int c, std::int64_t) { return 0.5 * c; });
    h.run(1);
    CHECK(h.output("out")[0] == 0.0);
    CHECK(h.output("out", 1)[0] == doctest::Approx(-0.35).epsilon(0.0001));
}

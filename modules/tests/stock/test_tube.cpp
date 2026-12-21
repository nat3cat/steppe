// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("tube: the plate solves the load line and idles without a DC pedestal") {
    ModuleHarness h(stock("tube"));
    h.set("drive", 0);
    h.set("blocking", 0);
    h.set("bias", 0);
    h.set("load", 5);
    h.set("trim", 0);
    h.input("in", 1, [](int, std::int64_t n) { return n * 0.02 - 1.0; });
    h.input("rail", 3, [](int c, std::int64_t) { return 0.5 * c; });
    h.run(101);
    for (int c = 0; c < 3; ++c) {
        CHECK(h.output("out", c)[50] == 0);
        const double rail = 0.5 * c;
        double worst = 0;
        for (std::size_t i = 0; i < 101; ++i) {
            const double p = rail - h.output("current", c)[i];
            const double v = 0.02 * i - 1.0 + p;
            const double u = 0.5 * (v + std::sqrt(v * v + 0.0064));
            worst = std::max(worst, std::abs(p * (1 + 5 * std::pow(u, 1.5)) - rail));
        }
        CHECK(worst < 1e-8);
    }
    CHECK(peak(h.output("out")) == 0);
    CHECK(h.output("out", 2)[0] > 0.25);
    CHECK(h.output("out", 2).back() < -0.25);
}
TEST_CASE(
    "tube: one loud grid charges and recovers at the specified rate, independently of quality") {
    for (int oversample : {0, 1}) {
        ModuleHarness h(stock("tube"));
        h.set("oversample", oversample);
        h.set("recovery", 10);
        h.set("blocking", 85);
        h.input("in", 2, [](int c, std::int64_t n) { return c == 0 && n < 240 ? 1.0 : 0.0; });
        h.run(1400);
        const auto& y = h.output("charge");
        CHECK(y[200] > 0.8);
        CHECK(y[900] / y[420] == doctest::Approx(std::exp(-1.0)).epsilon(1e-6));
        CHECK(h.output("out")[400] > 0.1);
        CHECK(peak(h.output("charge", 1)) == 0.0);
    }
}

TEST_CASE("tube: a hot idle bias draws current without charging the input coupling capacitor") {
    ModuleHarness h(stock("tube"));
    h.set("bias", 75);
    h.run(480);
    CHECK(peak(h.output("out")) == 0);
    CHECK(peak(h.output("charge")) == 0);
    CHECK(h.output("current").back() > 0.5);
}

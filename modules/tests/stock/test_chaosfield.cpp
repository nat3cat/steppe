// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("chaosfield: uncoupled quarter and sixth turns meet again on clock twelve") {
    ModuleHarness h(stock("chaosfield"));
    h.set("turn_x", 90);
    h.set("turn_y", 60);
    h.set("twist", 0);
    h.set("glide", 0);
    h.input("clock", 1, clockOf(200));
    h.run(2500);
    const auto& x = h.output("x");
    const auto& y = h.output("y");
    CHECK(x[0] == x[199]);
    CHECK(x[400] == doctest::Approx(-x[0]));
    CHECK(x[800] == doctest::Approx(x[0]));
    CHECK(y[600] == doctest::Approx(-y[0]));
    CHECK(y[1200] == doctest::Approx(y[0]));
    CHECK(x[2400] == doctest::Approx(x[0]));
    CHECK(y[2400] == doctest::Approx(y[0]));
    CHECK(h.output("jump")[200] ==
          doctest::Approx(std::hypot(x[200] - x[0], y[200] - y[0]) / std::sqrt(8.0)));
}

TEST_CASE("chaosfield: a gliding field restarts exactly on a simultaneous clock and reset") {
    ModuleHarness h(stock("chaosfield"));
    h.set("voices", 3);
    h.set("glide", 5);
    h.input("clock", 1, clockOf(500));
    h.input("reset", 1, pulseAt(4000));
    h.run(8000);
    CHECK(h.channels("x") == 3);
    CHECK(h.output("x", 0)[0] != h.output("x", 2)[0]);
    for (int c = 0; c < 3; ++c) {
        const auto& x = h.output("x", c);
        CHECK(x[619] == doctest::Approx((x[0] + x[739]) * 0.5));
        CHECK(slice(x, 0, 4000) == slice(x, 4000));
        CHECK(peak(x) <= 1);
        CHECK(peak(h.output("jump", c)) <= 1);
    }
}

TEST_CASE("chaosfield: a tiny push changes the subsequent path without changing the seed") {
    ModuleHarness quiet(stock("chaosfield")), touched(stock("chaosfield"));
    touched.input("push", 1, [](int, std::int64_t n) { return n == 250 ? 0.001 : 0.0; });
    for (auto* h : {&quiet, &touched}) {
        h->set("twist", 100);
        h->set("glide", 0);
        h->input("clock", 1, clockOf(250));
        h->run(16000);
    }
    CHECK(quiet.output("x")[0] == touched.output("x")[0]);
    double divergence = 0;
    for (std::size_t i = 250; i < 16000; i += 250)
        divergence += std::abs(quiet.output("y")[i] - touched.output("y")[i]);
    CHECK(divergence > 8);
}

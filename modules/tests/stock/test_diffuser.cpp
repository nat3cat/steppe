// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Diffuser at zero reflection has three exact cumulative distances") {
    ModuleHarness h(stock("diffuser"));
    h.set("density", 0);
    h.input("in", 2, [](int c, std::int64_t n) { return c == n ? 1.0 : 0.0; });
    h.run(1800);
    for (int c = 0; c < 2; ++c) {
        CHECK(h.output("first", c)[149 + c] == 1);
        CHECK(h.output("middle", c)[420 + c] == 1);
        CHECK(h.output("out", c)[1372 + c] == 1);
        CHECK(peak(slice(h.output("out", c), 0, 1372 + c)) == 0);
    }
}

TEST_CASE("Diffuser preserves impulse energy through changing reflection strength") {
    ModuleHarness h(stock("diffuser"));
    h.input("in", 1, [](int, std::int64_t n) { return n == 0 ? 1.0 : 0.0; });
    h.modulate("density", 1, [](int, std::int64_t n) { return sine(n, 523.25); }, 27);
    h.run(36000);
    CHECK(h.output("first")[0] == doctest::Approx(0.57));
    CHECK(h.output("first")[149] > 0.4);
    for (auto key : {"first", "middle", "out"}) {
        auto& y = h.output(key);
        CHECK(std::inner_product(y.begin(), y.end(), y.begin(), 0.0) ==
              doctest::Approx(1.0).epsilon(1e-10));
    }
    CHECK(peak(h.output("out")) < peak(h.output("first")));
}

TEST_CASE("Diffuser can open a mono signal into uncorrelated paths") {
    ModuleHarness h(stock("diffuser"), 8000);
    h.set("size", 20);
    h.set("drift", 0.6);
    h.modulate("speed", 2, constant(0), 0);
    h.input("in", 1, [](int, std::int64_t n) { return sine(n, 5000); });
    h.run(2400);
    CHECK(h.output("out", 0) != h.output("out", 1));
    CHECK(peak(h.output("out", 1)) < 3.0);
}

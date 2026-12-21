// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <vector>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("glide: rate scales with distance and exposes the pitch bend without clipping octaves") {
    ModuleHarness h(stock("glide"));
    h.set("rise", 10);
    h.set("fall", 5);
    h.input("in", 1, [](int, std::int64_t n) { return n >= 1 && n <= 1000 ? 1.5 : -0.5; });
    h.run(1600);
    const auto& y = h.output("out");
    CHECK(y[0] == -0.5);
    CHECK(y[480] == doctest::Approx(0.5));
    CHECK(h.output("bend")[480] == doctest::Approx(-1));
    CHECK(h.output("moving")[959] == 1);
    CHECK(y[960] == 1.5);
    CHECK(h.output("moving")[960] == 0);
    CHECK(y[1240] == doctest::Approx(0.5));
    CHECK(y[1480] == -0.5);
    const std::vector<std::int64_t> landed = {960, 1480};
    CHECK(rises(h.output("arrive")) == landed);
}

TEST_CASE("glide: easing keeps fixed travel time and a snap cancels one voice") {
    ModuleHarness h(stock("glide"), 8000);
    h.set("distance", 0);
    h.set("ease", 100);
    h.set("rise", 100);
    h.input("in", 2, [](int c, std::int64_t n) { return n == 0 ? 0.0 : 0.5 + c; });
    h.input("snap", 2, [](int c, std::int64_t n) { return c == 1 && n == 401 ? 1.0 : 0.0; });
    h.run(820);
    CHECK(h.output("out")[400] == doctest::Approx(0.375));
    CHECK(h.output("out", 1)[400] == doctest::Approx(1.125));
    CHECK(h.output("out", 1)[401] == 1.5);
    CHECK(h.output("arrive")[800] == 1);
    CHECK(rises(h.output("arrive", 1)).empty());
}

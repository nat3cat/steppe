// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Slip Deck can reverse one side and return it precisely to live on cue") {
    ModuleHarness h(stock("timewarp"), 8000);
    h.set("time", 100);
    h.set("pull", 200);
    h.set("spread", 100);
    h.input("in_l", 1, [](int, std::int64_t n) { return static_cast<double>(n) / 2048; });
    h.input("trigger", 1, [](int, std::int64_t n) { return n == 700 || n == 900 ? 1.0 : 0.0; });
    h.runSplit(1600, {1, 1, 20, 11});
    auto& l = h.output("out_l");
    auto& r = h.output("out_r");
    CHECK(l[700] == r[700]);
    CHECK(l[899] > l[900]);
    CHECK(l[1300] - l[1299] == doctest::Approx(3.0 / 2048).epsilon(0.0001));
    CHECK(l[1100] == doctest::Approx((1100 - 1600.0 / kPi) / 2048));
    CHECK(h.output("motion")[900] < -0.999);
    CHECK(h.output("motion")[1300] > 0.999);
    CHECK(h.output("phase")[1100] == 0.5);
    CHECK(rises(h.output("land")) == std::vector<std::int64_t>{1500});
    CHECK(l[1500] == r[1500]);
    CHECK(l[1599] == r[1599]);
    double error = 0.0;
    for (int j = 0; j < 1600; ++j) error = std::max(error, std::abs(r[j] - j / 2048.0));
    CHECK(error == 0.0);
}

TEST_CASE("Slip Deck latches the duration until it finishes and can run as a continuous clock") {
    ModuleHarness h(stock("timewarp"));
    h.set("time", 20);
    h.run(100);
    h.set("time", 10);
    h.run(2000);
    CHECK(rises(h.output("land")) == std::vector<std::int64_t>{960, 1440, 1920});
}

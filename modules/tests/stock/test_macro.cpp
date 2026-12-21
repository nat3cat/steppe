// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <cmath>
#include <string>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("macro: all eight controls start at the patch value and glide across a range change") {
    ModuleHarness h(stock("macro"));
    for (int k = 1; k <= 8; ++k) h.set("macro_" + std::to_string(k), 10 * k);
    h.set("smooth", 10);
    h.run(1);
    h.set("range", 1);
    h.run(480);
    for (int k = 1; k <= 8; ++k) {
        const auto& v = h.output("out_" + std::to_string(k));
        const double x = k * 0.1;
        CHECK(v[0] == doctest::Approx(x));
        CHECK(v[1] < v[0]);
        CHECK(v[480] == doctest::Approx(2 * x - 1 + (1 - x) * std::exp(-1.0)));
    }
}

TEST_CASE("macro: per-voice cable changes and zero smoothing reach the right jack immediately") {
    ModuleHarness h(stock("macro"));
    h.set("smooth", 0);
    h.set("macro_4", 50);
    h.modulate("macro_4", 2, [](int c, std::int64_t i) { return i < 7 ? 0 : 1 - 2 * c; }, 25);
    h.modulate("range", 2, [](int c, std::int64_t) { return c; }, 1);
    h.run(32);
    CHECK(h.channels("out_4") == 2);
    CHECK(h.output("out_4")[6] == 0.5);
    CHECK(h.output("out_4")[7] == 0.75);
    CHECK(h.output("out_4", 1)[6] == 0);
    CHECK(h.output("out_4", 1)[7] == -0.5);
    CHECK(h.output("out_5", 1)[7] == -1);
}

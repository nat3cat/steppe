// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Equal Divisions distinguishes pitch snapping from keyboard remapping") {
    ModuleHarness h(stock("tuning"));
    h.set("steps", 24);
    h.input("in", 3, constant(5.25 / 12.0));
    h.modulate("mapping", 3, [](int c, std::int64_t) { return c; }, 1.0);
    h.run(1);
    CHECK(h.output("pitch")[0] * 24.0 == doctest::Approx(11.0));
    CHECK(h.output("pitch", 1)[0] * 24.0 == doctest::Approx(5.0));
    CHECK(h.output("pitch", 2)[0] * 24.0 == doctest::Approx(5.25));
    CHECK(h.output("next", 2)[0] * 24.0 == doctest::Approx(6.25));
    CHECK(h.output("difference", 1)[0] * 24.0 == doctest::Approx(-5.5));
}

TEST_CASE("Equal Divisions spans a tritave in thirteen keys and wraps below a moving root") {
    ModuleHarness h(stock("tuning"));
    h.set("steps", 13);
    h.set("period", 2);
    h.set("mapping", 1);
    h.input("root", 1, constant(0.5));
    h.input("in", 1, [](int, std::int64_t n) { return 0.5 + (n < 100 ? -1.0 : 13.0) / 12.0; });
    h.run(160);
    CHECK(h.output("phase")[0] == doctest::Approx(12.0 / 13.0));
    CHECK(h.output("next")[0] == doctest::Approx(0.5));
    CHECK(h.output("phase")[100] == 0.0);
    CHECK(std::exp2(h.output("pitch")[100] - 0.5) == doctest::Approx(3.0));
    CHECK(rises(h.output("gate")) == std::vector<std::int64_t>{0, 100});
}

TEST_CASE("Equal Divisions can stretch the period while preserving a continuous keyboard bend") {
    ModuleHarness h(stock("tuning"));
    h.set("period", 3);
    h.set("custom", 1215);
    h.set("steps", 12);
    h.set("mapping", 2);
    h.set("fine", -15);
    h.input("strike", 1, pulseAt(0));
    h.input("in", 1, [](int, std::int64_t n) { return 1.0 + static_cast<double>(n) / 1200.0; });
    h.run(120);
    CHECK(h.output("pitch")[0] == doctest::Approx(1.0));
    CHECK(h.output("pitch")[100] == doctest::Approx(1.0 + 1215.0 / (1200.0 * 12.0)));
    CHECK(h.output("gate")[48] == 0.0);
}

TEST_CASE("Equal Divisions announces the first step on a newly returned voice") {
    ModuleHarness h(stock("tuning"));
    h.input("in", 2, constant(0.0));
    h.run(96);
    h.input("in", 1, constant(0.0));
    h.run(32);
    h.input("in", 2, constant(0.0));
    h.run(64);
    CHECK(rises(h.output("gate", 0)) == std::vector<std::int64_t>{0});
    CHECK(rises(h.output("gate", 1)) == std::vector<std::int64_t>{0, 128});
}

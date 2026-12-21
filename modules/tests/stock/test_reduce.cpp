// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("reduce: the loudest voice index can address another cable, with ties kept low") {
    ModuleHarness h(stock("reduce"));
    h.input("in", 3, [](int c, std::int64_t) { return c == 0 ? 0.5 : c == 1 ? -1.0 : 1.0; });
    h.run(1);
    CHECK(h.output("sum")[0] == 0.5);
    CHECK(h.output("mean")[0] == doctest::Approx(1.0 / 6.0));
    CHECK(h.output("energy")[0] == doctest::Approx(std::sqrt(0.75)));
    CHECK(h.output("low")[0] == -1.0);
    CHECK(h.output("high")[0] == 1.0);
    CHECK(h.output("winner")[0] == 0.5);
    ModuleHarness notes(stock("reduce"));
    notes.input("in", 3, [](int c, std::int64_t) { return 0.25 * c; });
    notes.input("select", 1, constant(h.output("winner")[0]));
    notes.run(1);
    CHECK(notes.output("out")[0] == 0.25);
    CHECK(notes.channels("out") == 1);
}
TEST_CASE("reduce: a missing voice never repeats the input's first channel") {
    ModuleHarness h(stock("reduce"));
    h.input("in", 1, constant(-0.8));
    h.set("voice", 2);
    h.run(1);
    CHECK(h.output("out")[0] == 0);
    CHECK(h.output("sum")[0] == -0.8);
    CHECK(h.output("winner")[0] == 0);
}

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("fan: a centered detune and rotated phases have no doubled endpoint") {
    ModuleHarness h(stock("fan"));
    h.set("drift", 12);
    h.set("offset", -90);
    h.input("pitch", 1, constant(-1));
    h.input("in", 1, constant(0.6));
    h.run(32);
    CHECK(h.channels("notes") == 4);
    CHECK(h.output("notes")[0] == doctest::Approx(-1.01));
    CHECK(h.output("notes", 3)[0] == doctest::Approx(-0.99));
    CHECK(h.output("line", 1)[0] == doctest::Approx(-1.0 / 3.0));
    CHECK(h.output("out", 3)[0] == 0.6);
    CHECK(h.output("turn")[0] == 0.75);
    CHECK(h.output("turn", 1)[0] == 0);
}
TEST_CASE("fan: one voice stays centered and wide cables determine minimum polyphony") {
    ModuleHarness h(stock("fan"));
    h.set("voices", 1);
    h.run(1);
    CHECK(h.output("line")[0] == 0);
    h.input("in", 7, constant(0.25));
    h.run(2);
    CHECK(h.channels("turn") == 7);
    CHECK(h.output("out", 6).back() == 0.25);
}

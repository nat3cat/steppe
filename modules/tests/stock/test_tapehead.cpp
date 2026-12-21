// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE(
    "CV Tapehead writes before reading and keeps a layered pass available for reverse playback") {
    ModuleHarness h(stock("tapehead"));
    h.set("length", 4);
    h.set("gap", -1);
    h.input("clock", 1, clockOf(160));
    h.input("in", 2, [](int c, std::int64_t n) {
        return (c ? -1.0 : 1.0) * static_cast<double>(n / 160) * 0.25;
    });
    h.run(640);
    CHECK(h.output("out")[480] == 0.75);
    CHECK(h.output("other")[480] == 0.5);
    CHECK(h.output("difference", 1)[480] == -0.125);
    h.set("retain", 75);
    h.run(640);
    CHECK(h.output("out")[640] == 0.25);
    CHECK(h.output("out")[1120] == 0.8125);
    h.input("punch", 1, constant(0));
    h.input("reset", 1, pulseAt(1280));
    h.set("speed", -0.5);
    h.run(500);
    CHECK(h.output("out")[1280] == 0.25);
    CHECK(h.output("other")[1280] == 0.8125);
    CHECK(h.output("out")[1440] == 0.53125);
    CHECK(h.output("out")[1600] == 0.8125);
    CHECK(rises(h.output("start")) == std::vector<std::int64_t>{0, 640, 1280});
}

TEST_CASE("CV Tapehead scans between cells while the clock is stopped and erases the hidden tail") {
    ModuleHarness h(stock("tapehead"));
    h.set("length", 3);
    h.input("clock", 1, clockOf(200));
    h.input("in", 1, [](int, std::int64_t n) { return n == 0 ? -1.0 : 1.0; });
    h.run(600);
    h.disconnect("clock");
    h.input("scan", 1, constant(0.125));
    h.run(32);
    CHECK(h.output("out").back() == -0.5);
    h.set("snap", 1);
    h.run(32);
    CHECK(h.output("out").back() == -1);
    h.set("length", 1);
    h.input("erase", 1, pulseAt(664));
    h.run(32);
    h.set("length", 32);
    h.input("scan", 1, constant(2.0 / 31.0));
    h.run(32);
    CHECK(h.output("out").back() == 0);
}

TEST_CASE("CV Tapehead reads fractional positions across the seam of a full 32 cell ring") {
    ModuleHarness h(stock("tapehead"));
    h.input("clock", 1, clockOf(160));
    h.set("length", 32);
    h.input("in", 1, [](int, std::int64_t n) { return n == 0 ? -1.0 : 1.0; });
    h.run(32 * 160);
    h.disconnect("clock");
    h.input("scan", 1, constant(0));
    h.set("offset", 31.5);
    h.set("gap", -31.5);
    h.run(32);
    CHECK(h.output("out").back() == 0.0);
    CHECK(h.output("other").back() == -1.0);
}

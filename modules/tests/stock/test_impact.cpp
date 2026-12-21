// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Impact exposes two calibrated contours and settles on the transposed body pitch") {
    ModuleHarness h(stock("impact"));
    h.set("base", 100);
    h.set("sweep", 36);
    h.set("fall", 50);
    h.set("decay", 500);
    h.input("trigger", 1, pulseAt(23));
    h.input("velocity", 1, constant(0.8));
    h.input("pitch", 2, [](int c, std::int64_t) { return c * 1.0; });
    h.run(25000);
    CHECK(peak(slice(h.output("out"), 0, 23)) == 0.0);
    CHECK(h.output("env")[23] == 0.8);
    CHECK(h.output("env")[24023] == doctest::Approx(0.0008));
    CHECK(h.output("bend")[23] == 3.0);
    CHECK(h.output("bend")[2423] == doctest::Approx(0.003));
    CHECK(frequency(slice(h.output("out"), 4800), 48000) ==
          doctest::Approx(100.0).epsilon(0.00001));
    CHECK(frequency(slice(h.output("out", 1), 4800), 48000) ==
          doctest::Approx(200.0).epsilon(0.00001));
    CHECK(peak(slice(h.output("knock"), 4800)) < 1e-6);
}

TEST_CASE("Impact can sweep upwards and choke a ringing strike") {
    ModuleHarness h(stock("impact"));
    h.set("sweep", -24);
    h.set("start", 90);
    h.set("snap", 0);
    h.set("decay", 5000);
    h.input("trigger", 1, clockOf(1200));
    h.input("choke", 1, [](int, std::int64_t n) { return n >= 480 && n < 2000 ? 1.0 : 0.0; });
    h.run(3000);
    CHECK(h.output("out")[0] == doctest::Approx(1.0));
    CHECK(h.output("bend")[0] == -2.0);
    CHECK(h.output("bend")[1] > -2.0);
    CHECK(peak(slice(h.output("out"), 1000, 2400)) < 1e-7);
    CHECK(h.output("out")[2400] == doctest::Approx(1.0));
}

TEST_CASE("Impact suppresses just the overtone when it would alias") {
    ModuleHarness h(stock("impact"), 8000);
    h.set("base", 2500);
    h.set("sweep", 0);
    h.input("trigger", 1, pulseAt(0));
    h.run(1000);
    CHECK(peak(h.output("out")) > 0.7);
    CHECK(peak(h.output("knock")) == 0.0);
}

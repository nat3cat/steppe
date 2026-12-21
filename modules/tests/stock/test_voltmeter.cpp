// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("voltmeter: exact DC, peak and RMS use the current window including its opening sample") {
    ModuleHarness h(stock("voltmeter"));
    h.input("in", 16, [](int c, std::int64_t i) {
        return (i == 0 ? 2.0 : i == 1 ? -1.0 : 0.25) * (1 - c / 16.0);
    });
    h.input("reset", 1, pulseAt(12));
    h.run(20);
    CHECK(h.channels("peak") == 16);
    CHECK(h.output("peak")[11] == 2);
    CHECK(h.output("over")[11] == 1);
    CHECK(h.output("over", 8)[11] == 0);
    CHECK(h.output("dc")[1] == 0.5);
    CHECK(h.output("rms")[1] == doctest::Approx(std::sqrt(2.5)));
    CHECK(h.output("rms", 15)[1] == doctest::Approx(std::sqrt(2.5) / 16));
    for (auto key : {"dc", "peak", "rms"}) CHECK(h.output(key)[12] == 0.25);
    CHECK(h.output("over")[12] == 0);
}
TEST_CASE("voltmeter: free-running peak releases and true RMS converges on a sine") {
    ModuleHarness h(stock("voltmeter"));
    h.set("retain", 10);
    h.set("span", 50);
    h.input("in", 1, [](int, std::int64_t i) { return i == 0 ? 2.0 : sine(i, 1000); });
    h.run(48000);
    CHECK(h.output("peak")[480] == 2.0);
    CHECK(h.output("peak")[481] < 2.0);
    CHECK(h.output("peak").back() == doctest::Approx(1.0));
    CHECK(h.output("rms").back() == doctest::Approx(std::sqrt(0.5)).epsilon(0.002));
    CHECK(std::abs(h.output("dc").back()) < 0.004);
}

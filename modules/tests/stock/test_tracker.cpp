// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("tracker: tuning is stable across rates from bass to treble and on a bright note") {
    for (int sr : {8000, 44100, 48000, 96000, 384000})
        for (double hz : {41.20344, 82.40689, 220.0, 440.0, 1174.659}) {
            CAPTURE(sr);
            CAPTURE(hz);
            ModuleHarness h(stock("tracker"), sr);
            h.set("low", 35);
            h.input("in", 1, [=](int, std::int64_t n) {
                const double p = 2.0 * kPi * n * hz / sr;
                return 0.3 * std::sin(p) + 0.4 * std::sin(2 * p) + 0.15 * std::sin(3 * p);
            });
            h.run(sr / 5);
            CHECK(h.output("gate").back() == 1.0);
            const double cents =
                1200 * (h.output("pitch").back() - std::log2(hz / 261.6255653005986));
            CAPTURE(cents);
            CHECK(std::abs(cents) < 6.0);
            CHECK(h.output("confidence").back() > 0.92);
        }
}
TEST_CASE("tracker: separate attacks retrigger, silence clears the gate and keeps pitch") {
    ModuleHarness h(stock("tracker"));
    h.input("in", 2, [](int c, std::int64_t n) {
        if (c == 1) return sine(n, 1000);
        if (n >= 14400) return 0.0;
        return sine(n, n < 7200 ? 220 : 440, 0.4);
    });
    h.run(20000);
    CHECK(h.channels("pitch") == 1);
    CHECK(h.output("quantized")[6000] == -0.25);
    CHECK(h.output("quantized")[13600] == 0.75);
    CHECK(h.output("velocity")[13600] > 0.4);
    CHECK(h.output("gate")[13600] == 1.0);
    CHECK(h.output("gate").back() == 0.0);
    CHECK(h.output("pitch").back() == doctest::Approx(0.75).epsilon(0.01));
    CHECK(rises(h.output("gate")) == rises(h.output("change")));
}
TEST_CASE("tracker: rejects DC and low level hum") {
    ModuleHarness h(stock("tracker"));
    h.input("in", 1, [](int, std::int64_t n) { return 0.3 + sine(n, 100, 0.0001); });
    h.run(16000);
    CHECK(rises(h.output("gate")).empty());
}
TEST_CASE("tracker: no octave jumps on a bright chromatic scale at ordinary device rates") {
    for (int sr : {44100, 48000, 96000})
        for (int key = 29; key <= 88; ++key) {
            const double hz = 440.0 * std::exp2((key - 69) / 12.0);
            CAPTURE(sr);
            CAPTURE(key);
            CAPTURE(hz);
            ModuleHarness h(stock("tracker"), sr);
            h.set("low", 41);
            h.input("in", 1, [=](int, std::int64_t n) {
                const double p = 2.0 * kPi * n * hz / sr;
                return 0.32 * std::sin(p) + 0.55 * std::sin(2 * p) + 0.1 * std::sin(4 * p);
            });
            h.run(sr / 8);
            CHECK(h.output("gate").back() == 1);
            const double cents = 1200 * (h.output("pitch").back() - (key - 60) / 12.0);
            CAPTURE(cents);
            CHECK(std::abs(cents) < 8.0);
        }
}

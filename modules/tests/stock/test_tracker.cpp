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

TEST_CASE("tracker: a ringing A under F does not turn the lead into a bass note") {
    // The old note in a room and the new reed sound nearly four and
    // five times in the same interval. There is no F two octaves down.
    for (int sr : {8000, 44100, 48000, 96000}) {
        CAPTURE(sr);
        ModuleHarness h(stock("tracker"), sr);
        h.set("clarity", 70);
        h.set("glide", 0);
        h.input("in", 1, [=](int, std::int64_t n) {
            const double t = static_cast<double>(n) / sr;
            const double a = std::sin(2 * kPi * 440 * t);
            if (t < 0.15) return 0.4 * a;
            const double p = 2 * kPi * 349.22823 * t;
            return 0.4 * (std::sin(p) + 0.31 * std::sin(3 * p) + 0.23 * std::sin(5 * p)) +
                   0.23 * a * std::exp(-1.5 * (t - 0.15));
        });
        h.run(sr * 2 / 5);
        CHECK(h.output("quantized")[sr / 8] == doctest::Approx(9.0 / 12));
        const auto& note = h.output("quantized");
        const auto& gate = h.output("gate");
        int falseBass = 0;
        for (int i = sr * 15 / 100; i < sr / 5; ++i)
            if (gate[i] == 1.0 && note[i] < 0.0) ++falseBass;
        CHECK(falseBass == 0);
        int onPitch = 0;
        for (int i = sr / 5; i < sr * 2 / 5; ++i)
            if (gate[i] == 1.0 && std::abs(12 * note[i] - 5) < 0.01) ++onPitch;
        CHECK(onPitch == sr / 5);
    }
}

TEST_CASE("tracker: follow real octave drops even when only the second and third harmonics sound") {
    for (double hz : {110.0, 220.0})
        for (double fundamental : {0.0, 0.15}) {
            CAPTURE(hz);
            CAPTURE(fundamental);
            ModuleHarness h(stock("tracker"), 48000);
            h.input("in", 1, [=](int, std::int64_t n) {
                if (n < 7200) return sine(n, 440, 0.4);
                const double p = 2 * kPi * hz * n / 48000.0;
                return fundamental * std::sin(p) + 0.60 * std::sin(2 * p) + 0.22 * std::sin(3 * p);
            });
            h.run(14400);
            CHECK(h.output("quantized")[6000] == 0.75);
            CHECK(h.output("gate").back() == 1.0);
            CHECK(h.output("quantized").back() == doctest::Approx(0.75 + std::log2(hz / 440)));
        }
}

TEST_CASE("tracker: follow a quiet fundamental beneath a bright second harmonic") {
    for (int sr : {8000, 44100, 48000, 96000})
        for (int key : {41, 45, 53, 60}) {
            CAPTURE(sr);
            CAPTURE(key);
            const double hz = 440.0 * std::exp2((key - 69) / 12.0);
            ModuleHarness h(stock("tracker"), sr);
            h.set("low", 35);
            h.input("in", 1, [=](int, std::int64_t n) {
                const double p = 2 * kPi * hz * n / sr;
                return 0.10 * std::sin(p) + 0.60 * std::sin(2 * p) + 0.15 * std::sin(4 * p);
            });
            h.run(sr / 4);
            CHECK(h.output("gate").back() == 1);
            CHECK(h.output("quantized").back() == doctest::Approx((key - 60) / 12.0));
        }
}

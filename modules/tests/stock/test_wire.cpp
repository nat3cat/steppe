// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <complex>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

namespace {
// Compare the fundamental's phase and magnitude in two short windows
// against the requested note, without counting its overtones as crossings.
std::complex<double> component(const std::vector<double>& y, int start, int length, double hz,
                               double rate) {
    std::complex<double> value{};
    for (int j = 0; j < length; ++j) {
        const double weight = 1.0 - std::cos(2 * kPi * j / length);
        const double angle = -2 * kPi * hz * (start + j) / rate;
        value += y[start + j] * weight * std::complex<double>(std::cos(angle), std::sin(angle));
    }
    return value * (2.0 / length);
}
}  // namespace

TEST_CASE("Wire keeps its fundamental and decay when changing bridge loss and dispersion") {
    for (int rate : {8000, 48000, 384000}) {
        for (double hz : {73.42, 440.0, 1318.51}) {
            CAPTURE(rate);
            CAPTURE(hz);
            ModuleHarness h(stock("wire"), rate);
            h.set("tone", 7500);
            h.set("stiff", 50);
            h.set("pickup", 50);
            h.set("pick", 50);
            h.set("hard", 0);
            h.set("decay", 1200);
            h.input("pitch", 2, constant(octaveOf(hz)));
            h.input("pluck", 1, pulseAt(0));
            h.modulate("tone", 2, [](int c, std::int64_t) { return -4.0 * c; }, 1.0);
            h.modulate("stiff", 2, [](int c, std::int64_t) { return 2.0 * c - 1.0; }, 50.0);
            const int n = rate / 8;
            h.run(3 * n);
            for (int c = 0; c < 2; ++c) {
                CAPTURE(c);
                const auto& y = h.output("out", c);
                const auto a = component(y, n, n, hz, rate);
                const auto b = component(y, 2 * n, n, hz, rate);
                REQUIRE(std::abs(a) > 0.04);
                const auto difference = std::arg(b / a) * rate / (2 * kPi * n);
                const double cents = 1200.0 * std::log2(1.0 + difference / hz);
                const double decay = -3.0 * n / (rate * std::log10(std::abs(b / a)));
                CHECK(std::abs(cents) < 0.02);
                CHECK(decay == doctest::Approx(1.2).epsilon(0.005));
            }
        }
    }
}

TEST_CASE("Wire picking at a node suppresses its harmonic and the pick lasts one cycle") {
    ModuleHarness h(stock("wire"));
    h.set("pick", 50);
    h.set("hard", 100);
    h.input("pitch", 2, constant(octaveOf(200)));
    h.input("pluck", 1, pulseAt(0));
    h.modulate("pick", 2, [](int c, std::int64_t) { return -1.0 * c; }, 25);
    h.run(2400);
    const auto centered = slice(h.output("attack"), 0, 240);
    const auto off = slice(h.output("attack", 1), 0, 240);
    CHECK(binPower(centered, 2) < 1e-16);
    CHECK(binPower(centered, 3) / binPower(centered, 1) == doctest::Approx(1.0 / 9.0));
    CHECK(binPower(off, 2) / binPower(off, 1) == doctest::Approx(0.5));
    CHECK(peak(slice(h.output("attack"), 241)) == 0.0);
    CHECK(peak(slice(h.output("out"), 500)) > 0.15);
}

TEST_CASE("Wire stiffness raises overtones without a transposition") {
    ModuleHarness h(stock("wire"));
    h.set("hard", 100);
    h.set("pick", 15);
    h.set("tone", 16000);
    h.set("stiff", 0);
    h.input("pitch", 2, constant(octaveOf(200)));
    h.input("pluck", 1, pulseAt(0));
    h.modulate("stiff", 2, [](int c, std::int64_t) { return c * 1.0; }, 100);
    h.run(14400);
    const auto plain = slice(h.output("bridge"), 480);
    const auto metal = slice(h.output("bridge", 1), 480);
    CHECK(peakHz(plain, 598, 605, 48000) == doctest::Approx(600).epsilon(0.001));
    CHECK(std::abs(peakHz(metal, 598, 605, 48000) - 601.5) < 0.3);
    CHECK(amplitudeAt(metal, 200, 48000) > 0.05);
}

TEST_CASE("Wire receives external vibration and can be muted without another pluck") {
    ModuleHarness h(stock("wire"));
    h.input("pitch", 1, constant(octaveOf(300)));
    h.input("in", 1, [](int, std::int64_t n) { return n < 2400 ? sine(n, 300, 0.1) : 0.0; });
    h.input("damp", 1, [](int, std::int64_t n) { return n >= 4800 ? 1.0 : 0.0; });
    h.run(9600);
    CHECK(peak(h.output("attack")) == 0);
    CHECK(rms(slice(h.output("out"), 2700, 4500)) > 0.06);
    CHECK(peak(slice(h.output("out"), 8500)) < 1e-7);
}

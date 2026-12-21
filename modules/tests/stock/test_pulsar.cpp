// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Pulsar interpolates two harmonics at a fixed formant and exposes the window") {
    ModuleHarness h(stock("pulsar"));
    h.set("formant", 1350);
    h.set("track", 0);
    h.input("pitch", 2, [](int c, std::int64_t) { return octaveOf(c == 0 ? 300 : 600); });
    h.run(9600);
    for (int c = 0; c < 2; ++c) {
        const auto& tone = h.output("carrier", c);
        CHECK(amplitudeAt(tone, 1200, 48000) == doctest::Approx(c == 0 ? 0.5 : 0.75));
        CHECK(amplitudeAt(tone, c == 0 ? 1500 : 1800, 48000) ==
              doctest::Approx(c == 0 ? 0.5 : 0.25));
        const auto& window = h.output("window", c);
        CHECK(*std::min_element(window.begin(), window.end()) >= 0.0);
        CHECK(peak(window) <= 1.0);
        double error = 0.0;
        const auto& y = h.output("out", c);
        for (std::size_t i = 0; i < y.size(); ++i)
            error = std::max(error, std::abs(y[i] - window[i] * tone[i]));
        CHECK(error == 0.0);
    }
}

TEST_CASE("Pulsar doublets project onto odd or even harmonic families") {
    ModuleHarness h(stock("pulsar"));
    h.input("phase", 1, [](int, std::int64_t n) { return static_cast<double>(n % 160) / 160; });
    h.modulate("doublet", 2, [](int c, std::int64_t) { return c == 0 ? -1.0 : 1.0; }, 100);
    h.run(9600);
    for (int c = 0; c < 2; ++c) {
        const auto& y = h.output("out", c);
        CHECK(rms(y) > 0.1);
        double mismatch = 0.0;
        for (std::size_t i = 80; i < y.size(); ++i) {
            const double pair = c == 0 ? y[i] + y[i - 80] : y[i] - y[i - 80];
            mismatch = std::max(mismatch, std::abs(pair));
        }
        CHECK(mismatch < 1e-10);
    }
}

TEST_CASE("Pulsar shortens low packets and limits sidebands on high notes") {
    constexpr int n = 1024, cycles = 91;
    ModuleHarness h(stock("pulsar"));
    h.set("tight", 100);
    h.input("pitch", 2,
            [](int c, std::int64_t) { return octaveOf(c == 0 ? 120 : 48000.0 * cycles / n); });
    h.run(2 * n);
    CHECK(mean(h.output("window")) < 0.1);
    CHECK(mean(h.output("window", 1)) > 0.20);
    CHECK(rms(h.output("out", 1)) > 0.1);
    CHECK(inharmonicDb(slice(h.output("out", 1), n), cycles) < -110);
}

TEST_CASE("Pulsar guards the upper carrier's sidebands between two harmonics") {
    constexpr int n = 1024, cycles = 177;
    constexpr double f = 48000.0 * cycles / n;
    ModuleHarness h(stock("pulsar"));
    h.set("formant", 1.4 * f);
    h.set("track", 0);
    h.set("tight", 100);
    h.input("pitch", 1, constant(octaveOf(f)));
    h.run(2 * n);
    const auto y = slice(h.output("out"), n);
    CHECK(amplitudeAt(y, f, 48000) > 0.3);
    CHECK(amplitudeAt(y, 2 * f, 48000) > 0.18);
    CHECK(inharmonicDb(y, cycles) < -110);
}

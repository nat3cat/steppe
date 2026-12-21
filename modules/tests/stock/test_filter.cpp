// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <cmath>
#include <limits>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Filter tracks pitch and FM and keeps its four spectral taps coherent") {
    const auto& code = stock("filter");
    CHECK(code.info().name == "Filter");
    ModuleHarness h(code);
    h.set("cutoff", 1000);
    h.set("resonance", 0);
    h.set("fm_depth", -2);
    h.set("shape", 50);
    h.input("in", 3, [](int c, std::int64_t n) { return sine(n, 250.0 * (1 << c), 0.2); });
    h.input("pitch", 3, [](int c, std::int64_t) { return c - 1.0; });
    h.input("fm", 1, constant(0.5));
    h.run(8192);
    REQUIRE(h.channels("low") == 3);
    for (int c = 0; c < 3; ++c) {
        const double hz = 250.0 * (1 << c);
        for (const auto key : {"low", "band", "high"})
            CHECK(gainAt(h.output(key, c), hz, 48000, 2048) ==
                  doctest::Approx(0.1).epsilon(0.0001));
        CHECK(peak(slice(h.output("notch", c), 2048)) < 1e-12);
        const auto& bp = h.output("band", c);
        const auto& hp = h.output("high", c);
        const auto& scan = h.output("scan", c);
        for (std::size_t n : {1, 57, 4096, 5003})
            CHECK(scan[n] == doctest::Approx(0.5 * (bp[n] + hp[n])));
    }
}

TEST_CASE("Filter slopes, resonant gain and drive are independent") {
    ModuleHarness h(stock("filter"));
    h.input("in", 3,
            [](int c, std::int64_t n) { return sine(n, c == 2 ? 1000.0 : 4000.0 * (c + 1), 0.1); });
    h.modulate("resonance", 3, [](int c, std::int64_t) { return c == 2 ? 1.0 : 0.0; }, 60);
    h.run(12000);
    for (const auto key : {"low", "low24"}) {
        const double fall = 20 * std::log10(gainAt(h.output(key, 0), 4000, 48000, 2048) /
                                            gainAt(h.output(key, 1), 8000, 48000, 2048));
        CHECK(fall == doctest::Approx(std::string_view(key) == "low" ? 12.0 : 24.0).epsilon(0.15));
    }
    CHECK(gainAt(h.output("low", 2), 1000, 48000, 2048) > 0.4);
    ModuleHarness drive(stock("filter"));
    drive.set("cutoff", 12000);
    drive.input("in", 1, [](int, std::int64_t n) { return sine(n, 200, 0.5); });
    drive.modulate("drive", 2, [](int c, std::int64_t) { return double(c); }, 100);
    drive.run(12000);
    for (int c : {0, 1}) {
        const auto y = slice(drive.output("low", c), 2400);
        const double third = amplitudeAt(y, 600, 48000) / amplitudeAt(y, 200, 48000);
        if (c == 0)
            CHECK(third < 1e-6);
        else
            CHECK(third > 0.2);
    }
}

TEST_CASE("Filter starts from silence and sustains a clean sine under full resonance") {
    for (const double sr : {8000.0, 48000.0, 384000.0}) {
        ModuleHarness h(stock("filter"), sr);
        h.set("cutoff", 440);
        h.set("resonance", 100);
        h.input("pitch", 2, [](int c, std::int64_t) { return double(c); });
        h.run(static_cast<std::int64_t>(sr * 0.4));
        for (int c : {0, 1}) {
            const auto y = slice(h.output("low", c), static_cast<std::size_t>(sr * 0.2));
            CHECK(frequency(y, sr) == doctest::Approx(440.0 * (1 + c)).epsilon(0.0001));
            CHECK(peak(y) > 0.6);
            CHECK(peak(y) < 0.71);
        }
    }
}

TEST_CASE("Filter bounds its state under rapid octave jumps and hot excitation") {
    ModuleHarness h(stock("filter"), 8000);
    h.set("drive", 100);
    h.set("resonance", 96);
    h.set("fm_depth", 8);
    h.input("in", 1, [](int, std::int64_t n) { return n % 7 < 3 ? -4.0 : 4.0; });
    h.input("fm", 1, [](int, std::int64_t n) { return n % 5 < 2 ? -1.0 : 1.0; });
    h.run(24000);
    for (const auto key : {"low", "band", "high", "notch", "low24", "scan"}) {
        const auto& y = h.output(key);
        CHECK(std::isfinite(rms(y)));
        CHECK(peak(y) < 8);
    }
}

TEST_CASE("Filter recovers when one bad upstream sample reaches the resonator") {
    ModuleHarness h(stock("filter"));
    h.input("in", 1, [](int, std::int64_t n) {
        return n == 5 ? std::numeric_limits<double>::quiet_NaN() : sine(n, 110, 0.5);
    });
    h.input("pitch", 1, [](int, std::int64_t n) {
        return n == 7 ? std::numeric_limits<double>::infinity() : 0.0;
    });
    h.run(4800);
    CHECK(std::isfinite(rms(h.output("low24"))));
    CHECK(peak(slice(h.output("low24"), 1000)) > 0.45);
}

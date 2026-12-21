// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <ostream>  // doctest prints string_view through it (MSVC STL)
#include <string_view>

#include "measure_sound.h"
#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("VCO keeps concert tuning, duty, sub division and a phase-aligned sine") {
    for (const double rate : {8000.0, 48000.0, 384000.0}) {
        CAPTURE(rate);
        ModuleHarness h(stock("vco"), rate);
        h.input("pitch", 2, [](int c, std::int64_t) { return octaveOf(220) + c; });
        h.set("pulse_width", 37);
        h.set("coarse", 5);
        h.set("fine", -50);
        h.input("exp_fm", 1, constant(0.25));
        h.set("fm_depth", -1.5);
        h.run(static_cast<int>(rate * 0.25));
        for (int c = 0; c < 2; ++c) {
            CAPTURE(c);
            const double hz = c == 0 ? 220.0 : 440.0;
            CHECK(frequency(slice(h.output("sine", c), 64), rate) ==
                  doctest::Approx(hz).epsilon(0.0001));
            CHECK(frequency(slice(h.output("sub", c), 64), rate) ==
                  doctest::Approx(hz / 2.0).epsilon(0.001));
            CHECK(mean(slice(h.output("pulse", c), 16)) == doctest::Approx(-0.26).epsilon(0.05));
            double error = 0.0;
            for (std::size_t n = 16; n < h.output("phase", c).size(); ++n) {
                error = std::max(error, std::abs(h.output("sine", c)[n] -
                                                 std::sin(2 * kPi * h.output("phase", c)[n])));
            }
            CHECK(error < 1e-14);
        }
    }
}

TEST_CASE("VCO keeps the top octave bright with low aliases in both directions") {
    constexpr int n = 1024, cycles = 89;
    constexpr double hz = 48000.0 * cycles / n;
    ModuleHarness h(stock("vco"));
    h.input("pitch", 1, constant(octaveOf(hz)));
    h.set("fm_index", 200);
    h.input("lin_fm", 2, [](int c, std::int64_t) { return -1.0 * c; });
    h.run(3 * n);
    for (int c = 0; c < 2; ++c) {
        CAPTURE(c);
        for (const std::string_view key : {"saw", "triangle", "pulse", "sub"}) {
            CAPTURE(key);
            const auto y = slice(h.output(key, c), n);
            const double aliases = inharmonicDb(y, key == "sub" ? cycles : 2 * cycles);
            CHECK(aliases < -82.0);
            CHECK(rms(y) > 0.45);
        }
        CHECK(gainAt(h.output("saw", c), 4.0 * hz, 48000, n) > 0.10);
        const auto& p = h.output("phase", c);
        CHECK((p[n + 1] - p[n]) * (c == 0 ? 1.0 : -1.0) > 0.0);
    }
}

TEST_CASE("VCO corrects moving PWM edges even with a frozen phase") {
    constexpr int n = 1024, cycles = 59;
    ModuleHarness h(stock("vco"));
    h.input("pitch", 1, constant(octaveOf(3000)));
    h.input("lin_fm", 1, [](int, std::int64_t i) { return i < 8 ? 0.0 : -1.0; });
    h.modulate(
        "pulse_width", 1,
        [](int, std::int64_t i) {
            const double t = static_cast<double>(i * cycles % n) / n;
            return 4.0 * std::abs(t - 0.5) - 1.0;
        },
        40.0);
    h.run(2 * n);
    CHECK(rms(slice(h.output("sine"), n)) < 1e-12);
    const auto y = slice(h.output("pulse"), n);
    CHECK(rms(y) > 0.85);
    CHECK(peak(y) < 1.13);
    CHECK(std::abs(mean(y)) < 1e-8);
    CHECK(inharmonicDb(y, cycles) < -80.0);
}

TEST_CASE("VCO hard sync restarts between samples and resets the sub divider") {
    constexpr int n = 2048, cycles = 31;
    ModuleHarness h(stock("vco"));
    h.input("pitch", 1, constant(octaveOf(1727.3)));
    h.input("sync", 1,
            [](int, std::int64_t i) { return static_cast<double>(i * cycles % n) / n - 0.5; });
    h.run(2 * n);
    for (const std::string_view key : {"saw", "triangle", "pulse", "sub", "sine"}) {
        CAPTURE(key);
        const auto y = slice(h.output(key), n);
        CHECK(rms(y) > 0.38);
        const double aliases = inharmonicDb(y, cycles);
        CHECK(aliases < -60.0);
    }
    // At the exact zero at n + 1024 the next sample starts a fresh cycle.
    CHECK(h.output("phase")[n + 1024 + 16 + 1] == doctest::Approx(1727.3 / 48000));
}

TEST_CASE("VCO drift depends on the seed and the voice, and vanishes at zero depth") {
    ModuleHarness a(stock("vco"), 48000, 52), b(stock("vco"), 48000, 7);
    for (auto* h : {&a, &b}) {
        h->input("pitch", 2, constant(0.0));
        h->run(16000);
        h->set("drift", 100);
        h->run(24000);
    }
    CHECK((slice(a.output("sine"), 0, 16000) == slice(b.output("sine"), 0, 16000)));
    CHECK((a.output("sine") != a.output("sine", 1)));
    CHECK((a.output("sine") != b.output("sine")));
    const auto hz = frequency(slice(a.output("sine"), 16000), 48000);
    CHECK(std::abs(1200.0 * octaveOf(hz)) <= 10.0);
}

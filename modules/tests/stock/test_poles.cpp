// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Pole & Zero separates the resonant frequency from its null under pitch tracking") {
    ModuleHarness h(stock("poles"));
    h.set("pole", 500);
    h.set("zero", 1500);
    h.set("q", 4);
    h.set("fill", 0);
    h.input("pitch", 2, [](int c, std::int64_t) { return double(c); });
    h.input("in", 2, [](int c, std::int64_t n) {
        return sine(n, 500.0 * (1 + c), 0.1) + sine(n, 1500.0 * (1 + c), 0.1);
    });
    h.run(16384);
    for (int c = 0; c < 2; ++c) {
        const auto& y = h.output("out", c);
        CHECK(gainAt(y, 500.0 * (1 + c), 48000, 4096) > 0.35);
        CHECK(gainAt(y, 1500.0 * (1 + c), 48000, 4096) < 1e-7);
        CHECK(y == h.output("null", c));
    }
}

TEST_CASE("Pole & Zero gives a dry and an all-pass path when frequencies and widths coincide") {
    ModuleHarness h(stock("poles"));
    h.set("pole", 1100);
    h.set("zero", 1100);
    h.set("q", 2);
    h.set("fill", 100);
    h.input("in", 1, [](int, std::int64_t n) { return sine(n, 1100, 0.5); });
    h.run(8192);
    const auto& out = h.output("out");
    const auto& reverse = h.output("reverse");
    const auto& null = h.output("null");
    double err = 0;
    for (std::size_t n = 0; n < out.size(); ++n) {
        err = std::max(err, std::abs(out[n] - sine(n, 1100, 0.5)));
        err = std::max(err, std::abs(0.5 * (out[n] + reverse[n]) - null[n]));
    }
    CHECK(err < 1e-12);
    CHECK(peak(slice(null, 2048)) < 1e-12);
    CHECK(gainAt(reverse, 1100, 48000, 2048) == doctest::Approx(0.5));
}

TEST_CASE(
    "Pole & Zero normalizes both extreme shelf directions and preserves reflected magnitude") {
    ModuleHarness h(stock("poles"));
    h.set("pole", 200);
    h.set("zero", 3000);
    h.set("q", 0.7);
    h.input("in", 3, [](int c, std::int64_t n) {
        return sine(n, c == 0 ? 20.0 : c == 1 ? 300.0 : 15000.0);
    });
    h.run(24000);
    for (int c = 0; c < 3; ++c) {
        const double hz = c == 0 ? 20.0 : c == 1 ? 300.0 : 15000.0;
        const double a = gainAt(h.output("out", c), hz, 48000, 4800);
        const double b = gainAt(h.output("reverse", c), hz, 48000, 4800);
        CHECK(a == doctest::Approx(b).epsilon(0.0001));
        if (c == 0) CHECK(a == doctest::Approx(1.0).epsilon(0.005));
        if (c == 2) CHECK(a < 0.005);
    }
}

TEST_CASE("Pole & Zero keeps the phase pair level across a sudden drop in Q") {
    ModuleHarness h(stock("poles"));
    h.set("pole", 1200);
    h.set("zero", 1200);
    h.set("fill", 100);
    h.set("q", 32);
    h.modulate("q", 1, [](int, std::int64_t n) { return n < 6000 ? 0.0 : -1.0; }, 32);
    h.input("in", 1, [](int, std::int64_t n) { return sine(n, 1200, 0.5); });
    h.run(8192);
    CHECK(peak(slice(h.output("reverse"), 6000)) < 0.55);
    CHECK(peak(h.output("out")) == doctest::Approx(0.5));
}

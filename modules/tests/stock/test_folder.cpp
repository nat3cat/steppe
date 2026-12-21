// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Wave Folder integrates the turns between samples even across multiple folds") {
    ModuleHarness h(stock("folder"));
    h.set("folds", 1);
    h.set("bias", 0);
    h.set("roundness", 0);
    const double input[] = {0, 0.5, 1, 2, 3, 7, 7, 0};
    const double expected[] = {0, 0.25, 0.75, 0.5, -0.5, 0, -1, 0.5 / 7};
    h.input("in", 1, [&](int, std::int64_t n) { return input[n]; });
    h.run(8);
    for (int i = 0; i < 8; ++i) CHECK(h.output("out")[i] == doctest::Approx(expected[i]));
    CHECK(peak(h.output("even")) < 1e-12);
}

TEST_CASE("Wave Folder separates parity while moving bias and preserves silence") {
    ModuleHarness h(stock("folder"));
    h.input("in", 3, [](int c, std::int64_t n) { return (1.0 - c) * sine(n, 220); });
    h.modulate("bias", 1, [](int, std::int64_t n) { return sine(n, 160); }, 100);
    h.run(4096);
    const auto& even = h.output("even");
    const auto& odd = h.output("odd");
    const auto& total = h.output("out");
    const auto& reverse = h.output("out", 2);
    CHECK(peak(h.output("out", 1)) == 0.0);
    CHECK(peak(odd) > 0.2);
    CHECK(peak(even) > 0.2);
    double err = 0;
    for (std::size_t n = 0; n < total.size(); ++n) {
        err = std::max(err, std::abs(odd[n] + even[n] - total[n]));
        err = std::max(err, std::abs(even[n] - odd[n] - reverse[n]));
    }
    CHECK(err < 1e-12);
}

TEST_CASE("Wave Folder reduces inharmonic aliases compared with sampling a triangle directly") {
    constexpr int frames = 2048, cycles = 119;
    auto input = [](int, std::int64_t n) { return std::sin(2 * kPi * n * cycles / frames); };
    ModuleHarness h(stock("folder"));
    h.set("folds", 4);
    h.set("bias", 0);
    h.set("roundness", 0);
    h.input("in", 1, input);
    h.run(2 * frames);
    std::vector<double> naive;
    for (int i = 0; i < frames; ++i) {
        const double x = 4 * input(0, i);
        naive.push_back(2 / kPi * std::asin(std::sin(0.5 * kPi * x)));
    }
    const auto y = slice(h.output("out"), frames);
    const double direct = inharmonicDb(naive, cycles);
    const double integrated = inharmonicDb(y, cycles);
    CAPTURE(direct);
    CAPTURE(integrated);
    CHECK(integrated < direct - 3.0);
    CHECK(rms(y) > 0.35);
}

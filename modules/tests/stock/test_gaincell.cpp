// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Gain Timing links stereo envelopes exactly through attack, hold and release") {
    ModuleHarness h(stock("gaincell"));
    h.set("link", 100);
    h.input("target", 2, [](int c, std::int64_t n) {
        return c == 1 && n >= 100 && n < 5000 ? std::pow(10.0, -12.0 / 20) : 1.0;
    });
    h.runSplit(9000, {7, 89, 1, 17});
    for (const auto key : {"gain", "holding", "rest"}) {
        const bool identical = h.output(key, 0) == h.output(key, 1);
        CHECK(identical);
    }
}

TEST_CASE("Gain Timing moves in dB and holds the deepest cut for the specified frame count") {
    for (const int rate : {8000, 48000, 384000}) {
        ModuleHarness h(stock("gaincell"), rate);
        h.set("attack", 2);
        h.set("hold", 1);
        h.set("release", 4);
        const auto ms = rate / 1000;
        h.input("target", 1, [ms](int, std::int64_t n) { return n < 2 * ms ? 0.1 : 1.0; });
        h.runSplit(7 * ms, {17, 61, 5});
        const auto& y = h.output("gain");
        const auto& held = h.output("holding");
        const double deepest = -20 * (1 - std::exp(-1.0));
        CHECK(20 * std::log10(y[2 * ms - 1]) == doctest::Approx(deepest));
        CHECK(y[2 * ms - 1] == y[3 * ms - 1]);
        CHECK(held[2 * ms - 1] == 0.0);
        CHECK(held[2 * ms] == 1.0);
        CHECK(held[3 * ms - 1] == 1.0);
        CHECK(held[3 * ms] == 0.0);
        CHECK(20 * std::log10(y.back()) == doctest::Approx(deepest * std::exp(-1.0)));
    }
}

TEST_CASE("Gain Timing links the deepest cut across channels, including a full mute") {
    ModuleHarness h(stock("gaincell"));
    h.set("attack", 0);
    h.set("hold", 0);
    h.set("release", 0);
    h.modulate("link", 3, [](int c, std::int64_t) { return 0.5 * c; }, 100);
    h.input("target", 3,
            [](int c, std::int64_t n) { return c == 0 ? (n == 0 ? 0.25 : 0.0) : 1.0; });
    h.run(2);
    CHECK(h.output("gain", 0)[0] == doctest::Approx(0.25));
    CHECK(h.output("gain", 1)[0] == doctest::Approx(0.625));
    CHECK(h.output("gain", 2)[0] == doctest::Approx(0.25));
    CHECK(h.output("gain", 2)[1] == 0.0);
    CHECK(h.output("rest", 2)[1] == 1.0);
    h.disconnect("target");
    h.run(1);
    CHECK(h.output("gain", 2)[2] == 1.0);
}

TEST_CASE("Gain Timing links only connected target channels when another cable is wider") {
    ModuleHarness h(stock("gaincell"));
    h.set("link", 100);
    h.set("attack", 0);
    h.modulate("release", 4, constant(1), 10);
    h.input("target", 2, [](int c, std::int64_t) { return c == 0 ? 0.4 : 0.9; });
    h.run(1);
    CHECK(h.channels("gain") == 4);
    for (int c = 0; c < 4; ++c) CHECK(h.output("gain", c)[0] == doctest::Approx(0.4));
}

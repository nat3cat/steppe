// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Rail Clipper applies independent hard rails relative to another signal") {
    ModuleHarness h(stock("clipper"));
    h.set("top", 0.5);
    h.set("bottom", -0.25);
    h.set("positive", 0);
    h.set("negative", 0);
    h.input("in", 1, [](int, std::int64_t n) { return (n - 128) / 64.0; });
    h.input("reference", 1, constant(0.125));
    h.input("rail", 4, [](int c, std::int64_t) { return c * 0.5; });
    h.run(257);
    for (int c = 0; c < 4; ++c) {
        const double span = std::min(1.0, c * 0.5);
        const double upper = 0.125 + 0.5 * span, lower = 0.125 - 0.25 * span;
        for (int i = 0; i < 257; ++i) {
            const double x = (i - 128) / 64.0;
            CHECK(h.output("out", c)[i] == std::clamp(x, lower, upper));
            CHECK(h.output("out", c)[i] + h.output("peaks", c)[i] == x);
            CHECK(h.output("above", c)[i] == (x > upper ? 1 : 0));
            CHECK(h.output("below", c)[i] == (x < lower ? 1 : 0));
        }
    }
}

TEST_CASE("Rail Clipper joins each knee with a continuous slope and exposes its derivative") {
    ModuleHarness h(stock("clipper"));
    h.set("positive", 100);
    h.set("negative", 50);
    h.set("bottom", -0.5);
    h.set("top", 1);
    h.input("in", 1, [](int, std::int64_t n) { return (n - 2048) / 1024.0; });
    h.runSplit(4097, {1, 3, 31, 7});
    const auto& y = h.output("out");
    const auto& s = h.output("slope");
    CHECK(y[0] == -0.5);
    CHECK(y[2048 - 768] == -0.5);
    CHECK(y[2048 - 512] == -0.4375);
    CHECK(y[2048 - 256] == -0.25);
    CHECK(y[2048] == 0);
    CHECK(y[2048 + 1024] == 0.75);
    CHECK(y[4096] == 1);
    double derivativeError = 0;
    double recovery = 0;
    for (int i = 1; i < 4096; ++i) {
        derivativeError = std::max(derivativeError, std::abs((y[i + 1] - y[i - 1]) * 512 - s[i]));
        recovery = std::max(recovery, std::abs((i - 2048) / 1024.0 - y[i] - h.output("peaks")[i]));
        REQUIRE(y[i] >= y[i - 1]);
    }
    CHECK(derivativeError < 0.0005);
    CHECK(recovery < 1e-13);
}

TEST_CASE("Rail Clipper is memoryless across voices, including the four phases of a Send") {
    ModuleHarness h(stock("clipper"));
    h.input("in", 16, [](int c, std::int64_t n) { return sine(n * 4 + c % 4, 9317.0, 1.4); });
    h.run(384);
    ModuleHarness single(stock("clipper"), 192000);
    single.input("in", 1, [](int, std::int64_t n) { return sine(n, 9317.0, 1.4); });
    single.run(4 * 384);
    for (int c = 0; c < 16; ++c)
        for (int i = 0; i < 384; ++i)
            CHECK(h.output("out", c)[i] == single.output("out")[4 * i + c % 4]);
}

TEST_CASE(
    "Rail Clipper follows a moving reference and a collapsing supply without losing the input") {
    ModuleHarness h(stock("clipper"));
    h.set("top", 0.45);
    h.set("bottom", -0.33);
    h.set("positive", 92);
    h.set("negative", 41);
    h.input("in", 1, [](int, std::int64_t n) { return sine(n, 1031, 1.6); });
    h.input("reference", 2, [](int c, std::int64_t n) { return sine(n, 141, c ? 0.4 : -0.4); });
    h.input("rail", 1, [](int, std::int64_t n) { return (n % 257) / 256.0; });
    h.run(4096);
    double error = 0;
    for (int c = 0; c < 2; ++c) {
        for (int i = 0; i < 4096; ++i) {
            const double span = (i % 257) / 256.0;
            const double ref = sine(i, 141, c ? 0.4 : -0.4);
            const double y = h.output("out", c)[i];
            const double x = sine(i, 1031, 1.6);
            error = std::max(error, std::abs(y + h.output("peaks", c)[i] - x));
            error =
                std::max(error, std::abs(y - std::clamp(y, ref - 0.33 * span, ref + 0.45 * span)));
        }
    }
    CHECK(error < 1e-14);
}

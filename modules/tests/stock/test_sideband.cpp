// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Sideband translates a chord in Hz and rejects the opposite shift by at least 65 dB") {
    ModuleHarness h(stock("sideband"));
    h.set("shift", 67);
    h.input("in", 1, [](int, std::int64_t n) { return sine(n, 220, 0.25) + sine(n, 8040, 0.25); });
    h.input("speed", 2, [](int c, std::int64_t) { return c == 0 ? 1.0 : -1.0; });
    h.run(48000);
    for (int c = 0; c < 2; ++c) {
        const double delta = c == 0 ? 67.0 : -67.0;
        for (const double hz : {220.0, 8040.0}) {
            const auto gain = [&](const char* key, double f) {
                return gainAt(h.output(key, c), f, 48000, 24000);
            };
            CHECK(gain("up", hz + delta) == doctest::Approx(0.25).epsilon(0.0001));
            CHECK(gain("down", hz - delta) == doctest::Approx(0.25).epsilon(0.0001));
            CHECK(gain("ring", hz + delta) == doctest::Approx(0.125).epsilon(0.0001));
            CHECK(gain("ring", hz - delta) == doctest::Approx(0.125).epsilon(0.0001));
            CHECK(gain("up", hz - delta) < 0.25 * 0.00056);
            CHECK(gain("down", hz + delta) < 0.25 * 0.00056);
        }
    }
}

TEST_CASE("Sideband keeps accurate quadrature at the ends of the sample rate range") {
    for (const double sr : {8000.0, 384000.0}) {
        ModuleHarness h(stock("sideband"), sr);
        h.input("in", 1, [](int, std::int64_t n) { return std::sin(2 * kPi * n / 8.0); });
        h.input("phase", 1, [](int, std::int64_t n) { return (n % 32) / 32.0; });
        h.run(24576);
        const auto& y = h.output("up");
        CHECK(gainAt(y, 5 * sr / 32, sr, 8192) > 0.999);
        CHECK(gainAt(y, 3 * sr / 32, sr, 8192) < 0.00056);
        CHECK(gainAt(h.output("real"), sr / 8, sr, 8192) > 0.999);
        CHECK(gainAt(h.output("quad"), sr / 8, sr, 8192) > 0.999);
    }
}

TEST_CASE("Sideband resets at the edge and obeys a patched rotation even while stopped") {
    ModuleHarness h(stock("sideband"));
    h.set("shift", 1200);
    h.input("reset", 1, pulseAt(7));
    h.input("in", 1, constant(0.7));
    h.run(17);
    CHECK(h.output("cycle")[6] == doctest::Approx(0.15));
    CHECK(h.output("cycle")[7] == 0.0);
    CHECK(h.output("cycle")[8] == doctest::Approx(0.025));
    h.input("phase", 1, constant(-0.75));
    h.run(1);
    CHECK(h.output("cycle").back() == 0.25);
    CHECK(h.output("up").back() == doctest::Approx(-h.output("quad").back()));
    CHECK(h.output("down").back() == doctest::Approx(h.output("quad").back()));
}

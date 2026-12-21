// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <complex>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("tonestack: the wiper reconstructs from the two loaded end voltages") {
    ModuleHarness h(stock("tonestack"));
    h.set("treble", 30);
    h.input("in", 1, [](int, std::int64_t n) { return sine(n, 110) + sine(n, 3400); });
    h.run(1200);
    double worst = 0.0;
    const double gb = 1.0 / 75.1, gt = 1.0 / 175.1;
    for (std::size_t n = 0; n < 1200; ++n) {
        const double v = h.output("out")[n];
        const double current = (h.output("bottom")[n] - v) * gb + (h.output("top")[n] - v) * gt;
        worst = std::max(worst, std::abs(current - v * 0.001));
    }
    CHECK(worst < 1e-12);
}
TEST_CASE("tonestack: the passive network blocks DC, scoops the mids and opens up at either end") {
    ModuleHarness h(stock("tonestack"));
    h.input("in", 4, [](int c, std::int64_t n) {
        if (c == 0) return 1.0;
        return sine(n, c == 1 ? 100.0 : c == 2 ? 600.0 : 5000.0);
    });
    h.run(48000);
    CHECK(std::abs(h.output("out").back()) < 1e-5);
    const double bass = gainAt(h.output("out", 1), 100, 48000, 24000);
    const double middle = gainAt(h.output("out", 2), 600, 48000, 24000);
    const double top = gainAt(h.output("out", 3), 5000, 48000, 24000);
    CHECK(bass > middle * 1.1);
    CHECK(top > middle * 1.5);
    CHECK(middle > 0.01);
}
TEST_CASE("tonestack: raising the mid pot changes the voltage on the bass node too") {
    ModuleHarness h(stock("tonestack"));
    h.modulate("middle", 2, [](int c, std::int64_t) { return c == 0 ? -0.5 : 0.5; }, 100);
    h.input("in", 1, [](int, std::int64_t n) { return sine(n, 440); });
    h.run(36000);
    // Independently solve the five phasor node equations, with the
    // bilinear frequency for a 440 Hz sine. Leave the wiper in the
    // network so this checks the star elimination in the module too.
    using C = std::complex<double>;
    const C s{0.0, 96000.0 * std::tan(kPi * 440.0 / 48000.0)};
    for (int c = 0; c < 2; ++c) {
        using Row = std::array<C, 6>;
        std::array<Row, 5> rows{};
        const auto branch = [&](std::size_t a, std::size_t b, C admittance) {
            rows[a][a] += admittance;
            rows[b][b] += admittance;
            rows[a][b] -= admittance;
            rows[b][a] -= admittance;
        };
        // X, T, B, M, wiper. All parts in SI units.
        rows[0][0] = rows[0][5] = 1.0 / 68000.0;
        rows[1][1] = rows[1][5] = s * 330e-12;
        rows[3][3] = 1.0 / (100.0 + 25000.0 * c);
        rows[4][4] = 1.0e-6;
        branch(0, 2, s * 68e-9);
        branch(0, 3, s * 22e-9);
        branch(1, 4, 1.0 / 112600.0);
        branch(2, 4, 1.0 / 137600.0);
        branch(2, 3, 1.0 / 451000.0);
        for (std::size_t i = 0; i < rows.size(); ++i) {
            const C diagonal = rows[i][i];
            for (C& v : rows[i]) v /= diagonal;
            for (std::size_t j = 0; j < rows.size(); ++j)
                if (j != i) {
                    const C factor = rows[j][i];
                    for (std::size_t k = 0; k < 6; ++k) rows[j][k] -= factor * rows[i][k];
                }
        }
        CHECK(gainAt(h.output("bottom", c), 440, 48000, 24000) ==
              doctest::Approx(std::abs(rows[2][5])).epsilon(1e-5));
        CHECK(gainAt(h.output("out", c), 440, 48000, 24000) ==
              doctest::Approx(std::abs(rows[4][5])).epsilon(1e-5));
    }
    CHECK(rms(slice(h.output("bottom", 1), 24000)) > rms(slice(h.output("bottom"), 24000)));
}

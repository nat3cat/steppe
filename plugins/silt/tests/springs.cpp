// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <vector>

#include "../../common/tests/stock_engine.h"
#include "supple/script_native.h"

namespace supple::script::silt_test {
#include "../script/projection.h"
}  // namespace supple::script::silt_test

namespace {
using supple::test::StockEngine;
namespace model = supple::script::silt_test;

TEST(the_integrals_match_both_directions_of_a_clipped_stroke) {
    // The anchor on the return journey need not be the mirror image of
    // the one on the way out. Include cases where just one stop is hit.
    for (const auto& [low, high, down, up] :
         {std::array{.43, .22, .15, -.08}, std::array{.55, .85, .11, -.39},
          std::array{.9, 1.3, -.16, -.16}, std::array{1.2, .6, .3, .08},
          std::array{1.4, 1.5, 0., 0.}, std::array{.3, .3, 0., 0.}}) {
        model::Stroke response;
        response.half(down, low, high, -1.);
        response.half(up, low, high, 1.);
        constexpr int n = 32768;
        std::array<double, 11> terms{};
        for (int i = 0; i < n; ++i) {
            const double angle = (i + .5) * (2. * std::numbers::pi / n);
            const double q = i < n / 2 ? down : up;
            const double force = std::clamp(std::cos(angle) - q, -low, high);
            terms[0] += .5 * force;
            for (int k = 1; k <= 5; ++k) {
                terms[k] += force * std::cos(k * angle);
                terms[k + 5] += force * std::sin(k * angle);
            }
        }
        for (int k = 0; k < 11; ++k)
            CHECK_NEAR(response.terms[k] / std::numbers::pi, 2. * terms[k] / n, 1.e-8);
    }
}

TEST(an_impulse_across_a_block_boundary_reaches_every_tap_after_one_sample) {
    for (const int sr : {22050, 44100, 48000, 96000, 192000, 384000})
        for (int quality = 0; quality < 4; ++quality)
            for (int tap = 0; tap < 3; ++tap) {
                StockEngine p;
                p.set("Oversampling", quality);
                p.set("Listen", tap);
                p.set("Drive", 16.);
                p.set("Bias", .65);
                CHECK(p.activate(sr, 1, 1, 1));
                CHECK(p.latency() == 1);
                supple::NoEvents none;
                double x = .375;
                double* bus[]{&x};
                p.process<double>(bus, bus, 1, none, nullptr);
                CHECK(x == 0.);
                p.process<double>(bus, bus, 1, none, nullptr);
                if (tap == 2)
                    CHECK(x == .375);
                else
                    CHECK(std::abs(x) > .01);
                CHECK(p.safetyResets() == 0);
            }
}

TEST(a_rising_note_cannot_reuse_the_force_for_a_quiet_stroke) {
    for (int quality = 0; quality < 4; ++quality) {
        StockEngine p;
        p.set("Drive", 42.);
        p.set("Hardness", .75);
        p.set("Memory", .35);
        p.set("Bias", .9);
        p.set("DC block", 0.);
        p.set("Recover", 0.);
        p.set("Oversampling", quality);
        CHECK(p.activate(48000, 64, 2, 2));
        constexpr double pitch[] = {5838., 18444.};
        double largest = 0.;
        supple::NoEvents none;
        for (int k = 0; k < 48; ++k) {
            double x[2][64];
            for (int c = 0; c < 2; ++c)
                for (int j = 0; j < 64; ++j) {
                    const int i = k * 64 + j;
                    const double level = .0001 + .9 / (1. + std::exp((1500 - i) / 5.));
                    x[c][j] = level * std::sin(2. * std::numbers::pi * pitch[c] * i / 48000. + .31);
                }
            double* bus[]{x[0], x[1]};
            p.process<double>(bus, bus, 64, none, nullptr);
            for (const auto& side : x)
                for (double y : side) largest = std::max(largest, std::abs(y));
        }
        CHECK(largest * std::pow(10., 42. / 20.) < 2.2);
        CHECK(largest * std::pow(10., 42. / 20.) > .9);
        CHECK(p.safetyResets() == 0);
    }
}

using Output = std::array<std::vector<double>, 2>;
Output switches(int block) {
    StockEngine p;
    p.set("Drive", 16.);
    p.set("Tilt", 3.);
    p.set("Memory", .8);
    CHECK(p.activate(48000, block, 2, 2));
    Output x;
    for (auto& side : x) side.resize(14400);
    for (int i = 0; i < 14400; ++i) {
        x[0][i] = .24 * std::sin(i * .66);
        x[1][i] = i < 1139 ? x[0][i] : .17 * std::cos(i * .37);
    }
    supple::NoEvents none;
    int at = 0;
    for (int j = 0; j < 24; ++j) {
        p.set("Place", (j / 2) % 3);
        p.set("Oversampling", j % 4);
        p.set("Bias", .04 * j);
        const int end = (j + 1) * 600;
        while (at < end) {
            double* bus[]{x[0].data() + at, x[1].data() + at};
            const int n = std::min(end - at, block);
            p.process<double>(bus, bus, n, none, nullptr);
            at += n;
        }
        CHECK(p.latency() == 1);
    }
    CHECK(p.safetyResets() == 0);
    return x;
}

TEST(switching_rates_and_parking_either_bank_keeps_the_sample_clock) {
    const auto reference = switches(512);
    CHECK(reference == switches(37));
    CHECK(reference == switches(1));
}
}  // namespace

SUPPLE_TEST_MAIN

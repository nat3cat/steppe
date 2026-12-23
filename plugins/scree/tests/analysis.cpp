// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <cmath>

#include "../../common/tests/stock_engine.h"
#include "supple/script_native.h"

namespace supple::script::hills {
#include "../script/analysis.h"
}  // namespace supple::script::hills
namespace S = supple::script::hills;
using supple::dsp::kPi;

TEST(phase_prediction_ignores_wraps_loudness_and_placement) {
    S::Line bin;
    for (double step : {.13, 1.85, 3.141, 4.5, 5.3}) {
        for (int j = 0; j < 250; ++j) {
            const double angle = step * j;
            const double a = .05 + std::abs(std::sin(.13 * j));
            const double b = .15 + std::abs(std::cos(.12 * j));
            bin.observe(a * std::cos(angle), a * std::sin(angle), b * std::cos(angle + .35),
                        b * std::sin(angle + .35), 1.0);
            if (j >= 2) CHECK_NEAR(bin.motion, 0.0, 1e-12);
        }
        bin.observe(0, 0, 0, 0, 1.0);
        CHECK(bin.motion == 0.0);
        // A new attack needs two rotations before it can be trusted.
        bin.observe(1, 0, -1, 0, 1);
        CHECK(bin.motion == 1.0);
        bin.observe(0, 1, 0, -1, 1);
        CHECK(bin.motion == 1.0);
        bin.observe(-1, 0, 1, 0, 1);
        CHECK_NEAR(bin.motion, 0.0, 1e-12);
    }
}

TEST(random_treble_needs_both_energy_and_bandwidth) {
    S::Voice voice;
    S::Line line;
    line.hiss = 1.;
    line.motion = 1.;
    line.p = .3;
    voice.hear(line, 8500);
    voice.decide(-60, -12);
    CHECK(voice.drive == 0.);
    for (int j = 0; j < 24; ++j) voice.hear(line, 3200 + 100 * j);
    voice.decide(-60, -12);
    CHECK(voice.drive == 1.);
    voice.clear();
    line.p = 1.e-10;
    for (int j = 0; j < 24; ++j) voice.hear(line, 3200 + 100 * j);
    voice.decide(-60, -12);
    CHECK(voice.drive == 0.);
    voice.clear();
    line.p = .03;
    line.motion = 0.;
    for (int j = 0; j < 24; ++j) voice.hear(line, 3200 + 100 * j);
    voice.decide(-60, -12);
    CHECK(voice.drive == 0.);
}

TEST(two_shoulders_ignore_the_main_lobe_and_protect_edges) {
    S::Bands levels;
    levels.clear();
    for (int k = 0; k <= 512; ++k) {
        double y = k >= 256 ? .25 : .01;
        if (k >= 63 && k <= 65) y += k == 64 ? 1. : .25;
        levels.add(y);
    }
    CHECK_NEAR(levels.shoulders(0, 8), .01, 1e-12);
    CHECK_NEAR(levels.shoulders(64, 8), .01, 1e-12);
    CHECK_NEAR(levels.shoulders(256, 8), .25, 1e-12);
    CHECK_NEAR(levels.shoulders(512, 8), .25, 1e-12);
    S::Line a, b;
    for (double phase : {.13, 1., kPi - .17, 1.76 * kPi}) {
        const double x = std::cos(phase), y = std::sin(phase);
        a.observe(x, y, 0, 0, 1.0);
        b.observe(-x * .5, -y * .5, 0, 0, 1.0);
        CHECK_NEAR(a.same(b), 1., 1e-12);
        b.observe(y, -x, 0, 0, 1.0);
        CHECK_NEAR(a.same(b), 0., 1e-12);
    }
}
SUPPLE_TEST_MAIN

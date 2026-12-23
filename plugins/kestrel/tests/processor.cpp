// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <random>

#include "../../common/tests/stock_engine.h"
#include "supple/script_native.h"

namespace supple::script::limiting {
#include "../../common/script/crest.h"
#include "../../common/script/window_mean.h"
#include "../script/envelope.h"
}  // namespace supple::script::limiting

namespace L = supple::script::limiting;
using supple::test::StockEngine;

TEST(the_mean_drops_every_sample_once_and_leaves_no_rounding_after_silence) {
    for (int length : {1, 2, 13, 744, 19200}) {
        L::WindowMean box;
        box.prepare(length);
        double result = 0.;
        for (int i = 0; i < length; ++i) result = box.push(.7);
        CHECK_NEAR(result, .7, 1e-11);
        for (int i = 0; i < length; ++i) result = box.push(.11);
        CHECK_NEAR(result, .11, 1e-11);
        for (int i = 0; i < length * 2; ++i) result = box.push(0.);
        CHECK(result == 0.);
    }
}

TEST(the_smoothed_gain_covers_the_complete_support_of_every_peak_before_the_safety_clamp) {
    std::mt19937 rng{815};
    for (int lead : {0, 1, 2, 3, 4, 7, 10, 31, 66, 225, 504, 1001, 3456, 6912})
        for (int guard : {0, 24}) {
            L::Talon env;
            env.prepare(48000., lead, guard);
            std::deque<double> recent;
            for (int i = 0; i < 8 * (lead + 1) + 350; ++i) {
                const double sample =
                    rng() % 93 == 0 ? 0.01 * (rng() % 50000) : std::abs(std::sin(i * .061) * 1.02);
                const double knee = .01 * (rng() % 1201);
                recent.push_back(L::demand(20. * std::log10(std::max(1.e-12, sample)), knee));
                env.follow(sample, sample, knee, .8, .98);
                if (i < lead) continue;
                if (static_cast<int>(recent.size()) > lead + 2 * guard + 1) recent.pop_front();
                const double vote = *std::max_element(recent.begin(), recent.end() - lead);
                CHECK(env.peak >= vote - 2e-10);
                CHECK(env.cut >= vote - 2e-10);
            }
        }
}

TEST(linking_the_hit_and_recovery_are_independent) {
    for (double impact : {0., .3, 1.})
        for (double recovery : {0., .6, 1.}) {
            StockEngine engine;
            engine.set("Impact", impact);
            engine.set("Return", recovery);
            engine.set("Ceiling", -12.);
            engine.set("Lookahead", 0.);
            engine.set("Release", 50.);
            engine.set("Weight", 0.);
            engine.activate(48000., 4096, 2, 2);
            std::array<double, 4096> l{}, r{};
            l[0] = 1.;
            r.fill(.01);
            double* channels[] = {l.data(), r.data()};
            engine.process(channels, channels, 4096);
            CHECK_NEAR(20. * std::log10(l[0]), -12., 1.e-6);
            CHECK_NEAR(20. * std::log10(r[0]), -40. - 12. * impact, 1.e-6);
            CHECK_NEAR(20. * std::log10(r[2400]), -40. - 12. * recovery / std::exp(1.), 1.e-6);
        }
}

TEST(phase_rotated_quarter_rate_tone_can_hide_three_decibels_between_the_samples) {
    for (int detector : {0, 1}) {
        StockEngine engine;
        engine.set("Detector", detector);
        engine.set("Ceiling", -1.);
        engine.set("Weight", 0.);
        engine.activate(48000., 4096, 1, 1);
        std::array<double, 4096> x{};
        double* channel = x.data();
        for (int i = 0; i < 4096; ++i) x[i] = (i % 4 < 2 ? .85 : -.85);
        engine.process(&channel, &channel, 4096);
        const double peak = std::abs(x.back()) * std::sqrt(2.);
        if (detector == 0)
            CHECK(x.back() == .85 || x.back() == -.85);
        else
            CHECK_NEAR(20. * std::log10(peak), -1., .035);
    }
}

SUPPLE_TEST_MAIN

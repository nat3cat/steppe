// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <numeric>
#include <vector>

#include "../../common/tests/stock_engine.h"
#include "supple/script_native.h"

namespace supple::script::compare {
#include "../../common/script/spectrum.h"

constexpr int kTaps = 48, kHalf = 24;
#include "../../common/script/loudness.h"

#include "../script/gates.h"
#include "../script/map.h"
}  // namespace supple::script::compare
namespace M = supple::script::compare;
using supple::dsp::kPi;

TEST(one_packed_transform_retains_the_direction_of_every_line) {
    auto samples = std::make_unique<supple::script::SharedArray<float, 24576>>();
    auto graph = std::make_unique<M::Projection>();
    auto p = std::make_unique<M::Panorama>();
    for (double fs : {22050., 44100., 48000., 96000., 192000., 384000.}) {
        M::SpectrumTap input;
        input.tune(fs);
        for (int i = 0; i < static_cast<int>(fs * 2.31); ++i) {
            const double t = 2 * kPi * i / fs;
            const double bass = .15 * std::sin(51.8 * t);
            const double centre = .26 * std::sin(213. * t);
            const double high = .13 * std::sin(1265. * t);
            const double angle = 5204. * t;
            input.push(*samples, centre + bass + high + .11 * std::sin(angle),
                       centre - bass + .11 * std::cos(angle));
        }
        p->valid = false;
        p->last = 0;
        graph->measure(*p, *samples, input.clock, fs, 0);
        graph->select(*p);
        auto band = [&](double f) { return static_cast<int>(std::round(graph->fft.column(f))); };
        const int sub = band(51.8), mid = band(213), one = band(1265), quadrature = band(5204);
        CHECK_NEAR(graph->fft.peak(51.), 51.8, .10);
        CHECK_NEAR(p->db[sub], 20 * std::log10(.15), .5);
        CHECK_NEAR(p->db[one], 20 * std::log10(.13) - 3.0103, .55);
        CHECK_NEAR(p->leaning(one), -1, .001);
        CHECK_NEAR(p->leaning(quadrature), 0, .001);
        CHECK_NEAR(p->correlation(sub), -1, .001);
        CHECK_NEAR(p->correlation(mid), 1, .001);
        CHECK_NEAR(p->correlation(quadrature), 0, .001);
        CHECK(p->mono(sub) < -70.);
        CHECK_NEAR(p->mono(mid), 0, .001);
        CHECK_NEAR(p->mono(one), -3.0103, .001);
        CHECK_NEAR(p->mono(quadrature), -3.0103, .001);
        auto broad = std::make_unique<M::Panorama>();
        broad->widen(*p);
        CHECK_NEAR(broad->correlation(sub), -1, .0001);
        CHECK_NEAR(broad->leaning(one), -1, .0001);
        CHECK_NEAR(broad->correlation(quadrature), 0, .0001);
        CHECK_NEAR(broad->mono(mid), 0, .0001);
    }
}

TEST(moving_gates_match_a_sorted_pass_and_forget_old_blocks) {
    auto tree = std::make_unique<M::Distribution>();
    for (int pass = 0; pass < 4; ++pass) {
        tree->clear();
        CHECK(tree->integrated() == -120.);
        CHECK(tree->weight(1) == 0.);
        CHECK(tree->spread() == 0.);
        std::vector<double> powers;
        for (int i = 0; i < 40000; ++i) {
            // A long quiet entrance followed by groups of rising level.
            const double level = -75. + .33 * ((i * 19 + 7 * pass) % 77) + .0011 * i;
            const double power = std::pow(10., .1 * (level + .691));
            tree->add(level, power);
            if (level >= -70.) powers.push_back(power);
            if (i % 2381 != 2380) continue;
            const double mean = std::accumulate(powers.begin(), powers.end(), 0.) / powers.size();
            double total = 0.;
            int n = 0;
            std::vector<double> gated;
            for (double v : powers) {
                if (v >= .1 * mean) {
                    total += v;
                    ++n;
                }
                if (v >= .01 * mean) gated.push_back(v);
            }
            std::sort(gated.begin(), gated.end());
            auto levelAt = [&](double p) {
                return M::lufs(
                    gated[static_cast<std::size_t>(std::llround((gated.size() - 1) * p))]);
            };
            CHECK_NEAR(tree->integrated(), M::lufs(total / n), .013);
            CHECK_NEAR(tree->spread(), levelAt(.95) - levelAt(.10), .04);
        }
    }
}
SUPPLE_TEST_MAIN

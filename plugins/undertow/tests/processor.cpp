// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <random>

#include "../../common/tests/stock_engine.h"
#include "supple/script_native.h"

namespace supple::script::dynamics {
#include "../../common/script/crest.h"
#include "../../common/script/key_cuts.h"
#include "../script/dynamics.h"
#include "../script/key_filter.h"
}  // namespace supple::script::dynamics

namespace D = supple::script::dynamics;
using supple::dsp::kPi;

TEST(the_sliding_peak_keeps_exactly_its_window_even_across_odd_block_boundaries) {
    D::Crest crest;
    std::mt19937 noise(6774);
    for (int width : {1, 2, 3, 4, 5, 6, 17, 34, 129, 220, 577, 4609}) {
        crest.prepare(width);
        std::deque<double> reference;
        for (int i = 0; i < width * 9 + 80; ++i) {
            const double x = i < 2 * width ? 2 * width - i : i < 4 * width ? 0.0 : noise() % 33;
            if (static_cast<int>(reference.size()) == width) reference.pop_front();
            reference.push_back(x);
            CHECK(crest.push(x) == *std::max_element(reference.begin(), reference.end()));
        }
    }
}

TEST(overlapping_knees_never_reverse_the_slope_or_pass_the_range) {
    D::CurveLaw curve;
    for (double ratio : {1., 1.01, 2., 20., 40.})
        for (double knee : {0., 1., 6., 24., 36.})
            for (double range : {0., 0.1, 2., 20., 36.}) {
                curve.set(-20., ratio, knee, range);
                double last = 0.;
                for (int i = 0; i <= 6000; ++i) {
                    const double input = -60. + .02 * i;
                    const double value = curve.reduction(input);
                    CHECK(value >= last - 1e-12);
                    CHECK(value <= last + .02 * (1 - 1. / ratio) + 1e-12);
                    CHECK(value <= range + 1e-12);
                    last = value;
                }
            }
}

TEST(recovery_depends_on_the_length_of_the_passage_at_equal_peak) {
    for (double rate : {8000., 44100., 48000., 96000., 384000.}) {
        D::Times t;
        t.set(rate, 0.2, 100., 0., 1.);
        D::Envelope bed, hit;
        for (int i = 0; i < rate * 2; ++i) bed.next(12., t);
        for (int i = 0; i < rate * .005; ++i) hit.next(12., t);
        CHECK_NEAR(bed.amount, 12., 1e-6);
        CHECK_NEAR(hit.amount, 12., 1e-6);
        for (int i = 0; i < rate * .1; ++i) {
            hit.next(0., t);
            bed.next(0., t);
        }
        CHECK(bed.amount > 9.);
        CHECK(hit.amount < 7.5);
        CHECK(bed.amount - hit.amount > 1.8);
    }
}

TEST(attack_hold_and_release_times_are_in_samples_at_the_project_rate) {
    for (double rate : {8000., 22050., 44100., 48000., 96000., 384000.}) {
        D::Times t;
        t.set(rate, 20., 100., 30., 0.);
        D::Envelope env;
        for (int i = 0; i < rate * .02; ++i) env.next(12., t);
        const double peak = 12. * (1. - std::exp(-1.));
        CHECK_NEAR(env.amount, peak, 1e-9);
        for (int i = 0; i < std::lround(rate * .03); ++i) env.next(0., t);
        CHECK_NEAR(env.amount, peak, 1e-9);
        for (int i = 0; i < rate * .1; ++i) env.next(0., t);
        CHECK_NEAR(env.amount, peak / std::exp(1.), 1e-9);
    }
}

TEST(the_filter_draws_the_same_key_the_engine_hears) {
    for (double rate : {8000., 44100., 96000., 192000.})
        for (double tilt : {-18., 0., 13.})
            for (double f : {50., 500., 1500., 3500.}) {
                D::KeyFilter key;
                key.prepare(rate);
                key.want.read(rate, 94., 4500., tilt);
                key.tune(true);
                double re = 0., im = 0.;
                for (int i = 0; i < rate * .12; ++i) {
                    const double y =
                        key.left.filter(i == 0 ? 1. : 0., key.hp, key.lp, key.now, key.pivot);
                    const double w = 2. * kPi * f * i / rate;
                    re += y * std::cos(w);
                    im += y * std::sin(w);
                }
                CHECK_NEAR(20. * std::log10(std::hypot(re, im)), key.want.response(rate, f), 1e-6);
            }
}

TEST(a_full_link_follows_the_louder_channel_and_an_unlinked_pair_keeps_two_envelopes) {
    for (double link : {0., .3, 1.}) {
        supple::test::StockEngine engine;
        engine.set("Channels", 0.);
        engine.set("Threshold", -24.);
        engine.set("Ratio", 4.);
        engine.set("Knee", 0.);
        engine.set("Link", link);
        engine.set("Attack", 0.1);
        engine.set("RMS", 0.);
        engine.activate(48000., 4096, 2, 2);
        std::array<double, 4096> l{}, r{};
        l.fill(1.);
        r.fill(.01);
        double* channels[] = {l.data(), r.data()};
        engine.process(channels, channels, 4096);
        CHECK_NEAR(20. * std::log10(l.back()), -18., 1e-6);
        CHECK_NEAR(20. * std::log10(r.back()), -40. - 18. * link, 1e-6);
    }
}

TEST(a_side_only_compressor_cannot_move_the_centre) {
    supple::test::StockEngine engine;
    engine.set("Channels", 3.);
    engine.set("Threshold", -36.);
    engine.set("Attack", 1.);
    engine.activate(48000., 4096, 2, 2);
    std::array<double, 4096> l{}, r{}, sum{};
    for (int i = 0; i < 4096; ++i) {
        l[i] = .4 * std::sin(.14 * i);
        r[i] = .15 * std::sin(.11 * i);
        sum[i] = l[i] + r[i];
    }
    double* channels[] = {l.data(), r.data()};
    engine.process(channels, channels, 4096);
    for (int i = 0; i < 4096; ++i) CHECK_NEAR(l[i] + r[i], sum[i], 1e-14);
    CHECK(std::abs(l.back() - r.back()) < .09);
}

TEST(a_side_only_compressor_obeys_the_curve_independently_of_a_changing_mid_signal) {
    supple::test::StockEngine engine;
    engine.set("Channels", 3.);
    engine.set("Threshold", 20. * std::log10(.25) - 24.);
    engine.set("Ratio", 3.);
    engine.set("RMS", 0.);
    engine.set("Attack", 1.);
    engine.activate(48000., 4096, 2, 2);
    std::array<double, 4096> l{}, r{};
    for (int i = 0; i < 4096; ++i) {
        const double mid = .6 * std::sin(.04 * i);
        const double side = i % 48 < 24 ? .25 : -.25;
        l[i] = mid + side;
        r[i] = mid - side;
    }
    double* channels[] = {l.data(), r.data()};
    engine.process(channels, channels, 4096);
    for (int i = 0; i < 4096; ++i) {
        const double removed = 16. * (1. - std::exp(-(i + 1) / 48.));
        const double expected = (i % 48 < 24 ? .5 : -.5) * std::pow(10., -.05 * removed);
        CHECK_NEAR(l[i] - r[i], expected, 1e-9);
        CHECK(std::abs(l[i] - r[i]) < .09 || i < 1024);
        CHECK_NEAR(.5 * (l[i] + r[i]), .6 * std::sin(.04 * i), 1e-14);
    }
}

SUPPLE_TEST_MAIN

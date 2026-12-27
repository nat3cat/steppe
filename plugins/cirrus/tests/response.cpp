// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <vector>

#include "../../common/tests/stock_engine.h"
#include "supple/script_native.h"

namespace supple::script::curves {
#include "../../common/script/decay.h"
#include "../../common/script/spectrum.h"
#include "../script/filter.h"
}  // namespace supple::script::curves

namespace C = supple::script::curves;
using supple::dsp::kPi;

TEST(the_bell_has_its_specified_width_and_an_exact_inverse_even_at_the_top) {
    for (double rate : {22050., 44100., 48000., 96000., 384000.})
        for (double f : {10., 31., 997., 15990., 21000., rate * 0.45}) {
            const double normalized = std::min(0.45, f / rate);
            for (double q : {0.12, 0.3, 1., 2., 12., 40.})
                for (double gain : {0.1, 3., 12., 24., 36.}) {
                    C::Shape up, down;
                    up.design(C::kBell, normalized, q, gain, 0);
                    down.design(C::kBell, normalized, q, -gain, 0);
                    const double foot = normalized / (std::hypot(1., .5 / q) + .5 / q);
                    C::Phasor a, b;
                    up.response(a, std::tan(kPi * normalized));
                    CHECK_NEAR(10. * std::log10(a.power()), gain, 1e-8);
                    up.response(a, std::tan(kPi * foot));
                    CHECK_NEAR(10. * std::log10(a.power()), gain * .5, 1e-8);
                    for (int i = 0; i < 91; ++i) {
                        const double t = std::tan(kPi * i / 182.);
                        up.response(a, t);
                        down.response(b, t);
                        CHECK(a.power() >= 1. - 1e-8);
                        CHECK(a.power() <= std::pow(10., gain / 10.) + 1e-8);
                        a.times(b.re, b.im);
                        CHECK_NEAR(a.re, 1., 1e-8);
                        CHECK_NEAR(a.im, 0., 1e-8);
                    }
                }
        }
}

TEST(the_graph_follows_the_audio_in_magnitude_and_phase) {
    for (int type = 0; type <= C::kPhase; ++type)
        for (int slope = 0; slope < (C::isEdge(type) ? 8 : 1); ++slope) {
            C::Memory memory;
            C::Shape shape;
            shape.design(type, 0.073, 1.5, -8., slope);
            const double freq = 0.047;
            C::Phasor h;
            shape.response(h, std::tan(kPi * freq));
            double x = 0., y = 0.;
            for (int i = 0; i < 4096; ++i) {
                const double impulse = memory.filter(shape, i == 0 ? 1. : 0.);
                x += impulse * std::cos(2 * kPi * freq * i);
                y -= impulse * std::sin(2 * kPi * freq * i);
            }
            CHECK_NEAR(x, h.re, 1e-9);
            CHECK_NEAR(y, h.im, 1e-9);
        }
}

TEST(the_spectrum_keeps_a_bass_line_in_opposite_polarity_at_the_right_pitch_and_level) {
    auto samples = std::make_unique<supple::script::SharedArray<float, 24576>>();
    auto view = std::make_unique<C::Spectrum>();
    for (double rate : {22050., 44100., 48000., 96000., 192000., 384000.}) {
        C::SpectrumTap tap;
        tap.tune(rate);
        const int frames = static_cast<int>(rate * 2.25);
        for (int i = 0; i < frames; ++i) {
            const double x = .5 * std::sin(2. * kPi * 41.2 * i / rate);
            tap.push(*samples, x, -x);
        }
        view->measure(*samples, tap.clock, rate);
        int peak = 0;
        for (int i = 1; i < C::kColumns; ++i)
            if (view->target[i] > view->target[peak]) peak = i;
        CHECK_NEAR(view->hz(peak), 41.2, .25);
        view->valid = false;
        view->last = 0;
        view->advance(*samples, tap.clock, rate, false);
        CHECK_NEAR(view->peak(42.0), 41.2, .09);
        CHECK_NEAR(view->level(41.2), -6.0206, .45);
        const double hold = view->level(41.2);
        view->advance(*samples, tap.clock + 30129, rate, true);
        CHECK(view->level(41.2) == hold);
        CHECK_NEAR(10. * std::log10(view->target[peak]), -6.0206, .45);
    }
}

TEST(a_side_only_band_cannot_change_the_mono_sum) {
    supple::test::StockEngine engine;
    engine.set("Band 1 Enabled", 1);
    engine.set("Band 1 Channel", C::kSide);
    engine.set("Band 1 Gain", 9);
    engine.set("Band 1 Frequency", 377);
    engine.activate(48000., 4096, 2, 2);
    std::array<double, 4096> left{}, right{}, mono{};
    for (int i = 0; i < 4096; ++i) {
        left[i] = .1 * std::sin(2 * kPi * 377. * i / 48000.);
        right[i] = .1 * std::sin(2 * kPi * 168. * i / 48000.);
        mono[i] = left[i] + right[i];
    }
    double* io[] = {left.data(), right.data()};
    engine.process(io, io, 4096);
    double delta = 0.;
    for (int i = 0; i < 4096; ++i) {
        CHECK_NEAR(left[i] + right[i], mono[i], 1e-12);
        delta = std::max(delta, std::abs(left[i]));
    }
    CHECK(delta > .18);
}

TEST(bypassing_then_reopening_a_high_q_band_on_silence_does_not_release_old_energy) {
    supple::test::StockEngine engine;
    engine.set("Band 1 Enabled", 1);
    engine.set("Band 1 Frequency", 50);
    engine.set("Band 1 Q", 40);
    engine.set("Band 1 Gain", 24);
    engine.activate(48000., 2048, 2, 2);
    std::array<double, 2048> l{}, r{};
    double* io[] = {l.data(), r.data()};
    for (int i = 0; i < 2048; ++i) l[i] = .1 * std::sin(2 * kPi * 50. * i / 48000.);
    engine.process(io, io, 2048);
    engine.set("Band 1 Bypass", 1);
    l.fill(0.);
    engine.process(io, io, 2048);
    CHECK(std::abs(l[0]) > 1e-5);
    CHECK(l[2047] == 0.);
    engine.set("Band 1 Bypass", 0);
    l.fill(0.);
    engine.process(io, io, 2048);
    for (double x : l) CHECK(x == 0.);
}

SUPPLE_TEST_MAIN

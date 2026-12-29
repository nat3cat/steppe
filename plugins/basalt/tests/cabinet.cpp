// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <numbers>
#include <vector>

#include "../../common/tests/stock_engine.h"
#include "supple/script_native.h"

namespace supple::script::basalt_test {
#include "../../common/script/gain_cache.h"
#include "../script/amplifier.h"

#include "../script/motor.h"

#include "../script/air.h"

#include "../script/response.h"
}  // namespace supple::script::basalt_test

namespace {
using supple::test::StockEngine;
namespace model = supple::script::basalt_test;

TEST(the_first_wavefront_and_the_dry_reference_share_a_single_frame) {
    for (int sr : {22050, 44100, 48000, 96000, 192000, 384000}) {
        for (int quality = 0; quality < 4; ++quality) {
            for (int tap : {0, 3, 4}) {
                StockEngine p;
                p.set("Oversampling", quality);
                p.set("Listen", tap);
                CHECK(p.activate(sr, 1, 1, 1));
                CHECK(p.latency() == 1);
                supple::NoEvents none;
                double input = .125;
                double* bus[]{&input};
                p.process<double>(bus, bus, 1, none, nullptr);
                CHECK(input == 0.);
                p.process<double>(bus, bus, 1, none, nullptr);
                if (tap == 4)
                    CHECK(input == .125);
                else
                    CHECK(std::abs(input) > 1.e-12);
                CHECK(p.safetyResets() == 0);
            }
        }
    }
}

TEST(high_notes_keep_the_grid_bound_on_a_sudden_attack) {
    for (int quality = 0; quality < 4; ++quality) {
        StockEngine p;
        p.set("Oversampling", quality);
        p.set("Head", 3);
        p.set("Listen", 3);
        p.set("Drive", 19.);
        p.set("Power", 6.);
        p.set("Output", 0.);
        p.set("Sag", 0.);
        CHECK(p.activate(48000, 64, 1, 1));
        double peak = 0.;
        supple::NoEvents none;
        for (int block = 0; block < 64; ++block) {
            double values[64];
            for (int j = 0; j < 64; ++j) {
                const int i = 64 * block + j;
                const double phase = 2. * std::numbers::pi * i / 48000.;
                const double level = i < 2048 ? .001 : .45;
                values[j] = level * (std::cos(18793. * phase) + std::sin(11425. * phase));
            }
            double* bus[]{values};
            p.process<double>(bus, bus, 64, none, nullptr);
            for (double y : values) peak = std::max(peak, std::abs(y));
        }
        CHECK(peak > .4);
        CHECK(peak < 1.35);
        CHECK(p.safetyResets() == 0);
    }
}

TEST(an_input_becoming_stereo_keeps_the_full_history_of_both_cabinets) {
    // A rigid supply makes two independent amps a reference for the split.
    for (int quality = 0; quality < 4; ++quality) {
        StockEngine pair, left, right;
        for (auto* engine : {&pair, &left, &right}) {
            engine->set("Oversampling", quality);
            engine->set("Head", 3);
            engine->set("Sag", 0.);
            engine->set("Align", 0.);
            engine->set("B distance", .8);
            engine->set("Blend", .5);
            const int channels = engine == &pair ? 2 : 1;
            CHECK(engine->activate(48000, 47, channels, channels));
        }
        supple::NoEvents none;
        for (int j = 0; j < 110; ++j) {
            double l[47], r[47], a[47], b[47];
            for (int k = 0; k < 47; ++k) {
                const int t = j * 47 + k;
                l[k] = a[k] = .2 * std::sin(t * .031);
                r[k] = b[k] = t < 2471 || t > 3829 ? l[k] : .15 * std::cos(.072 * t);
            }
            double* both[]{l, r};
            double* one[]{a};
            double* two[]{b};
            pair.process<double>(both, both, 47, none, nullptr);
            left.process<double>(one, one, 47, none, nullptr);
            right.process<double>(two, two, 47, none, nullptr);
            CHECK(std::equal(l, l + 47, a));
            CHECK(std::equal(r, r + 47, b));
        }
        CHECK(pair.safetyResets() == 0);
        CHECK(left.safetyResets() == 0);
        CHECK(right.safetyResets() == 0);
    }
}

TEST(the_drawing_predicts_the_phase_and_magnitude_of_both_mics) {
    for (const int rate : {22050, 48000, 96000}) {
        for (int box = 0; box < 4; ++box) {
            StockEngine p;
            const bool align = box % 2 != 0;
            const double brake = box / 3.;
            p.set("Head", 0);
            p.set("Speaker", box);
            p.set("Brake", brake);
            p.set("Edge", .71);
            p.set("Breakup", .96);
            p.set("A mic", box % 3);
            p.set("A distance", .012);
            p.set("A radius", .077);
            p.set("A angle", -21.);
            p.set("B mic", (box + 1) % 3);
            p.set("B distance", .758);
            p.set("B radius", 1.08);
            p.set("B angle", 43.);
            p.set("Align", align);
            p.set("Blend", .5);
            p.set("Spread", 1.);
            p.set("Output", 0.);
            CHECK(p.activate(rate, 512, 2, 2));
            model::Plot plot;
            model::Aim a, b;
            a.move(box % 3, .077, .012, -21.);
            b.move((box + 1) % 3, 1.08, .758, 43.);
            plot.update(rate, box, brake, .71, .96, a, b, align);
            plot.blendMics(.5, true);
            const int length = rate / 3;
            std::vector<double> l(length), r(length);
            l[0] = r[0] = .25;
            supple::NoEvents empty;
            for (int at = 0; at < length; at += 512) {
                double* bus[]{l.data() + at, r.data() + at};
                p.process<double>(bus, bus, std::min(512, length - at), empty, nullptr);
            }
            using Complex = std::complex<double>;
            for (int k = 0; k < model::kBins; k += 21) {
                Complex u{}, v{};
                const Complex turn = std::polar(1., -2. * std::numbers::pi * plot.freq(k) / rate);
                // The plot includes the difference in flight times.
                // Only the common processing delay precedes it.
                for (int i = length - 1; i >= 1; --i) {
                    u = u * turn + 4. * l[i];
                    v = v * turn + 4. * r[i];
                }
                CHECK_NEAR(u.real(), plot.a[k].x, 1.e-7);
                CHECK_NEAR(u.imag(), plot.a[k].y, 1.e-7);
                CHECK_NEAR(v.real(), plot.b[k].x, 1.e-7);
                CHECK_NEAR(v.imag(), plot.b[k].y, 1.e-7);
                const double actual = std::abs(u - v) * .5;
                if (actual > .002) CHECK_NEAR(20. * std::log10(actual), plot.sum[k], 1.e-4);
            }
            CHECK(p.safetyResets() == 0);
        }
    }
}

using Output = std::array<std::vector<double>, 2>;
Output moveMics(int block) {
    StockEngine p;
    p.set("Drive", 25);
    p.set("Sag", .91);
    CHECK(p.activate(48000, block, 2, 2));
    Output x;
    for (auto& side : x) side.resize(9000);
    for (int i = 0; i < 9000; ++i) {
        x[0][i] = .27 * std::sin(.031 * i);
        x[1][i] = .11 * std::cos(.072 * i);
    }
    int at = 0;
    supple::NoEvents empty;
    for (int j = 0; j < 30; ++j) {
        p.set("Head", j % 4);
        p.set("Oversampling", (j / 3) % 4);
        p.set("Speaker", (j / 2) % 4);
        p.set("A radius", .035 * j);
        p.set("B distance", .74 - .021 * j);
        p.set("Flip B", j % 2);
        p.set("A mic", j % 3);
        p.set("Align", (j / 7) % 2);
        p.set("Breakup", j * .03);
        const int end = (j + 1) * 300;
        while (at < end) {
            const int n = std::min(block, end - at);
            double* bus[]{x[0].data() + at, x[1].data() + at};
            p.process<double>(bus, bus, n, empty, nullptr);
            at += n;
        }
    }
    CHECK(p.safetyResets() == 0);
    return x;
}
TEST(swapping_heads_and_moving_mics_uses_a_continuous_clock) {
    const auto reference = moveMics(512);
    CHECK(reference == moveMics(1));
    CHECK(reference == moveMics(37));
}
TEST(a_third_solo_during_a_fade_keeps_coincident_mics_at_unity) {
    StockEngine plain, switched;
    for (auto* p : {&plain, &switched}) {
        p->set("B mic", 0);
        p->set("B distance", .045);
        p->set("B angle", 0.);
        p->set("B radius", .19);
        CHECK(p->activate(48000, 64, 1, 1));
    }
    supple::NoEvents empty;
    for (int j = 0; j < 24; ++j) {
        double x[64], y[64];
        for (int i = 0; i < 64; ++i) x[i] = y[i] = .26 * std::sin(.072 * (64 * j + i));
        double* a[]{x};
        double* b[]{y};
        switched.set("Listen", j % 3);
        plain.process<double>(a, a, 64, empty, nullptr);
        switched.process<double>(b, b, 64, empty, nullptr);
        for (int i = 0; i < 64; ++i) CHECK_NEAR(x[i], y[i], 1.e-12);
    }
}
}  // namespace

SUPPLE_TEST_MAIN

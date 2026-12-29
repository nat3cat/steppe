// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <vector>

#include "../../common/tests/stock_engine.h"
#include "supple/script_native.h"

namespace supple::script::whorl_test {
#include "../../common/script/divide.h"
#include "../../common/script/lookahead.h"
#include "../../common/script/ring.h"
#include "../../common/script/valve.h"

#include "../../common/script/travel.h"

#include "../../common/script/rotary.h"
}  // namespace supple::script::whorl_test
namespace W = supple::script::whorl_test;
using supple::dsp::kPi;

TEST(an_asymmetric_grid_integrates_in_both_directions) {
    for (double bias : {-.58, .0, .37, .58})
        for (double x : {-11., -.074, 1.2, 9.6})
            for (double y : {-2., -.074 + 1.e-13, .0, 1.2, 6.}) {
                double left = 0., right = 0.;
                constexpr int n = 16384;
                for (int j = 0; j < n; ++j) {
                    const double at = (j + .5) / n;
                    const double v = x + (y - x) * at;
                    const double r = v > 0. ? 1. - bias : 1. + bias;
                    const double u = v / (1.5 * r), s = 1. + u * u;
                    const double f = r * u / std::sqrt(s) * (1. + .5 / s);
                    left += f * (1. - at);
                    right += f * at;
                }
                W::Valve v;
                v.old = x;
                v.older = x;
                CHECK_NEAR(v.step(y, bias), 2. * left / n, 2.e-8);
                CHECK_NEAR(v.step(y, bias), 2. * right / n, 2.e-8);
                v.old = y;
                v.older = y;
                CHECK_NEAR(v.step(x, bias), 2. * right / n, 2.e-8);
            }
}

TEST(the_split_is_flat_and_in_phase_even_at_a_fractional_length) {
    for (double sr : {22050., 32000., 44100., 48000., 96000., 192000., 384000.}) {
        W::SplitLaw law;
        law.prepare(sr, 320.);
        for (double f : {320., 500., 733.33, 800., 1720., 2700.}) {
            law.set(f);
            W::Splitter filter;
            filter.prepare(law);
            double dc = 0., moment = 0., gain = 0., null = 0.;
            // Straddle the change of origin of both running sums.
            const int impulse = filter.length - 13;
            for (int i = 0; i < 3 * filter.length; ++i) {
                filter.push(i == impulse ? 1. : 0., law);
                const int j = i - impulse - law.centre;
                null = std::max(null, std::abs(filter.low + filter.high - (j == 0 ? 1. : 0.)));
                dc += filter.low;
                moment += filter.low * j * j;
                gain += filter.low * std::cos(2 * kPi * f * j / sr);
            }
            CHECK_NEAR(null, 0., 1.e-12);
            CHECK_NEAR(dc, 1., 1.e-9);
            CHECK_NEAR(moment, 0., 1.e-6);
            CHECK_NEAR(gain, .5, 1.e-9);
        }
    }
}

TEST(a_moving_crossover_preserves_the_sum_and_rejects_constant_input) {
    for (double sr : {22050., 48000., 192000.}) {
        W::SplitLaw law;
        law.prepare(sr, 320.);
        W::Splitter filter;
        filter.prepare(law);
        double peak = 0., null = 0.;
        for (int i = 0; i < 300000; ++i) {
            law.set(1420. + 1100. * std::sin(.00035 * i));
            filter.push(.3421, law);
            if (i < filter.length) continue;
            peak = std::max(peak, std::abs(filter.high));
            null = std::max(null, std::abs(filter.high + filter.low - .3421));
        }
        CHECK_NEAR(peak, 0., 1.e-8);
        CHECK_NEAR(null, 0., 1.e-13);
    }
}

TEST(the_ray_intersects_the_mouth_at_emission_time) {
    for (double sr : {22050., 44100., 48000., 96000., 192000., 384000.}) {
        W::Flight air;
        air.prepare(sr);
        for (double arm : {-.3, .18, .3}) {
            for (double rpm : {-720., 51., 612.}) {
                W::Wheel w;
                W::Ray ray;
                W::Receiver mic;
                const double rate = rpm / 60.;
                mic.place(-10.8, .8, std::hypot(.8, .8));
                double error = 0., maxInstant = 0.;
                W::Ring raw, soft;
                raw.prepare(int(sr * .042));
                soft.prepare(int(sr * .042));
                for (int j = 0; j < 2100; ++j) {
                    w.spin(rate, 117., .53, 0., air.dt);
                    ray.aim(w, mic, air, arm, .2, 1., true, true, !j);
                    for (int b = 0; b < air.hop; ++b) ray.collect(raw, soft, 0.);
                    auto arrival = [&](double delay) {
                        const double position =
                            2 * kPi * (117. / 360. + rate * (air.dt * j - delay / sr));
                        const double d = std::hypot(mic.x - arm * std::cos(position),
                                                    mic.y - arm * std::sin(position));
                        return air.pad + (d - mic.radius) * sr / 343.;
                    };
                    error = std::max(error, std::abs(ray.lag - arrival(ray.lag)));
                    maxInstant = std::max(maxInstant, std::abs(ray.lag - arrival(0.)));
                }
                CHECK(error < .00000006 * sr);
                CHECK(maxInstant > .00003 * sr);
            }
        }
    }
}

TEST(a_belt_reverses_and_parks_without_a_jump_in_speed) {
    W::Wheel w;
    const double dt = 1. / 6000.;
    double jump = 0.;
    w.spin(6., 281., .32, 0., dt);
    for (int i = 0; i < 30000; ++i) {
        const double old = w.measured;
        w.spin(i < 10000 ? -3. : 0., 281., .32, 0., dt);
        jump = std::max(jump, std::abs(old - w.measured));
        if (i == 9999) CHECK_NEAR(w.measured, -3., .0008);
    }
    CHECK(jump < .015);
    CHECK_NEAR(w.phase * 360., 281., .001);
    CHECK_NEAR(w.measured, 0., .00001);
}

TEST(parked_and_dry_paths_meet_at_the_reported_sample) {
    for (double sr : {22050., 44100., 48000., 96000., 192000.}) {
        auto device = std::make_unique<W::CabinetModel>();
        device->prepare(sr);
        W::Cabinet c;
        c.speed = 0;
        c.beam = 0.;
        c.horn.arm = 0.;
        c.drum.arm = 0.;
        c.reflection = 0.;
        c.second = 0.;
        c.port = .8;
        double residual = 0.;
        for (int i = 0; i < device->latency() * 20; ++i) {
            auto input = [](int j) {
                return j < 0 ? 0. : .4 * std::sin(j * .41) + .21 * std::cos(j * .31);
            };
            const double value = input(i);
            device->tick(c, value, -value, 1., 0);
            const double match = input(i - device->latency());
            const double result = device->read(device->left, 1.);
            residual = std::max(residual, std::abs(result - match));
            CHECK_NEAR(device->read(device->right, 0.), -match, 0.);
        }
        CHECK_NEAR(residual, 0., .0000001);
    }
}
SUPPLE_TEST_MAIN

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <algorithm>
#include <cmath>
#include <vector>

#include "../../common/tests/stock_engine.h"
#include "supple/script_native.h"

namespace supple::script::sundog_test {
#include "../../common/script/voice_filter.h"

#include "../script/contour.h"
#include "../script/sun.h"

#include "../script/flight.h"
}  // namespace supple::script::sundog_test
namespace S = supple::script::sundog_test;

TEST(every_scattering_angle_preserves_both_waves_together) {
    supple::script::Array<double, S::kRays> initial;
    double power = 0.;
    for (int i = 0; i < S::kRays; ++i) {
        initial[i] = std::sin(.85 * i) / (1. + .3 * i);
        power += 2. * initial[i] * initial[i];
    }
    S::Flight state;
    for (int reach = 2; reach <= S::kRays; ++reach) {
        state.strike(initial, reach, 0.);
        double drift = 0.;
        for (int n = 0; n < 8192; ++n) {
            state.advance(1., 1.57 * std::sin(n * .737));
            double q = 0.;
            for (int i = 0; i < S::kRays; ++i)
                q += state.up[i] * state.up[i] + state.down[i] * state.down[i];
            drift = std::max(drift, std::abs(q - power));
        }
        CHECK(drift < 1.e-10);
        for (int j = reach; j < S::kRays; ++j) {
            CHECK(state.up[j] == initial[j]);
            CHECK(state.down[j] == initial[j]);
        }
        state.strike(initial, reach, 0.);
        state.advance(reach * 2., 0.);
        for (int j = 0; j < S::kRays; ++j) {
            CHECK(state.up[j] == initial[j]);
            CHECK(state.down[j] == initial[j]);
        }
    }
}
TEST(oscillators_run_for_a_minute_while_detune_and_pitch_move) {
    S::Pair oscillators;
    oscillators.begin(1.9, .72);
    for (int n = 0; n < 90000; ++n) {
        const double rate = .05 + .043 * std::sin(n * .00378);
        oscillators.turn(rate, rate * 1.01, 1., 1., 1., n == 0);
        double x = 0., y = 0.;
        for (int i = 0; i < S::kStep; ++i) oscillators.next(x, y);
    }
    CHECK_NEAR(std::hypot(oscillators.x, oscillators.y), 1., 1.e-13);
    CHECK_NEAR(std::hypot(oscillators.u, oscillators.v), 1., 1.e-13);
}
TEST(releasing_during_the_attack_keeps_the_level_and_takes_the_full_release) {
    for (double bend : {-1., -.42, 0., .38, 1.}) {
        S::Contour shape;
        shape.set(48000., 64., 128., .25, 32., bend, 0., -bend);
        shape.gate(true);
        for (int j = 0; j < 1536; ++j) shape.next();
        const double at = shape.level();
        CHECK_NEAR(at, S::course(.5, bend), 1.e-12);
        shape.gate(false);
        CHECK(shape.level() == at);
        for (int j = 0; j < 768; ++j) shape.next();
        CHECK_NEAR(shape.level(), at * S::course(.5, bend), 1.e-12);
        for (int j = 0; j < 767; ++j) shape.next();
        CHECK(shape.active());
        shape.next();
        shape.next();
        CHECK(!shape.active());
        CHECK(shape.level() == 0.);
    }
}

namespace {
std::vector<double> render(int block, bool mono) {
    supple::test::StockEngine engine;
    engine.set("Clock", 4);
    engine.set("Travel", 100);
    CHECK(engine.activate(48000., block, 0, mono ? 1 : 2));
    std::vector<double> l(26000), r(l.size());
    for (int start = 0; start < 26000;) {
        const int n = std::min(block, (start < 11063 ? 11063 : 26000) - start);
        double* out[] = {l.data() + start, r.data() + start};
        if (start == 11063) engine.set("Turn", -59.);
        if (start == 0) {
            supple::test::OneEvent hit;
            hit.event.type = supple::EngineEvent::Type::Note;
            hit.event.note.key = 48;
            hit.event.note.velocity = .9;
            engine.process<double>(nullptr, out, n, hit);
        } else
            engine.process<double>(nullptr, out, n);
        start += n;
    }
    if (!mono) {
        CHECK(l != r);
        for (size_t i = 0; i < l.size(); ++i) l[i] = (l[i] + r[i]) * .5;
    }
    CHECK(*std::max_element(l.begin(), l.end()) > .02);
    return l;
}
}  // namespace

TEST(mono_is_the_stereo_fold_even_during_a_clocked_flight) {
    CHECK(render(91, true) == render(397, false));
}

SUPPLE_TEST_MAIN

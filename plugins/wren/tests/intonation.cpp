// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <algorithm>
#include <cmath>
#include <memory>

#include "../../common/tests/stock_engine.h"
#include "supple/script_native.h"

namespace supple::script::intonation {
#include "../../common/script/halfband.h"

#include "../script/comb.h"
#include "../script/listen.h"
#include "../script/temper.h"

#include "../script/dial.h"
}  // namespace supple::script::intonation
namespace W = supple::script::intonation;
using supple::dsp::kPi;

TEST(the_strobe_advances_one_period_per_beat) {
    // The short and long windows and their half-band filters introduce
    // different delays. None of them should change the speed of the strip.
    for (double f : {27.5, 41.2, 110., 440., 2637.}) {
        for (double rate : {44100., 48000., 96000.}) {
            auto ear = std::make_unique<W::Listener>();
            ear->prepare(rate);
            double prev = 0., elapsed = 0., turns = 0.;
            int readings = 0;
            for (int i = 0; i < static_cast<int>(rate * 1.1); ++i) {
                const double v = .25 * std::sin(2 * kPi * (f + .67) * i / rate);
                if (!ear->tick(v, -v, 0, .001) || i < rate * .56 || ear->winner < 0) continue;
                const auto& band = ear->bands[ear->winner];
                const auto& p = band.pitch;
                CHECK_NEAR(p.first, f + .67, .003);
                const double phase = p.rows[0].phase - f * band.centre;
                if (readings++ > 0)
                    turns += std::remainder(phase - prev, 1.);
                else
                    elapsed = -band.centre;
                prev = phase;
            }
            CHECK(readings >= 13);
            if (ear->winner >= 0) {
                elapsed += ear->bands[ear->winner].centre;
                CHECK_NEAR(turns, .67 * elapsed, .00016);
            }
        }
    }
}

TEST(an_ordered_comb_overcomes_a_missing_fundamental_and_stretched_high_modes) {
    for (double b : {0., .00018, .001275}) {
        for (int first = 1; first <= 4; ++first) {
            W::Comb comb;
            comb.clear(2.9);
            for (int i = first; i <= 14; ++i) {
                const double hz = 110. * i * std::sqrt(1. + b * (i * i - 1.));
                const double amplitude = 1. / i;
                comb.keep(hz, amplitude, 0.);
                comb.sum += amplitude * amplitude * 35. / 9.;
            }
            comb.candidates(0, 6);
            comb.fit(.01);
            CHECK(comb.result.found);
            CHECK(comb.result.count == 15 - first);
            CHECK_NEAR(comb.result.first, 110., 1.e-7);
            CHECK_NEAR(comb.result.stretch, b * 1.e6, 1.e-5);
            CHECK_NEAR(comb.result.clarity, 1., 1.e-7);
        }
    }
}

TEST(a_reference_survives_all_roots_and_open_string_tables) {
    W::Temperament t;
    t.reference = 415.25;
    for (int mode = 0; mode <= 4; ++mode) {
        t.method = mode;
        for (int root = 0; root < 12; ++root) {
            t.root = root;
            t.spread = root - 6;
            for (int j = 0; j < 12; ++j) t.trim[j] = j % 2 == 0 ? -44.5 : 44.5;
            CHECK_NEAR(t.hz(69), 415.25, 1.e-9);
            for (int key = 12; key <= 108; ++key) {
                CHECK(t.nearest(t.hz(key), 0, 30) == key);
                CHECK(t.nearest(t.hz(key), 1, 30) == 30);
                if (key > 12) CHECK(t.hz(key) > t.hz(key - 1));
            }
            for (int c = 2; c < W::kTuningCount; ++c)
                for (int j = 0; j < W::strings(c); ++j) {
                    const int key = W::stringNote(c, j);
                    CHECK(key >= 23);
                    CHECK(t.nearest(t.hz(key), c, 12) == key);
                }
        }
    }
}

TEST(just_ratios_meantone_thirds_and_untempered_fifths) {
    W::Temperament t;
    for (int i = 0; i < 12; ++i) {
        const int k = 60 + i;
        t.root = i;
        t.method = 1;
        CHECK_NEAR(t.hz(k + 4) / t.hz(k), 1.25, 1.e-10);
        CHECK_NEAR(t.hz(k + 9) / t.hz(k), 5. / 3., 1.e-10);
        t.method = 2;
        CHECK_NEAR(t.hz(k + 7) / t.hz(k), 1.5, 1.e-10);
        t.method = 3;
        CHECK_NEAR(t.hz(k + 4) / t.hz(k), 1.25, 1.e-10);
        CHECK_NEAR(t.hz(k + 7) / t.hz(k), std::pow(5., .25), 1.e-10);
    }
}

TEST(all_keys_are_reachable_and_black_keys_have_precedence) {
    for (int k = 12; k <= 108; ++k) {
        if (W::sharpKey(k)) {
            CHECK(W::atKey(W::keyboardX(k), 567.) == k);
            CHECK(W::atKey(W::keyboardX(k), 605.) != k);
        } else {
            CHECK(W::atKey(W::keyboardX(k) + 8., 605.) == k);
        }
    }
    CHECK(W::atKey(-1., 600.) == 0);
    CHECK(W::atKey(1000., 600.) == 0);
}
SUPPLE_TEST_MAIN

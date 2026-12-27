// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <algorithm>
#include <cmath>
#include <vector>

#include "../../../common/tests/stock_engine.h"

namespace {
using supple::test::StockEngine;

constexpr int kRate = 48000;

// The loudest sample of a second, with noise at the input or nothing.
double second(StockEngine& fx, bool noise) {
    static uint32_t seed = 1;
    std::vector<double> left(kRate), right(kRate);
    for (int i = 0; noise && i < kRate; ++i) {
        seed = seed * 1664525u + 1013904223u;
        left[i] = right[i] = (seed >> 9) / 8388608.0 - 1.0;
    }
    double* io[] = {left.data(), right.data()};
    supple::NoEvents none;
    fx.process<double>(io, io, kRate, none, nullptr);
    double most = 0.0;
    for (int i = 0; i < kRate; ++i)
        most = std::max({most, std::fabs(left[i]), std::fabs(right[i])});
    return most;
}

// Surfaces that swallow the treble and keep the bass, or the reverse, put the
// octaves' decays far apart, and the lines' filters have to follow all of them.
TEST(no_mix_of_surfaces_lets_the_room_grow) {
    enum {
        Stone,
        Concrete,
        Brick,
        Plaster,
        Wood,
        Glass,
        Carpet,
        Curtains,
        Audience,
        Acoustic,
        Open
    };
    struct Room {
        int walls, floor, ceiling;
        double decay;
    };
    for (const Room& r : {Room{Curtains, Carpet, Concrete, 1.0}, Room{Curtains, Carpet, Stone, 4.0},
                          Room{Carpet, Glass, Carpet, 4.0}, Room{Open, Glass, Stone, 4.0}}) {
        StockEngine fx;
        fx.set("Walls", r.walls);
        fx.set("Floor", r.floor);
        fx.set("Ceiling", r.ceiling);
        fx.set("Decay", r.decay);
        CHECK(fx.activate(kRate, kRate, 2, 2));
        second(fx, true);
        for (int k = 0; k < 3; ++k) second(fx, false);
        const double early = second(fx, false);
        for (int k = 0; k < 14; ++k) second(fx, false);
        const double late = second(fx, false);
        CHECK_MSG(late < early || late < 1e-9, "walls %d, floor %d, ceiling %d at %g: %g, then %g",
                  r.walls, r.floor, r.ceiling, r.decay, early, late);
        CHECK(fx.safetyResets() == 0);
    }
}

}  // namespace

SUPPLE_TEST_MAIN

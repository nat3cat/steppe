// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <array>
#include <cmath>
#include <vector>

#include "../../common/tests/stock_engine.h"
#include "supple/script_native.h"

namespace supple::script::harp {
#include "../script/resonance.h"
#include "../script/strings.h"
}  // namespace supple::script::harp

namespace H = supple::script::harp;

TEST(the_bridge_is_passive_even_when_all_strings_ring_in_unison) {
    for (double sr : {22050., 44100., 48000., 96000., 384000.}) {
        std::array<H::Junction, H::kOpen> open{};
        for (auto& j : open) j.tune(196., .025, 0., sr);
        double returned = 0;
        for (int i = 0; i < 20000; ++i) {
            double x = i == 0 ? 1. : 0.;
            for (auto& j : open) x = j.scatter(x);
            returned += x * x;
        }
        double inside = 0.;
        for (const auto& j : open) inside += j.real * j.real + j.imag * j.imag;
        CHECK(inside > 0);
        CHECK(returned < 1);
        CHECK_NEAR(inside + returned, 1., 1.e-10);
    }
}

TEST(a_pedal_keeps_the_phase_and_energy_of_both_transverse_directions) {
    H::Scale scale;
    for (int key = 28; key <= 101; ++key) {
        H::String str;
        scale.at(key);
        str.strike(scale, key, supple::script::mtof(key), 48000., .75, .34, 1., .0, 1., 0., false,
                   53 + key);
        str.retune(key, 48000.);
        CHECK(str.count > 1);
        CHECK(str.count <= H::kModes);
        for (int j = 0; j < str.count; ++j) {
            auto& osc = str.motion[j];
            for (int k = 0; k < 37; ++k) osc.step();
            const double before = osc.energy();
            const double displacement = osc.y;
            const double alpha = std::atan2(osc.s, osc.c);
            osc.tune(supple::script::twoPi * supple::script::mtof(key + 1 + str.tuneOffset) /
                     48000.);
            CHECK_NEAR(osc.energy(), before, 0.);
            CHECK_NEAR(osc.y, displacement, 0.);
            CHECK_NEAR(std::atan2(osc.s, osc.c), alpha * std::exp2(1. / 12), 1.e-13);
            osc.step();
            CHECK(osc.energy() <= before + 1.e-13);
        }
    }
}

namespace {
std::vector<double> movePedal(int key, int size, bool move) {
    supple::test::StockEngine engine;
    engine.set("Pedals", 1);
    engine.set("Width", 0.);
    engine.set("Distance", 0.);
    engine.set("Sympathy", 0.);
    engine.set("Wood", 0.);
    CHECK(engine.activate(48000., size, 0, 2));
    std::vector<double> l(48000), r(48000);
    for (int pos = 0; pos < 48000;) {
        if (pos == 16800 && move) engine.set("C", 2);
        const int frames = std::min(size, (pos < 16800 ? 16800 : 48000) - pos);
        double* output[] = {l.data() + pos, r.data() + pos};
        if (pos == 0) {
            supple::test::OneEvent event;
            event.event.type = supple::EngineEvent::Type::Note;
            event.event.note.key = static_cast<int16_t>(key);
            event.event.note.velocity = .8;
            engine.process<double>(nullptr, output, frames, event);
        } else {
            engine.process<double>(nullptr, output, frames);
        }
        pos += frames;
    }
    CHECK(l == r);
    return l;
}

double amplitude(const std::vector<double>& x, int start, double hz) {
    double r = 0., i = 0.;
    for (int k = 0; k < 12000; ++k) {
        const double angle = supple::script::twoPi * k / 48000.;
        const double weight = x[start + k] * (1. - std::cos(4. * angle));
        r += weight * std::cos(angle * hz);
        i += weight * std::sin(angle * hz);
    }
    return std::hypot(r, i) / 6000.;
}
}  // namespace

TEST(a_pedal_moves_every_ringing_c_without_bending_black_keys_or_changing_block_timing) {
    auto moved = movePedal(60, 511, true);
    CHECK(moved == movePedal(60, 64, true));
    CHECK(movePedal(61, 511, true) == movePedal(61, 511, false));
    const double c = supple::script::mtof(60), sharp = supple::script::mtof(61);
    CHECK(amplitude(moved, 3600, c) > .01);
    CHECK(amplitude(moved, 3600, c) > 30. * amplitude(moved, 3600, sharp));
    CHECK(amplitude(moved, 24000, sharp) > .001);
    CHECK(amplitude(moved, 24000, sharp) > 30. * amplitude(moved, 24000, c));
}

SUPPLE_TEST_MAIN

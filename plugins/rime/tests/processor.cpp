// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <algorithm>
#include <cmath>
#include <vector>

#include "../../common/tests/stock_engine.h"
#include "supple/script_native.h"

namespace supple::script::friction {
#include "../script/grip.h"
#include "../script/modes.h"
}  // namespace supple::script::friction

namespace F = supple::script::friction;

TEST(the_implicit_grip_solves_for_slip_after_recoil_in_both_directions) {
    F::Contact c;
    for (double y : {1e-6, 0.00071, 0.0016, 0.008}) {
        for (double load : {0., .01, .5, 24., 120., 1234.}) {
            const double limit = load * y;
            for (double v :
                 {-17., -limit - 1.e-10, -limit, -.991 * limit, 0., limit, limit + 1.e-11, 12.3}) {
                const double force = c.force(v, y, load, .171, .253);
                CHECK(std::abs(force) <= load + 2.e-12);
                CHECK(c.slip >= 0.);
                CHECK(c.power >= 0.);
                CHECK_NEAR(c.slip, std::abs(v - y * force), 2.e-12);
                CHECK_NEAR(force * (v - y * force), c.power, 1.e-11);
                if (std::abs(v) <= limit) {
                    CHECK(c.slip == 0.);
                    CHECK_NEAR(force * y, v, 1.e-14);
                } else {
                    CHECK(c.slip > 0.);
                    CHECK_NEAR(std::abs(force), load * (.171 + .829 / (1. + c.slip / .253)),
                               2.e-12);
                }
            }
        }
    }
}

namespace {
void displace(F::Surface& plate, int kind, double rate) {
    plate.open(kind, rate);
    plate.retune(.83, 1.1);
    plate.strain = 1.;
    for (int i = 0; i < plate.count; ++i) {
        plate.waves[i].x = .235 / (i + 1);
        plate.waves[i].y = .31 / (i + 1);
    }
}
}  // namespace

TEST(flex_moves_energy_between_modes_without_creating_or_dissipating_it) {
    for (double sr : {8000., 22050., 44100., 48000., 96000., 192000., 384000.}) {
        for (int kind = 0; kind < 4; ++kind) {
            F::Surface plate;
            displace(plate, kind, sr);
            const double before = plate.energy();
            const auto first = [&] {
                const auto& w = plate.waves[0];
                return w.x * w.x + w.y * w.y;
            };
            const double stored = first();
            double motion = 0.;
            for (int i = 0; i < 48000; ++i) {
                plate.flex(.95);
                motion = std::max(motion, std::abs(first() - stored));
            }
            CHECK(motion > 1.e-4);
            CHECK_NEAR(plate.energy() / before, 1., 2.e-11);
        }
    }
}

TEST(hair_and_mallet_open_additional_paths_between_near_harmonics) {
    for (const double sr : {8000., 44100., 48000., 96000., 384000.}) {
        for (const int body : {0, 1}) {
            F::Surface plate;
            plate.open(body, sr);
            const int initial = plate.count;
            if (body == 0)
                plate.hair();
            else
                plate.impact(.86);
            CHECK(plate.count > initial);
            CHECK(plate.count <= F::kWaves);
            plate.strain = .76;
            plate.retune(1., 1.);
            // Start the extra modes at rest. A pair of existing waves
            // must be able to pump a third without adding total energy.
            for (int i = 0; i < initial; ++i) {
                plate.waves[i].x = .12 / (1 + i);
                plate.waves[i].y = .4 / (1 + i);
            }
            const double before = plate.energy();
            for (int i = 0; i < 4096; ++i) plate.flex(.81);
            double share = 0.;
            for (int i = initial; i < plate.count; ++i) {
                const auto& w = plate.waves[i];
                share += w.x * w.x + w.y * w.y;
            }
            CHECK(share > 1.e-11);
            CHECK_NEAR(plate.energy() / before, 1., 2.e-11);
            plate.open(body, sr);
            CHECK(plate.count == initial);
            CHECK(plate.energy() == 0.);
        }
    }
}

TEST(a_stationary_ribbon_removes_energy_even_when_both_edges_share_a_contact) {
    for (double sr : {8000., 44100., 48000., 96000., 384000.}) {
        for (int kind = 0; kind < 4; ++kind) {
            for (double span : {0., .81}) {
                F::Surface plate;
                displace(plate, kind, sr);
                plate.location(.446, .76, span, 1., true, 0);
                const double start = plate.energy();
                double worst = 0.;
                for (int i = 0; i < 8192; ++i) {
                    const double before = plate.energy();
                    plate.step(0.);
                    plate.flex(.98);
                    plate.slide(0., 0., 600., 710., .16, .142, .000037);
                    worst = std::max(worst, plate.energy() - before);
                }
                CHECK(worst < 1.e-13);
                CHECK(plate.energy() < start * .987);
            }
        }
    }
}

namespace {
std::vector<double> stroke(int body, int tool, int block) {
    supple::test::StockEngine engine;
    engine.set("Tool", tool);
    engine.set("Surface", body);
    engine.set("Pitch", 1.);
    engine.set("Return", 1.);
    engine.set("Stroke", 155.);
    engine.set("Pressure", 72.);
    CHECK(engine.activate(48000., block, 0, 2));
    constexpr int frames = 35107;
    constexpr int move = 12819;
    std::vector<double> x(2 * frames);
    for (int i = 0; i < frames;) {
        if (i == move) {
            engine.set("Point", 89.);
            engine.set("Flex", 71.);
        }
        const int n = std::min(block, (i < move ? move : frames) - i);
        double* out[] = {x.data() + i, x.data() + frames + i};
        if (i == 0) {
            supple::test::OneEvent note;
            note.event.type = supple::EngineEvent::Type::Note;
            note.event.note.key = 60;
            note.event.note.velocity = .86;
            engine.process<double>(nullptr, out, n, note);
        } else
            engine.process<double>(nullptr, out, n);
        i += n;
    }
    CHECK(std::all_of(x.begin(), x.end(), [](double a) { return std::abs(a) <= 1.; }));
    CHECK(*std::max_element(x.begin(), x.end()) > .001);
    return x;
}
}  // namespace

TEST(contact_motion_and_reversals_run_on_note_time_across_a_parameter_edit) {
    for (int body = 0; body < 4; ++body)
        for (int tool = 0; tool < 4; ++tool)
            CHECK(stroke(body, tool, 31) == stroke(body, tool, 509));
}

SUPPLE_TEST_MAIN

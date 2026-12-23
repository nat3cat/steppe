// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

#include "../../common/tests/stock_engine.h"
#include "supple/script_native.h"

namespace supple::script::eddy_test {
#include "../../common/script/lookahead.h"
#include "../script/curve.h"
#include "../script/paths.h"
}  // namespace supple::script::eddy_test

namespace {
using supple::test::StockEngine;
using Audio = std::array<std::vector<double>, 2>;

Audio run(int block, int mode, int rate = 48000) {
    StockEngine processor;
    processor.set("Cycle", 3);
    processor.set("Motion", mode);
    processor.set("Drift", .2427);
    processor.set("Feedback", -.47);
    processor.set("Turn", 57.);
    processor.set("Follow", 1);
    processor.set("Knot 3 Left", .795);
    processor.set("Knot 6 Right", -.2);
    CHECK(processor.activate(rate, block, 2, 2));
    Audio sample;
    for (auto& channel : sample) channel.resize(15000);
    for (int i = 0; i < 15000; ++i) {
        sample[0][i] = .23 * std::sin(.132 * i) + .004 * std::cos(.067 * i);
        sample[1][i] = .135 * std::cos(.112 * i);
    }
    supple::NoEvents empty;
    int at = 0;
    auto section = [&](int end, double beat, double tempo) {
        int first = at;
        while (at < end) {
            const int n = std::min(block, end - at);
            const double pos = beat + (at - first) * tempo / (60. * rate);
            const supple::Transport clock{.playing = true,
                                          .hasTempo = true,
                                          .tempo = tempo,
                                          .hasBeats = true,
                                          .beats = pos,
                                          .timeSigNumerator = 7,
                                          .timeSigDenominator = 8};
            double* bus[]{sample[0].data() + at, sample[1].data() + at};
            processor.process<double>(bus, bus, n, empty, &clock);
            at += n;
        }
    };
    section(2953, 1.125, 114.);
    processor.set("Knot 7 Left", -.9735);
    processor.set("Voices", 5.);
    processor.set("Notches", 7.);
    section(5529, 1.125 + 2953 * 114. / (60. * rate), 153.);
    processor.set("Turn", -49.);
    processor.set("Pulse law", 1.);
    section(8509, .018, 153.);
    processor.set("Motion", (mode + 1) % 4);
    section(15000, 17.5, 95.5);
    CHECK(processor.safetyResets() == 0);
    return sample;
}

TEST(tempo_changes_loop_jumps_and_automation_share_one_clock) {
    for (int m = 0; m < 4; ++m) {
        const auto reference = run(2048, m);
        CHECK(reference == run(1, m));
        CHECK(reference == run(117, m));
        CHECK(reference == run(512, m));
    }
}

TEST(seek_to_a_note_uses_song_position_and_compound_metre) {
    StockEngine processor;
    processor.set("Cycle", 3);
    processor.set("Motion", 3);
    processor.set("Amount", 1.);
    processor.set("Drift", 0.);
    processor.set("Mix", 1.);
    CHECK(processor.activate(48000, 64, 2, 2));
    const auto amplitude = [&](double beat) {
        double left[64]{}, right[64]{};
        std::fill_n(left, 64, .25);
        std::fill_n(right, 64, .25);
        double* bus[]{left, right};
        const supple::Transport clock{.playing = true,
                                      .hasTempo = true,
                                      .tempo = 100.,
                                      .hasBeats = true,
                                      .beats = beat,
                                      .timeSigNumerator = 7,
                                      .timeSigDenominator = 8};
        supple::NoEvents empty;
        processor.process<double>(bus, bus, 64, empty, &clock);
        return left[7];
    };
    CHECK_NEAR(amplitude(.875), .25, 1.e-12);
    CHECK_NEAR(amplitude(3.5 * 12 + .875), .25, 1.e-12);
    CHECK_NEAR(amplitude(2.625), 0., 1.e-12);
    CHECK_NEAR(amplitude(0.), .125, 1.e-12);
}
TEST(a_pair_can_store_and_return_energy_but_cannot_supply_it_during_a_sweep) {
    supple::script::eddy_test::Pair pair;
    double input = 0, output = 0;
    for (int i = 0; i < 60000; ++i) {
        if (i % 8 == 0) pair.place(900 * std::exp2(5.4 * std::sin(i * .016)), 48000, i == 0);
        const double x = i < 35000 ? .7 * std::cos(i * 1.16) : 0.;
        const double y = pair.next(x);
        input += x * x;
        output += y * y;
        CHECK(output + pair.one * pair.one + pair.two * pair.two <= input + 1.e-9);
    }
    CHECK(output > .86 * input);
}

TEST(eight_point_interpolation_reproduces_polynomials_across_the_ring_seam) {
    using namespace supple::script::eddy_test;
    Tape tape;
    tape.prepare(21);
    for (int n = 0; n <= 7; ++n) {
        for (int offset = 0; offset < 21; ++offset) {
            tape.write(.0);
            for (int i = 0; i < 21; ++i) tape.write(std::pow((11 - i) / 5., n));
            for (int j = 0; j < 25; ++j) {
                const double f = j / 25.;
                CHECK_NEAR(tape.read(10. + f), std::pow(f / 5., n), 1.e-13);
            }
        }
    }
}
}  // namespace

SUPPLE_TEST_MAIN

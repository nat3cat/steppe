// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#include <algorithm>
#include <cmath>
#include <vector>

#include "../../common/tests/stock_engine.h"
#include "supple/script_native.h"

namespace supple::script::moraine_test {
#include "../../common/script/sample_region.h"
}  // namespace supple::script::moraine_test

TEST(loop_positions_are_independent_of_direction_and_of_the_number_of_wraps) {
    for (bool reverse : {true, false}) {
        supple::script::moraine_test::SampleRegion region;
        region.trim(400, 530, reverse);
        region.repeat(1, 431, 487, 12.);
        CHECK(region.period() == 44.);
        CHECK(region.frame(region.lo) == (reverse ? 486. : 431.));
        CHECK(region.frame(region.hi - 1.) == (reverse ? 431. : 486.));
        CHECK_NEAR(region.position(region.hi - .00000005), region.lo + 12., 1.e-9);
        CHECK_NEAR(region.position(region.hi + 44000.25), region.lo + 12.25, 1.e-9);
        region.repeat(2, 431, 487, 0.);
        CHECK(region.period() == 110.);
        CHECK(region.position(region.hi - 1.) == region.hi - 1.);
        CHECK(region.position(region.hi) == region.hi - 2.);
        CHECK(region.position(region.lo + 55000.) == region.lo);
        region.trim(456, 457, reverse);
        region.repeat(2, 0, 200, 0.);
        CHECK(region.mode == 0);
    }
}

namespace {
std::vector<double> chord(int motion, int block, int channels) {
    supple::test::StockEngine engine;
    engine.set("Motion", motion);
    engine.set("Grain", 24.);
    engine.set("Speed", 63.);
    engine.set("Pitch", 2.);
    engine.set("Stack", 2.);
    engine.set("Tone", 0.);
    engine.set("Loop", 2.);
    CHECK(engine.activate(48000., block, 0, channels));
    std::vector<double> left(24000), right(left.size());
    for (int start = 0; start < 24000;) {
        const int end = start < 400 ? start + 100 : start < 11333 ? 11333 : 24000;
        const int n = std::min(block, end - start);
        double* out[] = {left.data() + start, right.data() + start};
        if (start == 11333) {
            engine.set("Grain", 93.);
            engine.set("Pitch", -3.5);
        }
        if (start < 400) {
            supple::test::OneEvent note;
            note.event.type = supple::EngineEvent::Type::Note;
            note.event.note.key = static_cast<int16_t>(48 + start / 100 * 7);
            note.event.note.velocity = .67;
            engine.process<double>(nullptr, out, n, note);
        } else
            engine.process<double>(nullptr, out, n);
        start += n;
    }
    if (channels == 2) {
        CHECK(left != right);
        for (size_t i = 0; i < left.size(); ++i) left[i] = (left[i] + right[i]) * .5;
    }
    CHECK(*std::max_element(left.begin(), left.end()) > .02);
    return left;
}
}  // namespace

TEST(grain_scheduling_and_panning_do_not_depend_on_block_or_output_width) {
    for (int mode = 0; mode <= 2; ++mode) CHECK(chord(mode, 113, 2) == chord(mode, 543, 1));
}

TEST(replacing_the_file_retires_old_grains_and_never_plays_the_new_sound_without_a_note) {
    supple::test::StockEngine engine;
    engine.set("Motion", 2.);
    engine.set("Freeze", 1.);
    CHECK(engine.activate(48000., 512, 0, 2));
    double left[512]{}, right[512]{};
    double* out[] = {left, right};
    supple::test::OneEvent note;
    note.event.type = supple::EngineEvent::Type::Note;
    note.event.note.key = 60;
    note.event.note.velocity = 1.;
    engine.process<double>(nullptr, out, 512, note);
    CHECK(*std::max_element(left, left + 512) > .005);
    CHECK(engine.setProperty(0, "factory:carillon.flac", true));
    for (int i = 0; i < 8; ++i) engine.process<double>(nullptr, out, 512);
    for (double x : left) CHECK(std::abs(x) < 1.e-14);
    for (double x : right) CHECK(std::abs(x) < 1.e-14);
}

SUPPLE_TEST_MAIN

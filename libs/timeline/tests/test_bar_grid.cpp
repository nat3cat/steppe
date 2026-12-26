// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <supple/time/bar_grid.h>

#include <cmath>
#include <vector>

using namespace supple;
using namespace supple::time;

namespace {

TimeMap meters(std::vector<MeterChange> changes) {
    return requireValue(TimeMap::create({{0.0, 120.0, TempoShape::Step}}, std::move(changes)));
}

// The lines from the first at or before `from` to `to`.
std::vector<double> lines(const BarGrid& grid, double from, double to) {
    std::vector<double> out;
    for (double at = grid.lineBefore(from); at <= to; at = grid.lineAfter(at)) out.push_back(at);
    return out;
}

}  // namespace

TEST_CASE("a grid counts from each bar's start and has every bar line") {
    using Lines = std::vector<double>;
    const TimeMap waltz = TimeMap::constant(120, 3, 4), odd = TimeMap::constant(120, 7, 8);
    CHECK(lines(BarGrid(waltz, 2), 0, 6) == Lines{0, 2, 3, 5, 6});
    CHECK(lines(BarGrid(waltz, 4), 0, 6) == Lines{0, 3, 6});
    CHECK(lines(BarGrid(odd, 1), 0, 7) == Lines{0, 1, 2, 3, 3.5, 4.5, 5.5, 6.5, 7});
    CHECK(BarGrid(odd, 1).nearestLine(3.4) == 3.5);
    CHECK(BarGrid(odd, 1).nearestLine(3.2) == 3);
    // One bar of 2/4 in a song in 4/4: the bar lines after it are off multiples of 4.
    const TimeMap inserted = meters({{1, 4, 4}, {3, 2, 4}, {4, 4, 4}});
    CHECK(lines(BarGrid(inserted, 4), 4, 18) == Lines{4, 8, 10, 14, 18});
    // Bars before the first go on in its metre.
    CHECK(lines(BarGrid(odd, 1), -3.5, 0) == Lines{-3.5, -2.5, -1.5, -0.5, 0});
}

TEST_CASE("in 4/4 the grid is every multiple of a step that divides the bar") {
    const TimeMap map;
    for (const double step : {1.0 / 16, 1.0 / 4, 1.0 / 2, 1.0, 2.0, 4.0})
        for (double beat = 0; beat < 40; beat += 0.171875) {
            CAPTURE(step);
            CAPTURE(beat);
            CHECK(BarGrid(map, step).nearestLine(beat) == std::round(beat / step) * step);
        }
    CHECK(BarGrid(map, 1.0 / 3).nearestLine(4.6) == doctest::Approx(4 + 2.0 / 3));
}

TEST_CASE("swing puts every second line of a bar late, never past the next bar") {
    using Lines = std::vector<double>;
    CHECK(lines(BarGrid(TimeMap{}, 1, 0.5), 0, 4) == Lines{0, 1.25, 2, 3.25, 4});
    // The pairs start again in each bar of three.
    CHECK(lines(BarGrid(TimeMap::constant(120, 3, 4), 1, 0.5), 0, 6) ==
          Lines{0, 1.25, 2, 3, 4.25, 5, 6});
    // The fourth quarter of 7/8, swung all the way, is the next bar line itself.
    CHECK(lines(BarGrid(TimeMap::constant(120, 7, 8), 1, 1), 0, 4) == Lines{0, 1.5, 2, 3.5});
    CHECK(BarGrid(TimeMap{}, 1, 0.5).nearestLine(1.05) == 1.25);
}

TEST_CASE("a line's number names it across metre changes") {
    const TimeMap map = meters({{1, 7, 8}, {3, 3, 4}, {5, 4, 4}});
    for (const double step : {0.25, 1.0, 2.0, 4.0}) {
        const BarGrid grid(map, step);
        CAPTURE(step);
        CHECK(grid.beatOf(0) == 0);
        CHECK(grid.numberBefore(-0.1) == -1);
        std::int64_t number = grid.numberBefore(-7);
        for (double at = -7; at < 40; at = grid.lineAfter(at), ++number) {
            CAPTURE(at);
            CHECK(grid.numberBefore(at) == number);
            CHECK(grid.beatOf(number) == doctest::Approx(at));
        }
    }
}

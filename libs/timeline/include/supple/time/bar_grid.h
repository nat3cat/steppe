// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The musical grid that snapping, quantizing and the drawn grid lines share.
#pragma once

#include <cstdint>

#include "supple/time/timeline.h"

namespace supple::time {

// Lines every `step` beats, counted from each bar's start, so every bar line is a line
// whatever the metre: a step that does not divide the bar leaves its last line short of
// it (7/8 in quarters: 0, 1, 2, 3, 3.5). A step of a bar or more has the bar lines alone.
class BarGrid {
  public:
    // `step` is in quarter notes, over 0. `swing` (0..1) puts every second line of a bar
    // late by that part of half a step. The map has to outlive the grid.
    BarGrid(const TimeMap& map, double step, double swing = 0.0)
        : map_(map), step_(step), swing_(swing) {}

    double lineBefore(double beat) const;   // the last line no later than `beat` (to 1e-9)
    double lineAfter(double beat) const;    // the first line later than it
    double nearestLine(double beat) const;  // the later of two as near

    // Lines by number, 0 the first of bar 1, for a step of 1e-3 or more: `lineBefore` as a
    // number, and where a line is.
    std::int64_t numberBefore(double beat) const;
    double beatOf(std::int64_t number) const;

  private:
    struct Line {
        int bar = 1;
        double index = 0;  // in the bar
    };
    double inBar(double index) const;  // beats from the bar's start
    double lastIndex(int bar) const;   // of the bar's last line
    std::int64_t linesIn(int bar) const { return static_cast<std::int64_t>(lastIndex(bar)) + 1; }
    Line before(double beat) const;

    const TimeMap& map_;
    double step_, swing_;
};

}  // namespace supple::time

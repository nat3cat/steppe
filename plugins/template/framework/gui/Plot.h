// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// The arithmetic of graphs: an axis maps values to design units, linear or
// logarithmic. Widgets.h draws grids with them.
//
//   const Axis hz = Axis::logarithmic(20.0, 20000.0, graph.x, graph.right());
//   const Axis db = Axis::linear(-48.0, 12.0, graph.bottom(), graph.y);  // up is louder
//   widgets::frequencyGrid(vg, theme(), graph, hz);
//   widgets::levelGrid(vg, theme(), graph, db, 12.0);
#pragma once

#include <algorithm>
#include <cmath>

namespace supple::gui {

struct Axis {
    double lo = 0.0, hi = 1.0;   // the values at the two ends
    float from = 0.0f, to = 1.0f;  // where they are drawn
    bool log = false;

    static Axis linear(double lo, double hi, float from, float to) { return {lo, hi, from, to, false}; }
    // lo and hi must both be positive.
    static Axis logarithmic(double lo, double hi, float from, float to) { return {lo, hi, from, to, true}; }

    // Where a value is drawn; outside [lo, hi] lands outside [from, to].
    float at(double v) const {
        const double t = log ? std::log(std::max(v, 1e-30) / lo) / std::log(hi / lo) : (v - lo) / (hi - lo);
        return from + (to - from) * static_cast<float>(t);
    }
};

}  // namespace supple::gui

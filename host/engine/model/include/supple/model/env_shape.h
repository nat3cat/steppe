// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// How an envelope segment moves from its point to the next: t in 0..1 maps to
// the fraction of the value change. Engine playback and the GUI's automation
// lanes share it, so what is drawn is what plays.
#pragma once

#include <algorithm>
#include <vector>

#include "supple/model/objects.h"

namespace supple::model {

inline double shapeCurve(PointShape shape, double tension, double t) {
    switch (shape) {
        case PointShape::Linear:
            return t;
        case PointShape::Square:
            return 0.0;  // holds until the next point
        case PointShape::Slow:
            return t * t * (3.0 - 2.0 * t);
        case PointShape::FastStart:
            return 1.0 - (1.0 - t) * (1.0 - t);
        case PointShape::FastEnd:
            return t * t;
        case PointShape::Bezier:
            return t + std::clamp(tension, -1.0, 1.0) * t * (1.0 - t);
    }
    return t;
}

// Points from 0 on: what lay before goes, its value at 0 kept as a point.
inline void startAtZero(std::vector<EnvPoint>& points) {
    std::stable_sort(points.begin(), points.end(),
                     [](const EnvPoint& a, const EnvPoint& b) { return a.pos < b.pos; });
    const auto first =
        std::find_if(points.begin(), points.end(), [](const EnvPoint& p) { return p.pos >= 0; });
    if (first == points.begin()) return;
    const EnvPoint& before = *(first - 1);
    EnvPoint at0 = before;
    at0.pos = 0;
    if (first != points.end() && first->pos > 0)
        at0.value +=
            (first->value - before.value) *
            shapeCurve(before.shape, before.tension, -before.pos / (first->pos - before.pos));
    const bool keep = first == points.end() || first->pos > 0;
    points.erase(points.begin(), first);
    if (keep) points.insert(points.begin(), at0);
}

}  // namespace supple::model

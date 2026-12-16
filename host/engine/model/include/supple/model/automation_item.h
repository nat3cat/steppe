// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Consult one item pass without expanding the whole envelope. A trim
// introduces a new endpoint before the last segment is interpolated.
// Match the point expansion in effectivePoints().
#pragma once

#include <algorithm>
#include <iterator>
#include "supple/model/env_shape.h"
#include "supple/model/session.h"

namespace supple::model {

template <class Domain, class Position>
double automationPassValueAt(const std::vector<EnvPoint>& points, double sourceLength,
                             double visible, double baseline, double at, const Domain& domain,
                             const Position& position) {
    const auto boundary = [&](double x) {
        return domain(pointsValueAt(points, std::min(x, sourceLength), baseline));
    };
    EnvPoint a{0, boundary(0)}, b{visible, boundary(visible)};
    const auto upper = std::upper_bound(points.begin(), points.end(), at,
                                        [](double x, const EnvPoint& p) { return x < p.pos; });
    auto lower = upper;
    while (lower != points.begin() && std::prev(lower)->pos >= sourceLength) --lower;
    if (lower != points.begin()) {
        a = *std::prev(lower);
        a.value = domain(a.value);
    }
    if (upper != points.end() && upper->pos < sourceLength && upper->pos < visible) {
        b = *upper;
        b.value = domain(b.value);
    }
    const double left = position(a.pos), right = position(b.pos);
    if (right <= left) return b.value;
    const auto t = (position(at) - left) / (right - left);
    return a.value + (b.value - a.value) * shapeCurve(a.shape, a.tension, t);
}
}  // namespace supple::model

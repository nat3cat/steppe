// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What one pass of an automation item plays, without expanding the whole envelope: the same as
// effectivePoints() and its cuts. An item that ends within the pass only leaves the rest out.
#pragma once

#include <algorithm>
#include <iterator>
#include "supple/model/env_shape.h"
#include "supple/model/session.h"

namespace supple::model {

// `at`, in beats from the pass's start. Its curves run evenly between `position`s, and in `domain`.
template <class Domain, class Position>
double automationPassValueAt(const std::vector<EnvPoint>& points, double sourceLength,
                             double baseline, double at, const Domain& domain,
                             const Position& position) {
    const auto held = [&](double x) { return domain(pointsValueAt(points, x, baseline)); };
    if (at >= sourceLength) return held(sourceLength);  // one that doesn't loop
    EnvPoint a{0, held(0)}, b{sourceLength, held(sourceLength)};
    const auto next = std::upper_bound(points.begin(), points.end(), at,
                                       [](double x, const EnvPoint& p) { return x < p.pos; });
    if (next != points.begin()) {
        a = *std::prev(next);
        a.value = domain(a.value);
    }
    if (next != points.end() && next->pos <= sourceLength) {
        b = *next;
        b.value = domain(b.value);
    }
    const double left = position(a.pos), right = position(b.pos);
    if (right <= left) return b.value;
    const auto t = (position(at) - left) / (right - left);
    return a.value + (b.value - a.value) * shapeCurve(a.shape, a.tension, t);
}

}  // namespace supple::model

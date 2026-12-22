// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The automatic layout of a rack's modules (rack.md#editing).
#pragma once

#include <utility>
#include <vector>

namespace supple::engine {

struct LayoutBox {
    double width = 120, height = 120;
};

// Places boxes joined by `edges` (from, to; indices into `boxes`) left to right
// by signal flow; the top-left corners, the group's at x0, y0. Deterministic:
// ties keep the order of `boxes`.
std::vector<std::pair<double, double>> layoutBoxes(const std::vector<LayoutBox>& boxes,
                                                   const std::vector<std::pair<int, int>>& edges,
                                                   double x0, double y0);

}  // namespace supple::engine

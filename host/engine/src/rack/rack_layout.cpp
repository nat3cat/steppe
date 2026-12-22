// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "rack/rack_layout.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>
#include <set>

namespace supple::engine {
namespace {

constexpr double kGapX = 40, kGapY = 30, kBandGap = 60;
constexpr double kAspect = 1.6;  // width to height, about a window's

using Column = std::vector<int>;  // boxes, top to bottom

struct Flow {
    std::vector<std::vector<int>> outs, ins;  // each box's consumers and sources

    Flow(int n, const std::vector<std::pair<int, int>>& edges) : outs(n), ins(n) {
        for (const auto& [from, to] : edges) {
            if (from == to || from < 0 || to < 0 || from >= n || to >= n) continue;
            if (std::find(outs[from].begin(), outs[from].end(), to) != outs[from].end()) continue;
            outs[from].push_back(to);
            ins[to].push_back(from);
        }
    }
};

// Each box goes one column right of the longest chain feeding it, then as far
// right as its consumers allow, so a modulator sits just left of what it
// modulates.
std::vector<Column> columnsByFlow(const Flow& flow) {
    const int n = static_cast<int>(flow.outs.size());
    // Longest chain feeding each box; a feedback loop stops at n columns.
    std::vector<int> depth(n, 0);
    for (int pass = 0; pass < n; ++pass) {
        bool moved = false;
        for (int u = 0; u < n; ++u)
            for (int v : flow.outs[u])
                if (depth[v] < depth[u] + 1 && depth[u] + 1 < n) {
                    depth[v] = depth[u] + 1;
                    moved = true;
                }
        if (!moved) break;
    }
    // Then right, up to one column left of its nearest consumer.
    std::vector<int> order(n);
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return depth[a] > depth[b]; });
    for (int u : order) {
        int nearest = -1;
        for (int v : flow.outs[u])
            if (depth[v] > depth[u]) nearest = nearest < 0 ? depth[v] : std::min(nearest, depth[v]);
        if (nearest > depth[u] + 1) depth[u] = nearest - 1;
    }
    // A last stage (fed, feeding nothing here) in the last column.
    const int last = *std::max_element(depth.begin(), depth.end());
    for (int u = 0; u < n; ++u)
        if (flow.outs[u].empty() && !flow.ins[u].empty()) depth[u] = last;
    std::map<int, Column> byDepth;
    for (int i = 0; i < n; ++i) byDepth[depth[i]].push_back(i);
    std::vector<Column> columns;
    for (auto& [d, members] : byDepth) columns.push_back(std::move(members));
    return columns;
}

// Orders the boxes in each column by the places of their neighbours
// (barycentres, swept both ways), so cables cross less.
void orderColumns(std::vector<Column>& columns, const Flow& flow) {
    std::vector<double> place(flow.outs.size(), 0);
    const auto rank = [&](const Column& column) {
        for (std::size_t k = 0; k < column.size(); ++k)
            place[column[k]] = (k + 0.5) / static_cast<double>(column.size());
    };
    for (const Column& column : columns) rank(column);
    for (int sweep = 0; sweep < 4; ++sweep) {
        const bool forward = sweep % 2 == 0;
        for (std::size_t c = 0; c < columns.size(); ++c) {
            Column& column = columns[forward ? c : columns.size() - 1 - c];
            std::vector<double> key(flow.outs.size(), 0);
            for (int u : column) {
                const auto& near = forward ? flow.ins[u] : flow.outs[u];
                double sum = 0;
                for (int v : near) sum += place[v];
                key[u] = near.empty() ? place[u] : sum / static_cast<double>(near.size());
            }
            std::stable_sort(column.begin(), column.end(),
                             [&](int a, int b) { return key[a] < key[b]; });
            rank(column);
        }
    }
}

struct Stack {
    Column members;
    double width = 0, height = 0;
};

std::vector<Stack> splitColumns(const std::vector<LayoutBox>& boxes,
                                const std::vector<Column>& columns, double tallest) {
    std::vector<Stack> stacks;
    for (const Column& column : columns) {
        Stack s;
        for (int u : column) {
            double height =
                s.members.empty() ? boxes[u].height : s.height + kGapY + boxes[u].height;
            if (!s.members.empty() && height > tallest) {
                stacks.push_back(std::move(s));
                s = Stack{};
                height = boxes[u].height;
            }
            s.height = height;
            s.width = std::max(s.width, boxes[u].width);
            s.members.push_back(u);
        }
        stacks.push_back(std::move(s));
    }
    return stacks;
}

struct Shape {
    std::vector<std::pair<double, double>> at;
    double width = 0, height = 0;
    int bands = 0;
};

// Columns taller than `tallest` split into stacks, and the row of stacks
// wraps into bands no wider than `widest`, one under the other.
Shape shapeOf(const std::vector<LayoutBox>& boxes, const std::vector<Column>& columns,
              double tallest, double widest) {
    const std::vector<Stack> stacks = splitColumns(boxes, columns, tallest);
    std::vector<std::vector<const Stack*>> bands(1);
    double row = 0;
    for (const Stack& s : stacks) {
        if (!bands.back().empty() && row + kGapX + s.width > widest) {
            bands.emplace_back();
            row = 0;
        }
        row += (bands.back().empty() ? 0 : kGapX) + s.width;
        bands.back().push_back(&s);
    }
    Shape made;
    made.at.resize(boxes.size());
    made.bands = static_cast<int>(bands.size());
    double top = 0;
    for (const auto& band : bands) {
        double height = 0, left = 0;
        for (const Stack* s : band) height = std::max(height, s->height);
        for (const Stack* s : band) {
            double y = top + std::round((height - s->height) / 2);
            for (int u : s->members) {
                made.at[u] = {left + std::round((s->width - boxes[u].width) / 2), y};
                y += boxes[u].height + kGapY;
            }
            left += s->width + kGapX;
        }
        made.width = std::max(made.width, left - kGapX);
        made.height = top + height;
        top += height + kBandGap;
    }
    return made;
}

// The shape nearest a window's, compact, with the fewest breaks in the flow,
// among the heights at which a column could split and a few band widths.
Shape bestShape(const std::vector<LayoutBox>& boxes, const std::vector<Column>& columns) {
    constexpr double kUnbounded = std::numeric_limits<double>::infinity();
    double area = 0, tallest = 0;
    for (const auto& b : boxes) {
        area += (b.width + kGapX) * (b.height + kGapY);
        tallest = std::max(tallest, b.height);
    }
    std::set<double> heights = {tallest};
    for (const Column& column : columns) {
        double h = -kGapY;
        for (int u : column) heights.insert(std::max(tallest, h += kGapY + boxes[u].height));
    }
    Shape best;
    double bestScore = kUnbounded;
    for (double height : heights) {
        const Shape one = shapeOf(boxes, columns, height, kUnbounded);
        for (int bands = 1; bands <= 6; ++bands) {
            Shape s =
                bands == 1 ? one : shapeOf(boxes, columns, height, std::ceil(one.width / bands));
            if (bands > 1 && s.bands == 1) continue;
            const double score = std::abs(std::log(s.width / std::max(s.height, 1.0) / kAspect)) +
                                 0.5 * std::log(s.width * s.height / std::max(area, 1.0)) +
                                 0.3 * (s.bands - 1);
            if (score < bestScore - 1e-9) {
                bestScore = score;
                best = std::move(s);
            }
        }
    }
    return best;
}

}  // namespace

std::vector<std::pair<double, double>> layoutBoxes(const std::vector<LayoutBox>& boxes,
                                                   const std::vector<std::pair<int, int>>& edges,
                                                   double x0, double y0) {
    if (boxes.empty()) return {};
    const Flow flow(static_cast<int>(boxes.size()), edges);
    std::vector<Column> columns = columnsByFlow(flow);
    orderColumns(columns, flow);
    auto places = bestShape(boxes, columns).at;
    for (auto& [x, y] : places) {
        x += x0;
        y += y0;
    }
    return places;
}

}  // namespace supple::engine

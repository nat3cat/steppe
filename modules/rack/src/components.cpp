// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include "supple/rack/components.h"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace supple::rack {
namespace {

// Tarjan's algorithm. A patch holds few enough modules for the recursion.
struct Search {
    explicit Search(const std::vector<std::vector<int>>& graph)
        : next(graph), order(graph.size(), -1), low(graph.size()), component(graph.size(), -1) {}

    void visit(int node) {
        const auto n = static_cast<std::size_t>(node);
        order[n] = low[n] = visited++;
        path.push_back(node);
        for (const int to : next[n]) {
            const auto t = static_cast<std::size_t>(to);
            if (order[t] < 0) {
                visit(to);
                low[n] = std::min(low[n], low[t]);
            } else if (component[t] < 0) {  // still on the path
                low[n] = std::min(low[n], order[t]);
            }
        }
        if (low[n] != order[n]) return;
        int member = -1;
        do {
            member = path.back();
            path.pop_back();
            component[static_cast<std::size_t>(member)] = count;
        } while (member != node);
        ++count;
    }

    const std::vector<std::vector<int>>& next;
    std::vector<int> order, low, component, path;
    int visited = 0, count = 0;
};

}  // namespace

std::vector<int> components(const std::vector<std::vector<int>>& next) {
    Search search(next);
    for (std::size_t n = 0; n < next.size(); ++n)
        if (search.order[n] < 0) search.visit(static_cast<int>(n));
    return std::move(search.component);
}

}  // namespace supple::rack

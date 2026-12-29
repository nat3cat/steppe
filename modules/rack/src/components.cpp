// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include "supple/rack/components.h"

#include <algorithm>
#include <cstddef>
#include <numeric>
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

std::vector<int> runOrder(const std::vector<std::vector<int>>& next,
                          const std::vector<int>& component, const std::vector<bool>& passes) {
    const std::size_t count = next.size();
    std::vector<int> order(count), place(count);
    const auto number = [&] {
        for (std::size_t k = 0; k < count; ++k)
            place[static_cast<std::size_t>(order[k])] = static_cast<int>(k);
    };
    std::iota(order.begin(), order.end(), 0);
    number();
    std::vector<std::vector<int>> before(count);  // what leads to it in its component
    int movable = 0;
    for (std::size_t n = 0; n < count; ++n) {
        movable += passes[n];
        for (const int to : next[n]) {
            const auto t = static_cast<std::size_t>(to);
            if (passes[t] && t != n && component[t] == component[n])
                before[t].push_back(static_cast<int>(n));
        }
    }
    // Again as long as one moves: some lead to each other.
    bool moved = movable > 0;
    for (int round = 0; moved && round < movable; ++round) {
        moved = false;
        for (std::size_t n = 0; n < count; ++n) {
            if (before[n].empty()) continue;
            const auto at = [&](int node) { return place[static_cast<std::size_t>(node)]; };
            const int node = static_cast<int>(n), old = at(node);
            const int first = std::ranges::min(before[n], {}, at);
            int target = static_cast<int>(count);
            bool back = false;  // it leads to one that has run
            for (const int to : next[n])
                if (component[static_cast<std::size_t>(to)] == component[n] && to != node) {
                    if (at(to) > at(first)) target = std::min(target, at(to));
                    back = back || at(to) < old;
                }
            int last = at(first);
            for (const int from : before[n])
                if (at(from) < target) last = std::max(last, at(from));
            // All it leads to runs before all that leads to it: the frame is on its way in or out.
            if (target == static_cast<int>(count) && (!back || last < old)) continue;
            const int wanted = old > last ? last + 1 : last;  // once it is taken out
            if (wanted == old) continue;
            order.erase(order.begin() + old);
            order.insert(order.begin() + wanted, node);
            number();
            moved = true;
        }
    }
    return place;
}

}  // namespace supple::rack

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "rack_graph.h"

#include <algorithm>
#include <functional>
#include <vector>

namespace supple::engine {
using model::Id;

RackGraph::RackGraph(const model::Session& s, Id rack) {
    std::vector<Id> nodes;
    std::map<Id, int> index;
    std::map<Id, Id> owners;
    for (const auto& e : s.modules)
        if (e.value->rack == rack) {
            index[e.id] = static_cast<int>(nodes.size());
            nodes.push_back(e.id);
            if (e.value->fx) owners.emplace(*e.value->fx, e.id);
        }
    std::vector<std::vector<int>> next(nodes.size());

    for (const auto& e : s.cables) {
        auto destination = e.value->to.object;
        if (destination.kind == model::Kind::Fx) {
            auto owner = owners.find(destination);
            if (owner == owners.end()) continue;
            destination = owner->second;
        }
        auto a = index.find(e.value->from.object), b = index.find(destination);
        if (a == index.end() || b == index.end()) continue;
        next[static_cast<std::size_t>(a->second)].push_back(b->second);
        edges.emplace(e.id, Edge{a->first, b->first, false});
    }
    // Tarjan, recursion bounded by the module count.
    const int n = static_cast<int>(nodes.size());
    std::vector<int> order(nodes.size(), -1), low(nodes.size(), 0), comp(nodes.size(), -1);
    std::vector<char> on(nodes.size(), 0);
    std::vector<int> stack;
    int counter = 0, comps = 0;
    std::function<void(int)> visit = [&](int v) {
        order[static_cast<std::size_t>(v)] = low[static_cast<std::size_t>(v)] = counter++;
        stack.push_back(v);
        on[static_cast<std::size_t>(v)] = 1;
        for (int w : next[static_cast<std::size_t>(v)]) {
            if (order[static_cast<std::size_t>(w)] < 0) {
                visit(w);
                low[static_cast<std::size_t>(v)] =
                    std::min(low[static_cast<std::size_t>(v)], low[static_cast<std::size_t>(w)]);
            } else if (on[static_cast<std::size_t>(w)]) {
                low[static_cast<std::size_t>(v)] =
                    std::min(low[static_cast<std::size_t>(v)], order[static_cast<std::size_t>(w)]);
            }
        }
        if (low[static_cast<std::size_t>(v)] == order[static_cast<std::size_t>(v)]) {
            int w = -1;
            do {
                w = stack.back();
                stack.pop_back();
                on[static_cast<std::size_t>(w)] = 0;
                comp[static_cast<std::size_t>(w)] = comps;
            } while (w != v);
            ++comps;
        }
    };
    for (int v = 0; v < n; ++v)
        if (order[static_cast<std::size_t>(v)] < 0) visit(v);
    for (std::size_t i = 0; i < nodes.size(); ++i) component.emplace(nodes[i], comp[i]);
    // The runtime visits each feedback group in module ID order (rack.md §4.3).
    for (auto& [id, edge] : edges)
        edge.feedback = edge.from >= edge.to && component.at(edge.from) == component.at(edge.to);
}

RackGraph::Selection RackGraph::trace(const model::Session& s, Id start, std::string_view direction,
                                      const std::optional<std::string>& port,
                                      std::optional<int> depth) const {
    Selection selected;
    if (direction == "feedback") {
        for (auto [id, group] : component)
            if (group == component.at(start)) selected.modules.insert(id);
        for (const auto& [id, edge] : edges)
            if (selected.modules.contains(edge.from) && selected.modules.contains(edge.to))
                selected.cables.insert(id);
        return selected;
    }

    // Walk incoming and outgoing paths separately. Following both directions at
    // every hop would also pick up unrelated inputs to a shared downstream mixer.
    std::set<Id> beyond;
    auto walk = [&](bool upstream) {
        std::map<Id, std::vector<Id>> adjacent;
        for (const auto& [id, edge] : edges) adjacent[upstream ? edge.to : edge.from].push_back(id);
        std::set<Id> seen{start};
        std::vector<std::pair<Id, int>> queue{{start, 0}};
        for (std::size_t i = 0; i < queue.size(); ++i) {
            const auto [here, hops] = queue[i];
            for (Id id : adjacent[here]) {
                const auto& edge = edges.at(id);
                const Id next = upstream ? edge.from : edge.to;
                if (here == start && port) {
                    const auto& cable = *s.cables.find(id);
                    if ((upstream ? cable.to : cable.from).key != *port) continue;
                }
                if (depth && hops == *depth) {
                    beyond.insert(id);
                    continue;
                }
                // Include parallel cables and loop closures, but enqueue a node only once.
                selected.cables.insert(id);
                if (seen.insert(next).second) queue.emplace_back(next, hops + 1);
            }
        }
        selected.modules.insert(seen.begin(), seen.end());
    };
    if (direction != "downstream") walk(true);
    if (direction != "upstream") walk(false);
    selected.truncated = std::any_of(beyond.begin(), beyond.end(),
                                     [&](Id id) { return !selected.cables.contains(id); });
    return selected;
}

namespace {
std::string aliasPart(std::string_view text) {
    std::string result;
    bool space = false;
    for (char c : text) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            if (space && !result.empty()) result += '_';
            result += c;
            space = false;
        } else {
            space = true;
        }
    }
    return result;
}
}  // namespace

std::map<Id, std::string> rackAliases(const model::Session& s, Id rack) {
    std::map<Id, std::string> names;
    std::set<std::string> used;
    std::map<std::string, int> suffix;
    for (const auto& e : s.modules) {
        const auto& m = *e.value;
        if (m.rack != rack) continue;
        auto base = aliasPart(model::moduleLabel(s, e.id));
        if (base.empty() && m.fx)
            if (const auto* fx = s.fx.find(*m.fx)) base = aliasPart(fx->plugin.name);
        if (base.empty()) {
            const auto dot = m.type.rfind('.');
            base = aliasPart(dot == std::string::npos ? m.type : m.type.substr(dot + 1));
        }
        if (base.empty()) base = "module";
        auto name = base;
        while (!used.insert(name).second) name = base + "_" + std::to_string(++suffix[base] + 1);
        names.emplace(e.id, std::move(name));
    }
    return names;
}
}  // namespace supple::engine

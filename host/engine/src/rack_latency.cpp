// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "rack_latency.h"

#include <algorithm>
#include <cassert>
#include <functional>
#include <queue>
#include <set>
#include <vector>

#include "rack_node.h"

namespace supple::engine::detail {

RackLatencies rackLatencies(const Session& session, Id rackId,
                            const std::map<Id, std::int64_t>& moduleLatencies,
                            const rack::Schedule* schedule) {
    std::vector<Id> ids;
    std::map<Id, int> index, owner;
    for (const auto& entry : session.modules) {
        if (entry.value->rack != rackId) continue;
        const int at = static_cast<int>(ids.size());
        index[entry.id] = at;
        if (entry.value->fx) owner[*entry.value->fx] = at;
        ids.push_back(entry.id);
    }
    const auto count = ids.size();
    std::vector<std::vector<int>> next(count);
    for (const auto& entry : session.cables) {
        const auto a = index.find(entry.value->from.object);
        const auto& destinations = entry.value->to.object.kind == Kind::Module ? index : owner;
        const auto b = destinations.find(entry.value->to.object);
        if (a != index.end() && b != destinations.end()) next[a->second].push_back(b->second);
    }
    std::vector<int> order(count, -1), low(count), component(count, -1), stack;
    std::vector<bool> on(count);
    std::vector<std::vector<int>> groups;
    int serial = 0;
    std::function<void(int)> visit = [&](int at) {
        order[at] = low[at] = serial++;
        stack.push_back(at);
        on[at] = true;
        for (int to : next[at]) {
            if (order[to] < 0) {
                visit(to);
                low[at] = std::min(low[at], low[to]);
            } else if (on[to])
                low[at] = std::min(low[at], order[to]);
        }
        if (low[at] != order[at]) return;
        groups.emplace_back();
        int member;
        do {
            member = stack.back();
            stack.pop_back();
            on[member] = false;
            component[member] = static_cast<int>(groups.size() - 1);
            groups.back().push_back(member);
        } while (member != at);
    };
    for (std::size_t at = 0; at < count; ++at)
        if (order[at] < 0) visit(static_cast<int>(at));
    // The scheduler delays only backward cables inside a component. Removing
    // those edges leaves a DAG, retaining plug-ins on forward paths in loops.
    std::vector<std::vector<int>> forward(count);
    if (schedule) {
        const auto& patch = schedule->patch();
        assert(patch.modules.size() == ids.size());
        for (std::size_t i = 0; i < ids.size(); ++i) assert(patch.modules[i].id == ids[i].n);
        for (std::size_t i = 0; i < patch.cables.size(); ++i) {
            const auto& cable = patch.cables[i];
            if (!schedule->feedback(i)) forward[cable.from].push_back(cable.to);
        }
    } else {
        for (std::size_t from = 0; from < count; ++from)
            for (int to : next[from])
                if (component[from] != component[to] || static_cast<int>(from) < to)
                    forward[from].push_back(to);
    }
    std::vector<int> degree(count);
    std::vector<std::int64_t> arrival(count);
    for (const auto& targets : forward)
        for (int to : targets) ++degree[to];
    std::queue<int> ready;
    for (std::size_t i = 0; i < count; ++i)
        if (!degree[i]) ready.push(static_cast<int>(i));
    while (!ready.empty()) {
        const int at = ready.front();
        ready.pop();
        if (const auto cost = moduleLatencies.find(ids[at]); cost != moduleLatencies.end())
            arrival[at] += cost->second;
        for (int to : forward[at]) {
            arrival[to] = std::max(arrival[to], arrival[at]);
            if (!--degree[to]) ready.push(to);
        }
    }
    std::set<Id> routed;
    for (const auto& route : session.routes)
        if (route.value->from.module &&
            ((route.value->to.track && session.tracks.contains(*route.value->to.track)) ||
             (route.value->midi && route.value->to.module &&
              session.modules.contains(*route.value->to.module))))
            routed.insert(*route.value->from.module);
    // A Mod Out with a modulation route, enabled or not, is a way out too
    // (ADR-0096).
    for (const auto& m : session.modulations) routed.insert(m.value->source.module);
    RackLatencies result;
    for (std::size_t at = 0; at < count; ++at) {
        const auto* module = session.modules.find(ids[at]);
        if (module->type != model::kOutModule && module->type != model::kNotesOutModule &&
            module->type != model::kModOutModule)
            continue;
        const auto latency = arrival[at];
        result.outputs[ids[at]] = latency;
        if (routed.contains(ids[at])) result.latency = std::max(result.latency, latency);
    }
    return result;
}

void prepareRackLatencies(Node& node, const Session& session) {
    auto& rack = *node.rack;
    std::map<Id, std::int64_t> costs;
    for (Id id : rack.modules) {
        const auto* module = session.modules.find(id);
        if (!module || !module->fx || module->bypass) continue;
        for (const auto& stage : node.rackStages)
            if (stage.fx == *module->fx) costs[id] = stage.latency;
    }
    const auto result = rackLatencies(session, rack.rack, costs, rack.schedule.get());
    node.latChain = result.latency;
    rack.outLatencies.clear();
    for (Id id : rack.outIds) rack.outLatencies.push_back(result.outputs.at(id));
    for (auto& out : rack.notesOut) out.latency = result.outputs.at(out.id);
    rack.modOutLatencies.clear();
    for (Id id : rack.modOutIds) rack.modOutLatencies.push_back(result.outputs.at(id));
}

}  // namespace supple::engine::detail

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "rack/rack_latency.h"

#include <algorithm>
#include <cassert>
#include <queue>
#include <set>
#include <vector>

#include "rack/rack_node.h"
#include "supple/rack/components.h"

namespace supple::engine::detail {
namespace {

using model::Id;
using Graph = std::vector<std::vector<int>>;  // each module's successors

std::vector<Id> modulesOf(const model::Session& session, Id rack) {
    std::vector<Id> modules;
    for (const auto& entry : session.modules)
        if (entry.value->rack == rack) modules.push_back(entry.id);
    return modules;
}

Graph cableGraph(const model::Session& session, const std::vector<Id>& modules) {
    std::map<Id, int> index;  // a module, and the plug-in it plays
    for (std::size_t i = 0; i < modules.size(); ++i) {
        index[modules[i]] = static_cast<int>(i);
        if (const auto& fx = session.modules.find(modules[i])->fx) index[*fx] = static_cast<int>(i);
    }
    Graph next(modules.size());
    for (const auto& entry : session.cables) {
        const auto from = index.find(entry.value->from.object);
        const auto to = index.find(entry.value->to.object);
        if (from != index.end() && to != index.end())
            next[static_cast<std::size_t>(from->second)].push_back(to->second);
    }
    return next;
}

// Without the cables that carry the previous frame, as the scheduler chooses
// them: the backward ones between modules that feed each other. The rest has
// no loop, and keeps the plug-ins on the way forward through one.
Graph withoutFeedback(const Graph& cables) {
    const auto component = rack::components(cables);
    Graph forward(cables.size());
    for (std::size_t from = 0; from < cables.size(); ++from)
        for (const int to : cables[from])
            if (component[from] != component[static_cast<std::size_t>(to)] ||
                static_cast<int>(from) < to)
                forward[from].push_back(to);
    return forward;
}

Graph withoutFeedback(const rack::Schedule& schedule, const std::vector<Id>& modules) {
    const auto& patch = schedule.patch();
    assert(patch.modules.size() == modules.size());
    for (std::size_t i = 0; i < modules.size(); ++i) assert(patch.modules[i].id == modules[i].n);
    Graph forward(modules.size());
    for (std::size_t i = 0; i < patch.cables.size(); ++i)
        if (!schedule.feedback(i))
            forward[static_cast<std::size_t>(patch.cables[i].from)].push_back(patch.cables[i].to);
    return forward;
}

// When each module's output arrives: the longest way to it, its own cost included.
std::vector<std::int64_t> arrivals(const Graph& forward, const std::vector<std::int64_t>& costs) {
    std::vector<int> waiting(forward.size());
    for (const auto& targets : forward)
        for (const int to : targets) ++waiting[static_cast<std::size_t>(to)];
    std::vector<std::int64_t> arrival(forward.size());
    std::queue<std::size_t> ready;
    for (std::size_t i = 0; i < forward.size(); ++i)
        if (!waiting[i]) ready.push(i);
    for (; !ready.empty(); ready.pop()) {
        const std::size_t at = ready.front();
        arrival[at] += costs[at];
        for (const int next : forward[at]) {
            const auto to = static_cast<std::size_t>(next);
            arrival[to] = std::max(arrival[to], arrival[at]);
            if (!--waiting[to]) ready.push(to);
        }
    }
    return arrival;
}

// The modules something outside the rack hears: a route's, and a Mod Out with
// a modulation route, enabled or not (ADR-0096).
std::set<Id> waysOut(const model::Session& session) {
    std::set<Id> out;
    for (const auto& entry : session.routes) {
        const auto& route = *entry.value;
        const auto& to = route.to;
        if (route.from.module &&
            ((to.track && session.tracks.contains(*to.track)) ||
             (route.midi && to.module && session.modules.contains(*to.module))))
            out.insert(*route.from.module);
    }
    for (const auto& entry : session.modulations) out.insert(entry.value->source.module);
    return out;
}

}  // namespace

RackLatencies rackLatencies(const model::Session& session, Id rack,
                            const std::map<Id, std::int64_t>& moduleLatencies,
                            const rack::Schedule* schedule) {
    const auto modules = modulesOf(session, rack);
    std::vector<std::int64_t> costs(modules.size());
    for (std::size_t i = 0; i < modules.size(); ++i)
        if (const auto cost = moduleLatencies.find(modules[i]); cost != moduleLatencies.end())
            costs[i] = cost->second;
    const auto arrival = arrivals(schedule ? withoutFeedback(*schedule, modules)
                                           : withoutFeedback(cableGraph(session, modules)),
                                  costs);
    const auto heard = waysOut(session);
    RackLatencies result;
    for (std::size_t i = 0; i < modules.size(); ++i) {
        const auto& type = session.modules.find(modules[i])->type;
        if (type != model::kOutModule && type != model::kNotesOutModule &&
            type != model::kModOutModule)
            continue;
        result.outputs[modules[i]] = arrival[i];
        if (heard.contains(modules[i])) result.latency = std::max(result.latency, arrival[i]);
    }
    return result;
}

void prepareRackLatencies(Node& node, const model::Session& session) {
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

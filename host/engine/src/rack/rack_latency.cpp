// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "rack/rack_latency.h"

#include <algorithm>
#include <queue>
#include <set>
#include <vector>

#include "rack/rack_node.h"
#include "supple/rack/components.h"

namespace supple::engine::detail {
namespace {

using model::Id;

std::vector<Id> modulesOf(const model::Session& session, Id rack) {
    std::vector<Id> modules;
    for (const auto& entry : session.modules)
        if (entry.value->rack == rack) modules.push_back(entry.id);
    return modules;
}

std::vector<rack::Link> cablesOf(const model::Session& session, const std::vector<Id>& modules) {
    std::map<Id, int> index;  // a module, and the plug-in it plays
    for (std::size_t i = 0; i < modules.size(); ++i) {
        index[modules[i]] = static_cast<int>(i);
        if (const auto& fx = session.modules.find(modules[i])->fx) index[*fx] = static_cast<int>(i);
    }
    std::vector<rack::Link> cables;
    for (const auto& entry : session.cables) {
        const auto from = index.find(entry.value->from.object);
        const auto to = index.find(entry.value->to.object);
        if (from != index.end() && to != index.end()) cables.push_back({from->second, to->second});
    }
    return cables;
}

std::vector<rack::Link> cablesOf(const rack::Schedule& schedule) {
    std::vector<rack::Link> cables;
    for (const auto& cable : schedule.patch().cables) cables.push_back({cable.from, cable.to});
    return cables;
}

// A rack whose parallel paths are not aligned: every module hears the rack's
// input as it comes, and an output arrives with the longest way to it. The
// cables that carry the previous frame are left out, as the scheduler chooses
// them: the backward ones between modules that feed each other. The rest has
// no loop, and keeps the plug-ins on the way forward through one.
rack::Alignment asTheyCome(const std::vector<rack::Link>& cables,
                           const std::vector<std::int64_t>& costs) {
    std::vector<std::vector<int>> next(costs.size()), forward(costs.size());
    for (const auto& cable : cables) next[static_cast<std::size_t>(cable.from)].push_back(cable.to);
    const auto component = rack::components(next);
    std::vector<int> waiting(costs.size());
    for (const auto& [from, to] : cables) {
        if (component[static_cast<std::size_t>(from)] == component[static_cast<std::size_t>(to)] &&
            from >= to)
            continue;
        forward[static_cast<std::size_t>(from)].push_back(to);
        ++waiting[static_cast<std::size_t>(to)];
    }
    rack::Alignment out;
    out.input.assign(costs.size(), 0);
    out.output.assign(costs.size(), 0);
    out.delay.assign(cables.size(), 0);
    std::queue<std::size_t> ready;
    for (std::size_t i = 0; i < forward.size(); ++i)
        if (!waiting[i]) ready.push(i);
    for (; !ready.empty(); ready.pop()) {
        const std::size_t at = ready.front();
        out.output[at] += costs[at];
        for (const int target : forward[at]) {
            const auto to = static_cast<std::size_t>(target);
            out.output[to] = std::max(out.output[to], out.output[at]);
            if (!--waiting[to]) ready.push(to);
        }
    }
    return out;
}

rack::Alignment alignmentOf(const model::Session& session, Id rack, const std::vector<Id>& modules,
                            const std::vector<rack::Link>& cables,
                            const std::map<Id, std::int64_t>& moduleLatencies) {
    std::vector<std::int64_t> costs(modules.size());
    std::vector<bool> notes(modules.size());
    for (std::size_t i = 0; i < modules.size(); ++i) {
        if (const auto cost = moduleLatencies.find(modules[i]); cost != moduleLatencies.end())
            costs[i] = cost->second;
        notes[i] = session.modules.find(modules[i])->type == model::kNotesModule;
    }
    const auto* found = session.racks.find(rack);
    return found && found->align ? rack::align(cables, costs, notes) : asTheyCome(cables, costs);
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

RackLatencies latenciesOf(const model::Session& session, const std::vector<Id>& modules,
                          const rack::Alignment& alignment) {
    const auto heard = waysOut(session);
    RackLatencies result;
    for (std::size_t i = 0; i < modules.size(); ++i) {
        const auto& type = session.modules.find(modules[i])->type;
        if (type != model::kOutModule && type != model::kNotesOutModule &&
            type != model::kModOutModule)
            continue;
        const auto arrival = alignment.output[i];
        result.outputs[modules[i]] = arrival;
        if (heard.contains(modules[i])) result.latency = std::max(result.latency, arrival);
    }
    return result;
}

}  // namespace

RackLatencies rackLatencies(const model::Session& session, Id rack,
                            const std::map<Id, std::int64_t>& moduleLatencies) {
    const auto modules = modulesOf(session, rack);
    return latenciesOf(
        session, modules,
        alignmentOf(session, rack, modules, cablesOf(session, modules), moduleLatencies));
}

void prepareRackLatencies(Node& node, const model::Session& session) {
    auto& rack = *node.rack;
    std::map<Id, std::int64_t> costs;
    std::vector<Stage*> stages(rack.modules.size());  // of the plugin modules
    for (std::size_t i = 0; i < rack.modules.size(); ++i) {
        const auto* module = session.modules.find(rack.modules[i]);
        if (!module || !module->fx) continue;
        for (auto& stage : node.rackStages)
            if (stage.fx == *module->fx) {
                stages[i] = &stage;
                if (!module->bypass) costs[rack.modules[i]] = stage.latency;
            }
    }
    const auto alignment =
        alignmentOf(session, rack.rack, rack.modules, cablesOf(*rack.schedule), costs);
    rack.schedule->align(alignment);
    rack.inLate.clear();
    for (std::size_t i = 0; i < rack.modules.size(); ++i) {
        if (stages[i]) stages[i]->before = alignment.input[i];
        if (std::find(rack.inIds.begin(), rack.inIds.end(), rack.modules[i]) != rack.inIds.end())
            rack.inLate.push_back(alignment.input[i]);
    }
    const auto result = latenciesOf(session, rack.modules, alignment);
    node.latChain = result.latency;
    rack.outLatencies.clear();
    for (Id id : rack.outIds) rack.outLatencies.push_back(result.outputs.at(id));
    for (auto& out : rack.notesOut) out.latency = result.outputs.at(out.id);
    rack.modOutLatencies.clear();
    for (Id id : rack.modOutIds) rack.modOutLatencies.push_back(result.outputs.at(id));
}

}  // namespace supple::engine::detail

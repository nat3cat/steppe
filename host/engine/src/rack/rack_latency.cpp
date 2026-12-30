// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "rack/rack_latency.h"

#include <algorithm>
#include <cassert>
#include <charconv>
#include <cstdlib>
#include <queue>
#include <set>
#include <string_view>
#include <vector>

#include "rack/rack_node.h"
#include "supple/rack/components.h"

namespace supple::engine::detail {
namespace {

using model::Id;
using Graph = std::vector<std::vector<int>>;  // each module's successors

struct SignalEdge {
    int from = 0;
    int fromOut = 0;
    int to = 0;
    int toIn = 0;
    bool feedback = false;
};

std::vector<Id> modulesOf(const model::Session& session, Id rack) {
    std::vector<Id> modules;
    for (const auto& entry : session.modules)
        if (entry.value->rack == rack) modules.push_back(entry.id);
    return modules;
}

int parseIndexedPort(std::string_view key, std::string_view prefix, int maxCount) {
    if (!key.starts_with(prefix)) return -1;
    key.remove_prefix(prefix.size());
    if (key.empty()) return -1;
    int value = 0;
    const auto [end, ec] = std::from_chars(key.data(), key.data() + key.size(), value);
    if (ec != std::errc{} || end != key.data() + key.size() || value < 1 || value > maxCount)
        return -1;
    return value - 1;
}

const rack::ModuleType* typeOf(const model::RackModule& module, const rack::Catalog* catalog,
                               const rack::Schedule* schedule, std::size_t index) {
    if (schedule && index < schedule->patch().modules.size())
        if (const auto* inst = schedule->patch().modules[index].instance) return &inst->type();
    if (catalog)
        if (const auto* entry = catalog->find(module.type)) return entry->type.get();
    return nullptr;
}

int inputIndexOf(const model::RackModule& module, const rack::ModuleType* type,
                 std::string_view key) {
    if (type) return type->input(key);
    if (module.type == model::kModOutModule)
        return parseIndexedPort(key, "in_", rack::host::kModOutInputs);
    if (module.type == model::kAlignModule)
        return parseIndexedPort(key, "in_", rack::host::kAlignLanes);
    if (module.type == model::kOutModule) return key == "l" ? 0 : key == "r" ? 1 : -1;
    if (module.type == model::kNotesOutModule)
        return key == "pitch" ? 0 : key == "gate" ? 1 : key == "velocity" ? 2 : -1;
    return 0;
}

int outputIndexOf(const model::RackModule& module, const rack::ModuleType* type,
                  std::string_view key) {
    if (type) return type->output(key);
    if (module.type == model::kAlignModule)
        return parseIndexedPort(key, "out_", rack::host::kAlignLanes);
    return 0;
}

struct RackCable : SignalEdge {
    Id id;
    bool param = false;  // moves a knob, of the module or of its plug-in
};

// The rack's cables that carry something, and which of them carry the previous frame: as `schedule`
// has them, or by its rule.
std::vector<RackCable> cablesOf(const model::Session& session, const std::vector<Id>& modules,
                                const std::vector<const rack::ModuleType*>& types,
                                const rack::Catalog* catalog, const rack::Schedule* schedule,
                                const std::set<Id>& absent) {
    std::vector<RackCable> cables;
    if (schedule) {
        const auto& patch = schedule->patch();
        assert(patch.modules.size() == modules.size());
        for (std::size_t i = 0; i < modules.size(); ++i)
            assert(patch.modules[i].id == modules[i].n);
        for (std::size_t i = 0; i < patch.cables.size(); ++i) {
            const auto& c = patch.cables[i];
            const bool param = c.param || c.own;
            RackCable cable;
            cable.from = c.from;
            cable.fromOut = c.output;
            cable.to = c.to;
            cable.toIn = param ? -1 : c.index;
            cable.feedback = schedule->feedback(i);
            cable.id = {model::Kind::Cable, static_cast<std::uint32_t>(c.id)};
            cable.param = param;
            cables.push_back(cable);
        }
        return cables;
    }
    std::map<Id, int> index;
    for (std::size_t i = 0; i < modules.size(); ++i) {
        index[modules[i]] = static_cast<int>(i);
        if (const auto& fx = session.modules.find(modules[i])->fx) index[*fx] = static_cast<int>(i);
    }
    Graph all(modules.size());
    for (const auto& entry : session.cables) {
        const model::Cable& cb = *entry.value;
        const auto from = index.find(cb.from.object);
        const auto to = index.find(cb.to.object);
        if (from == index.end() || to == index.end()) continue;
        if (catalog && !carries(session, cb, *catalog, absent)) continue;
        const auto fi = static_cast<std::size_t>(from->second);
        const auto ti = static_cast<std::size_t>(to->second);
        const bool isFx = cb.to.object.kind == model::Kind::Fx;
        const auto* dstType = types[ti];
        const auto& dstMod = *session.modules.find(modules[ti]);
        RackCable cable;
        cable.id = entry.id;
        cable.param = isFx || (dstType ? dstType->input(cb.to.key) < 0 : cb.amount.has_value());
        cable.from = from->second;
        cable.to = to->second;
        cable.fromOut = outputIndexOf(*session.modules.find(modules[fi]), types[fi], cb.from.key);
        cable.toIn = cable.param ? -1 : inputIndexOf(dstMod, dstType, cb.to.key);
        if (cable.fromOut < 0 || (!cable.param && cable.toIn < 0)) continue;
        all[fi].push_back(to->second);
        cables.push_back(cable);
    }
    const auto component = rack::components(all);
    std::vector<bool> passes;
    for (const Id id : modules)
        passes.push_back(session.modules.find(id)->type == model::kAlignModule);
    const auto place = rack::runOrder(all, component, passes);
    for (RackCable& c : cables)
        c.feedback =
            component[static_cast<std::size_t>(c.from)] ==
                component[static_cast<std::size_t>(c.to)] &&
            place[static_cast<std::size_t>(c.from)] >= place[static_cast<std::size_t>(c.to)];
    return cables;
}

// What goes with the song: two of these start together, though no cable says so.
bool followsSong(std::string_view type) {
    return type == model::kInModule || type == model::kNotesModule ||
           type == "com.suppleaudio.rack.transport";
}

// RackLatencyInfo::apart. `order`: the modules, each behind those it hears; `arrivals`: when the
// signal of each of a module's outputs is there; `silent`: the outputs that have none.
std::vector<RackLatencyInfo::Apart> apartIn(const model::Session& session,
                                            const std::vector<Id>& modules,
                                            const std::vector<RackCable>& cables,
                                            const std::vector<std::size_t>& order,
                                            const std::vector<std::vector<std::int64_t>>& arrivals,
                                            const std::vector<std::vector<bool>>& silent) {
    std::vector<std::vector<const RackCable*>> into(modules.size());
    for (const RackCable& c : cables)
        if (!c.feedback &&
            !silent[static_cast<std::size_t>(c.from)][static_cast<std::size_t>(c.fromOut)])
            into[static_cast<std::size_t>(c.to)].push_back(&c);
    // The modules that each hears, itself included, and last whether it hears the song.
    std::vector<std::vector<bool>> origins(modules.size());
    for (const std::size_t at : order) {
        const auto& module = *session.modules.find(modules[at]);
        auto& mine = origins[at];
        mine.assign(modules.size() + 1, false);
        mine[at] = true;
        mine[modules.size()] = followsSong(module.type);
        for (const RackCable* c : into[at]) {
            if (c->param) continue;
            const auto& theirs = origins[static_cast<std::size_t>(c->from)];
            for (std::size_t k = 0; k < theirs.size(); ++k)
                if (theirs[k]) mine[k] = true;
        }
    }
    std::vector<RackLatencyInfo::Apart> found;
    // Apart from the pass above: a knob's cable may come from a module further on in `order`.
    for (const std::size_t at : order) {
        const auto& module = *session.modules.find(modules[at]);

        // Each input of these is a path of its own.
        const bool alone = module.bypass || module.type == model::kAlignModule ||
                           module.type == model::kModOutModule;
        const auto arrival = [&](const RackCable& c) {
            const auto& outs = arrivals[static_cast<std::size_t>(c.from)];
            const auto out = static_cast<std::size_t>(c.fromOut);
            return out < outs.size() ? outs[out] : 0;
        };
        const auto together = [&](const RackCable& a, const RackCable& b) {
            const auto& x = origins[static_cast<std::size_t>(a.from)];
            const auto& y = origins[static_cast<std::size_t>(b.from)];
            for (std::size_t k = 0; k < x.size(); ++k)
                if (x[k] && y[k]) return true;
            return false;
        };
        RackLatencyInfo::Apart apart{modules[at], {}, 0};
        for (std::size_t i = 0; i < into[at].size(); ++i)
            for (std::size_t j = i + 1; j < into[at].size(); ++j) {
                const RackCable &a = *into[at][i], &b = *into[at][j];
                if (alone && (a.param || b.param || a.toIn != b.toIn)) continue;
                const std::int64_t first = arrival(a), second = arrival(b);
                if (first == second || !together(a, b)) continue;
                apart.arrivals[a.id] = first;
                apart.arrivals[b.id] = second;
                apart.samples = std::max(apart.samples, std::abs(first - second));
            }
        if (apart.samples) found.push_back(std::move(apart));
    }
    std::ranges::sort(found, {}, &RackLatencyInfo::Apart::module);
    return found;
}

// External audio and MIDI destinations heard by the mixer.
std::set<Id> heardRoutes(const model::Session& session) {
    std::set<Id> out;
    for (const auto& entry : session.routes) {
        const auto& route = *entry.value;
        const auto& to = route.to;
        if (route.from.module &&
            ((to.track && session.tracks.contains(*to.track)) ||
             (route.midi && to.module && session.modules.contains(*to.module))))
            out.insert(*route.from.module);
    }
    return out;
}

// External modulation routes, per (Mod Out module, input index 0..15).
std::map<Id, std::array<bool, rack::host::kModOutInputs>> heardModInputs(
    const model::Session& session) {
    std::map<Id, std::array<bool, rack::host::kModOutInputs>> out;
    for (const auto& entry : session.modulations) {
        const auto& src = entry.value->source;
        const int k = parseIndexedPort(src.input, "in_", rack::host::kModOutInputs);
        if (k >= 0) out[src.module][static_cast<std::size_t>(k)] = true;
    }
    return out;
}

}  // namespace

bool carries(const model::Session& session, const model::Cable& cable, const rack::Catalog& catalog,
             const std::set<Id>& absent) {
    const auto type = [&](Id module) -> const rack::ModuleType* {
        const auto* m = session.modules.find(module);
        const auto* entry = m ? catalog.find(m->type) : nullptr;
        return entry ? entry->type.get() : nullptr;
    };
    const rack::ModuleType* const from = type(cable.from.object);
    if (!from || from->output(cable.from.key) < 0) return false;
    if (cable.to.object.kind == model::Kind::Fx) return !absent.contains(cable.to.object);
    const rack::ModuleType* const to = type(cable.to.object);
    if (!to) return false;
    if (to->input(cable.to.key) >= 0) return true;
    const int param = to->param(cable.to.key);
    if (param < 0) return false;
    const rack::sd::ParamModel& knob = to->params()[static_cast<std::size_t>(param)];
    return knob.kind != rack::sd::ParamModel::Kind::Toggle && !knob.output;
}

RackLatencies rackLatencies(const model::Session& session, Id rack,
                            const RackModuleLatencies& moduleLatencies,
                            const rack::Catalog* catalog, const rack::Schedule* schedule,
                            double sampleRate) {
    const auto modules = modulesOf(session, rack);
    const std::size_t count = modules.size();
    std::vector<const rack::ModuleType*> types(count, nullptr);
    for (std::size_t i = 0; i < count; ++i)
        types[i] = typeOf(*session.modules.find(modules[i]), catalog, schedule, i);

    const auto cables =
        cablesOf(session, modules, types, catalog, schedule, moduleLatencies.absent);
    // A parameter's cable doesn't delay the signals of its module.
    std::vector<SignalEdge> edges;
    for (const RackCable& c : cables)
        if (!c.param) edges.push_back(c);

    // Input/output port counts per module (at least what edges address).
    std::vector<std::size_t> inCount(count, 1), outCount(count, 1);
    for (std::size_t i = 0; i < count; ++i) {
        const auto& m = *session.modules.find(modules[i]);
        if (types[i]) {
            inCount[i] = std::max<std::size_t>(1, types[i]->inputs().size());
            outCount[i] = std::max<std::size_t>(1, types[i]->outputs().size());
        } else if (m.type == model::kModOutModule) {
            inCount[i] = static_cast<std::size_t>(rack::host::kModOutInputs);
        } else if (m.type == model::kAlignModule) {
            inCount[i] = static_cast<std::size_t>(rack::host::kAlignLanes);
            outCount[i] = static_cast<std::size_t>(rack::host::kAlignLanes);
        } else if (m.type == model::kOutModule) {
            inCount[i] = 2;
        } else if (m.type == model::kNotesOutModule) {
            inCount[i] = 3;
        }
    }
    for (const SignalEdge& e : edges) {
        const auto f = static_cast<std::size_t>(e.from);
        const auto t = static_cast<std::size_t>(e.to);
        outCount[f] = std::max(outCount[f], static_cast<std::size_t>(e.fromOut + 1));
        inCount[t] = std::max(inCount[t], static_cast<std::size_t>(e.toIn + 1));
    }

    // Per-module intrinsic output latencies (0 when bypassed).
    RackLatencies result;
    result.sampleRate = sampleRate;
    std::vector<std::vector<std::int64_t>> ownOutputs(count);
    for (std::size_t i = 0; i < count; ++i) {
        const Id id = modules[i];
        const auto& mod = *session.modules.find(id);
        ownOutputs[i].assign(outCount[i], 0);
        if (const auto raw = moduleLatencies.raw.find(id);
            raw != moduleLatencies.raw.end() && raw->second > 0)
            result.moduleRawLatencies[id] = raw->second;
        if (mod.bypass) continue;
        if (const auto perOut = moduleLatencies.outputs.find(id);
            perOut != moduleLatencies.outputs.end()) {
            const std::size_t n = std::min(ownOutputs[i].size(), perOut->second.size());
            for (std::size_t o = 0; o < n; ++o)
                ownOutputs[i][o] = std::max<std::int64_t>(0, perOut->second[o]);
        } else if (const auto uni = moduleLatencies.uniform.find(id);
                   uni != moduleLatencies.uniform.end()) {
            std::fill(ownOutputs[i].begin(), ownOutputs[i].end(),
                      std::max<std::int64_t>(0, uni->second));
        }
        std::int64_t maxOwn = 0;
        for (std::int64_t v : ownOutputs[i]) maxOwn = std::max(maxOwn, v);
        if (maxOwn > 0) {
            result.moduleLatencies[id] = maxOwn;
            result.moduleOutputLatencies[id] = ownOutputs[i];
        }
    }

    // Forward signal DAG and per-input connectivity.
    std::vector<std::vector<SignalEdge>> forward(count);
    std::vector<int> waiting(count, 0);
    std::vector<std::vector<bool>> inHasAny(count), inHasForward(count);
    for (std::size_t i = 0; i < count; ++i) {
        inHasAny[i].assign(inCount[i], false);
        inHasForward[i].assign(inCount[i], false);
    }
    auto sounding = inHasForward;  // the inputs that a signal reaches
    for (const SignalEdge& e : edges) {
        const auto ti = static_cast<std::size_t>(e.to);
        inHasAny[ti][static_cast<std::size_t>(e.toIn)] = true;
        if (e.feedback) continue;
        inHasForward[ti][static_cast<std::size_t>(e.toIn)] = true;
        forward[static_cast<std::size_t>(e.from)].push_back(e);
        ++waiting[ti];
    }

    std::vector<std::vector<std::int64_t>> inArrival(count);
    for (std::size_t i = 0; i < count; ++i) inArrival[i].assign(inCount[i], 0);

    std::vector<std::size_t> order;
    std::vector<std::vector<std::int64_t>> outArrivals(count);
    std::vector<std::vector<bool>> silent(count);
    for (std::size_t i = 0; i < count; ++i)
        silent[i].assign(outCount[i],
                         (catalog || schedule) && !types[i]);  // a type that is not installed
    std::queue<std::size_t> ready;
    for (std::size_t i = 0; i < count; ++i)
        if (waiting[i] == 0) ready.push(i);

    for (; !ready.empty(); ready.pop()) {
        const std::size_t at = ready.front();
        const Id id = modules[at];
        const auto& mod = *session.modules.find(id);
        std::int64_t inMax = 0;
        for (std::int64_t v : inArrival[at]) inMax = std::max(inMax, v);
        result.moduleInputArrivals[id] = inMax;

        std::vector<std::int64_t> outArrival(outCount[at], 0);
        if (mod.type == model::kAlignModule) {
            RackLatencyInfo::Align info;
            for (int k = 0; k < rack::host::kAlignLanes; ++k) {
                const auto u = static_cast<std::size_t>(k);
                info.connected[u] = u < inHasAny[at].size() && inHasAny[at][u];
                info.forwardConnected[u] = u < inHasForward[at].size() && inHasForward[at][u];
                info.inputArrival[u] = u < inArrival[at].size() ? inArrival[at][u] : 0;
                if (!mod.bypass && info.forwardConnected[u])
                    info.target = std::max(info.target, info.inputArrival[u]);
            }
            for (int k = 0; k < rack::host::kAlignLanes; ++k) {
                const auto u = static_cast<std::size_t>(k);
                if (mod.bypass) {
                    info.applied[u] = 0;
                    if (u < outArrival.size()) outArrival[u] = info.inputArrival[u];
                } else if (info.forwardConnected[u]) {
                    info.applied[u] = std::clamp<std::int64_t>(info.target - info.inputArrival[u],
                                                               0, rack::host::kMaxAlignDelay);
                    if (u < outArrival.size())
                        outArrival[u] = info.inputArrival[u] + info.applied[u];
                } else {
                    // Unconnected or feedback-only lanes add no delay.
                    info.applied[u] = 0;
                    if (u < outArrival.size()) outArrival[u] = 0;
                }
                if (u < silent[at].size()) silent[at][u] = !sounding[at][u];
            }
            result.aligns[id] = info;
        } else if (mod.bypass) {
            if (types[at]) {
                // Mirror Schedule::run's bypass routing: first matching input per output.
                std::vector<char> passed(types[at]->inputs().size(), 0);
                silent[at].assign(outCount[at], true);
                for (std::size_t o = 0; o < types[at]->outputs().size(); ++o) {
                    const auto sig = types[at]->output(static_cast<int>(o)).signal;
                    for (std::size_t k = 0; k < types[at]->inputs().size(); ++k) {
                        if (passed[k] || types[at]->input(static_cast<int>(k)).signal != sig)
                            continue;
                        passed[k] = 1;
                        outArrival[o] = inArrival[at][k];
                        silent[at][o] = !sounding[at][k];
                        break;
                    }
                }
            } else {
                std::fill(outArrival.begin(), outArrival.end(), inMax);
            }
        } else {
            for (std::size_t o = 0; o < outCount[at]; ++o)
                outArrival[o] = inMax + ownOutputs[at][o];
        }

        for (const SignalEdge& e : forward[at]) {
            const auto to = static_cast<std::size_t>(e.to);
            const auto toIn = static_cast<std::size_t>(e.toIn);
            const auto fromOut = static_cast<std::size_t>(e.fromOut);
            if (!silent[at][fromOut]) sounding[to][toIn] = true;
            inArrival[to][toIn] = std::max(inArrival[to][toIn], outArrival[fromOut]);
            if (--waiting[to] == 0) ready.push(to);
        }
        order.push_back(at);
        outArrivals[at] = std::move(outArrival);
    }
    if (!result.moduleLatencies.empty())
        result.apart = apartIn(session, modules, cables, order, outArrivals, silent);

    const auto heard = heardRoutes(session);
    const auto heardMods = heardModInputs(session);
    for (std::size_t i = 0; i < count; ++i) {
        const Id id = modules[i];
        const auto& type = session.modules.find(id)->type;
        if (type == model::kOutModule || type == model::kNotesOutModule) {
            const std::int64_t arrival = result.moduleInputArrivals[id];
            result.outputs[id] = arrival;
            if (heard.contains(id)) result.latency = std::max(result.latency, arrival);
        } else if (type == model::kModOutModule) {
            std::array<std::int64_t, rack::host::kModOutInputs> inputs{};
            std::array<bool, rack::host::kModOutInputs> connected{};
            const auto routedIt = heardMods.find(id);
            bool anyRouted = false;
            std::int64_t routedMax = 0, connectedMax = 0;
            for (std::size_t k = 0; k < static_cast<std::size_t>(rack::host::kModOutInputs); ++k) {
                const std::int64_t arr = k < inArrival[i].size() ? inArrival[i][k] : 0;
                const bool wired = k < inHasAny[i].size() && inHasAny[i][k];
                const bool routed = routedIt != heardMods.end() && routedIt->second[k];
                inputs[k] = arr;
                connected[k] = wired || routed;
                if (wired) connectedMax = std::max(connectedMax, arr);
                if (routed) {
                    anyRouted = true;
                    routedMax = std::max(routedMax, arr);
                    result.latency = std::max(result.latency, arr);
                }
            }
            result.modOutInputs[id] = inputs;
            result.modOutConnected[id] = connected;
            result.outputs[id] = anyRouted ? routedMax : connectedMax;
        }
    }
    return result;
}

RackLatencies rackLatencies(const model::Session& session, Id rack,
                            const std::map<Id, std::int64_t>& moduleLatencies,
                            const rack::Schedule* schedule) {
    RackModuleLatencies latencies;
    latencies.uniform = moduleLatencies;
    return rackLatencies(session, rack, latencies, nullptr, schedule);
}

Status prepareRackLatencies(Node& node, const model::Session& session, double sampleRate) {
    auto& rack = *node.rack;
    RackModuleLatencies costs;
    const auto* patchModules = rack.schedule ? &rack.schedule->patch().modules : nullptr;
    for (std::size_t i = 0; i < rack.modules.size(); ++i) {
        const Id id = rack.modules[i];
        const auto* module = session.modules.find(id);
        if (!module) continue;
        if (module->fx) {
            for (const auto& stage : node.rackStages)
                if (stage.fx == *module->fx) {
                    if (stage.latency > 0) costs.raw[id] = stage.latency;
                    if (!module->bypass) costs.uniform[id] = compLatency(stage);
                }
            continue;
        }
        if (patchModules && i < patchModules->size()) {
            const rack::Instance* inst = (*patchModules)[i].instance;
            if (!inst) continue;
            const auto& perOut = inst->outputLatencies();
            std::int64_t maxOut = 0;
            for (std::int64_t v : perOut) maxOut = std::max(maxOut, v);
            // A script declaration sizes other nodes' delay lines, outside the
            // script's own memory budget. Reject oversized claims before allocation.
            if (!module->bypass && maxOut > rack::host::kMaxAlignDelay)
                return Error("rack.latency",
                             id.str() + " reports more than " +
                                 std::to_string(rack::host::kMaxAlignDelay) + " samples of latency",
                             "/module", "check the output latency declared in prepare()");
            if (maxOut > 0) {
                costs.raw[id] = maxOut;
                if (!module->bypass) costs.outputs[id] = perOut;
            }
        }
    }
    const auto result =
        rackLatencies(session, rack.rack, costs, nullptr, rack.schedule.get(), sampleRate);
    node.latChain = result.latency;
    rack.outLatencies.clear();
    for (Id id : rack.outIds) rack.outLatencies.push_back(result.outputs.at(id));
    for (auto& out : rack.notesOut) out.latency = result.outputs.at(out.id);
    rack.modOutLatencies.clear();
    rack.modOutInputLatencies.clear();
    for (Id id : rack.modOutIds) {
        rack.modOutLatencies.push_back(result.outputs.at(id));
        rack.modOutInputLatencies.push_back(result.modOutInputs.at(id));
    }
    // Upstream arrival at each hosted plug-in module's inputs sets its stage's
    // automation and transport timing in prepareRack.
    for (Id id : rack.modules) {
        const auto* module = session.modules.find(id);
        if (!module || !module->fx) continue;
        const auto arrived = result.moduleInputArrivals.find(id);
        const std::int64_t before =
            arrived == result.moduleInputArrivals.end() ? 0 : arrived->second;
        for (Stage& stage : node.rackStages)
            if (stage.fx == *module->fx) stage.before = before;
    }
    for (AlignBinding& binding : rack.aligns) {
        const auto& info = result.aligns.at(binding.id);
        for (std::size_t i = 0; i < info.applied.size(); ++i)
            if (info.forwardConnected[i] && info.inputArrival[i] + info.applied[i] < info.target)
                return Error("rack.latency",
                             binding.id.str() + " needs more than " +
                                 std::to_string(rack::host::kMaxAlignDelay) +
                                 " samples of alignment",
                             "/module", "reduce the latency difference between lanes");
        binding.applied = info.applied;
        binding.state.init(binding.applied);
    }
    rack.latencyInfo = result;
    return okStatus();
}

}  // namespace supple::engine::detail

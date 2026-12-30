// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Signals that set out together and meet apart in a rack: who is told, and the module that makes
// up for it (rack.md#latency).
#pragma once

#include <functional>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "rack/rack_latency.h"
#include "supple/cmd/bus.h"

namespace supple::engine {
class EngineApp;
class InstancePool;

// What the modules of a rack take, as far as is known.
struct RackCosts {
    detail::RackModuleLatencies latencies;
    std::vector<std::string> problems;  // plug-ins that could not be asked
    bool known = true;
    double rate = 48000;
};
// What to do about a plug-in that is not running: leave it, start one to ask it, or take it to
// have some latency.
enum class ColdPlugins { Leave, Ask, Suppose };
// `ask`: what a plug-in takes that is not running in `pool`, or none: it is not there.
using AskLatency =
    std::function<Result<std::optional<std::int64_t>>(model::Id fx, const model::FxInstance&)>;
RackCosts rackCosts(const model::Session& s, model::Id rack, const rack::Catalog& catalog,
                    const InstancePool& pool, double rate, const AskLatency& ask);
RackCosts rackCosts(EngineApp& app, const model::Session& s, model::Id rack, ColdPlugins cold);
// The rack's plug-ins that aren't there, as far as is known without a search for them.
std::set<model::Id> absentPlugins(const EngineApp& app, const model::Session& s, model::Id rack);
RackLatencyInfo rackLatencies(EngineApp& app, const model::Session& s, model::Id rack,
                              const RackCosts& costs);

// "mo_5 (Mixer) hears signals that set out together 2048 samples (42.7 ms) apart: ..."
std::string describeApart(const rack::Catalog& catalog, const model::Session& s,
                          const RackLatencyInfo::Apart& apart, double rate);
// Warns of the places where signals meet apart in the rack as it is now, and did not in `before`.
void warnApart(cmd::Context& ctx, const model::Session& before, model::Id rack);

void registerRackAlign(cmd::Registry& registry);

}  // namespace supple::engine

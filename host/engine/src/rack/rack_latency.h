// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <set>
#include <vector>

#include "supple/engine/realtime.h"
#include "supple/model/session.h"
#include "supple/rack/host_modules.h"
#include "supple/rack/module_type.h"
#include "supple/rack/schedule.h"

namespace supple::engine::detail {

using RackLatencies = RackLatencyInfo;

// Per-module intrinsic latencies for latency solving. A module in `outputs`
// supplies per-output latencies (indexed by output port); `uniform` applies one
// latency to every output of the module (e.g. a hosted plug-in). `raw` records
// unignored latency for inspection (e.g. a hosted plug-in with pdc: ignore).
struct RackModuleLatencies {
    std::map<model::Id, std::vector<std::int64_t>> outputs;
    std::map<model::Id, std::int64_t> uniform;
    std::map<model::Id, std::int64_t> raw;
    std::set<model::Id> absent;  // plug-ins that aren't there: no cable moves their parameters
};

// Whether a cable carries something, in a rack whose modules are of the types in `catalog`: what
// leads through one that doesn't is no loop. One at a module of a type that isn't installed
// doesn't, nor one at a port or a knob its module hasn't (its source was written again), nor one
// into a plug-in in `absent`.
bool carries(const model::Session& session, const model::Cable& cable, const rack::Catalog& catalog,
             const std::set<model::Id>& absent);

// Longest forward signal paths after removing scheduler feedback cables and
// excluding parameter modulation cables; routed audio, MIDI and Mod Out outputs
// set the rack's reported latency.
RackLatencies rackLatencies(const model::Session& session, model::Id rack,
                            const RackModuleLatencies& moduleLatencies,
                            const rack::Catalog* catalog = nullptr,
                            const rack::Schedule* schedule = nullptr, double sampleRate = 48000.0);

// Convenience overload with uniform per-module latencies (tests).
RackLatencies rackLatencies(const model::Session& session, model::Id rack,
                            const std::map<model::Id, std::int64_t>& moduleLatencies,
                            const rack::Schedule* schedule = nullptr);

struct Node;
Status prepareRackLatencies(Node& node, const model::Session& session, double sampleRate);

}  // namespace supple::engine::detail

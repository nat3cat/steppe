// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What a modulation route joins (ADR-0096, session-model "Modulation"): an input of a
// rack's Mod Out module, and a parameter outside the rack.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "param_ref.h"
#include "supple/base/result.h"
#include "supple/cmd/bus.h"
#include "supple/engine/app.h"
#include "supple/model/session.h"
#include "supple/schema/schema.h"

namespace supple::engine {

struct SourceArg {
    std::string module, input;
};
struct TargetArg {
    std::optional<std::string> fx, track, route;
    std::string param;
};
schema::Schema<SourceArg> sourceSchema();
schema::Schema<TargetArg> targetSchema();
model::EnvTarget targetOf(const TargetArg& target);
TargetArg targetArg(const model::EnvTarget& target);
// A target names one of fx, track and route.
Status checkOneTarget(const TargetArg& target);

// The parameter a route into `fx` drives, found as the plan binds it (bindModulation):
// not read-only or a bypass; modulatable, or automatable and reached through its
// envelope (`envelope`; a VST3's always is).
struct PluginParam {
    host::ParamInfo info;
    bool envelope = false;
    std::string canonical;  // what the route stores (param_ref.h)
};
// `ambiguity`: Refuse for a reference the caller gives now; First for one a route
// already stores (an older file's name binds as the plan binds it).
Result<PluginParam> modulatableParam(EngineApp& app, const model::FxInstance& fx,
                                     const std::string& key,
                                     detail::Ambiguity ambiguity = detail::Ambiguity::First);

// Whether an active envelope on `fxId` plays parameter `clapId`: the lane that carries
// a route through the envelope.
bool activeEnvelopeOn(EngineApp& app, const model::Session& s, model::Id fxId,
                      const model::FxInstance& fx, std::uint32_t clapId);

// What adding or changing a route can answer; `add` includes the route limit.
std::vector<cmd::ErrorSpec> routeErrors(bool add);

}  // namespace supple::engine

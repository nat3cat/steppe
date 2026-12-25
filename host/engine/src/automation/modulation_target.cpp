// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "automation/modulation_target.h"

#include <algorithm>

#include "commands/command_helpers.h"
#include "commands/owner_args.h"
#include "commands/param_ref.h"

namespace supple::engine {
schema::Schema<SourceArg> sourceSchema() {
    return schema::object<SourceArg>("modulation_source")
        .field("module", &SourceArg::module, idArg("mo", "Mod Out module"))
        .field("input", &SourceArg::input,
               schema::string()
                   .pattern("^in_([1-9]|1[0-6])$", "a Mod Out input")
                   .doc("One of the Mod Out's inputs, in_1 .. in_16."))
        .build();
}

schema::Schema<TargetArg> targetSchema() {
    return schema::object<TargetArg>("modulation_target")
        .field("fx", &TargetArg::fx, idArg("fx", "Plugin instance"))
        .field("track", &TargetArg::track,
               idArg("tr", "Track").doc("A track's volume, pan or width."))
        .field("route", &TargetArg::route, idArg("sd", "Route").doc("A send's volume."))
        .field("param", &TargetArg::param,
               schema::string().minLength(1).doc(
                   "A plug-in parameter's key, name or decimal CLAP id (fx.describe marks "
                   "the modulatable ones); volume, pan or width for a track; volume for a "
                   "route."))
        .build();
}

model::EnvTarget targetOf(const TargetArg& t) {
    const std::string& id = t.fx ? *t.fx : t.track ? *t.track : *t.route;
    return {*Id::parse(id), t.param};
}

TargetArg targetArg(const model::EnvTarget& t) {
    TargetArg out;
    out.param = t.param;
    (t.object.kind == model::Kind::Fx      ? out.fx
     : t.object.kind == model::Kind::Track ? out.track
                                           : out.route) = t.object.str();
    return out;
}

Status checkOneTarget(const TargetArg& target) {
    if (target.fx.has_value() + target.track.has_value() + target.route.has_value() == 1) return {};
    return Error("modulation.target", "a target names one fx, track or route", "/target",
                 "give {fx, param}, {track, param} or {route, param: volume}, e.g. "
                 "{\"fx\": \"fx_1\", \"param\": \"cutoff\"}");
}

namespace {

std::string pluginName(EngineApp& app, const model::FxInstance& fx) {
    auto info = app.plugins().find(fx.plugin.id);
    return info && !info->name.empty() ? info->name : fx.plugin.id;
}

}  // namespace

Result<PluginParam> modulatableParam(EngineApp& app, const model::FxInstance& fx,
                                     const std::string& key, detail::Ambiguity ambiguity) {
    auto params = app.fx().params(fx);
    if (!params) return std::move(params).error();
    auto schema = app.fx().schema(fx);
    const json::Value* described = schema && schema->isObject() ? &*schema : nullptr;
    auto target = detail::resolvePluginMod(*params, described, key, fx.plugin.format == "vst3",
                                           ambiguity, pluginName(app, fx));
    if (!target) return std::move(target).error();
    for (const host::ParamInfo& p : *params)
        if (p.id == target->param) {
            if (p.flags & (CLAP_PARAM_IS_READONLY | CLAP_PARAM_IS_BYPASS))
                return Error("modulation.target", p.name + " is read-only or a bypass", "",
                             "fx.describe marks the parameters a route can take (modulatable)");
            return PluginParam{p, target->envelope, target->canonical};
        }
    return Error("modulation.target", pluginName(app, fx) + " has no parameter \"" + key + "\"", "",
                 "fx.describe lists its parameters");
}

namespace {
// Whether the plan makes a lane of it: an envelope without points plays nothing.
bool hasPoints(const model::Session& s, Id id, const model::Envelope& env) {
    return !env.points.empty() || !model::effectivePoints(s, id).empty();
}
}  // namespace

bool activeEnvelopeOn(EngineApp& app, const model::Session& s, Id fxId, const model::FxInstance& fx,
                      std::uint32_t clapId) {
    auto params = app.fx().params(fx);
    if (!params) return false;
    auto schema = app.fx().schema(fx);
    const json::Value* described = schema && schema->isObject() ? &*schema : nullptr;
    for (const auto& e : s.envelopes) {
        const model::Envelope& env = *e.value;
        if (!env.active || env.target.object != fxId || !hasPoints(s, e.id, env)) continue;
        auto t = detail::resolvePluginMod(*params, described, env.target.param,
                                          fx.plugin.format == "vst3");
        if (t && t->param == clapId) return true;
    }
    return false;
}

Result<std::optional<Id>> addCarrier(EngineApp& app, Id fxId, const FxQueries::ModTarget& target,
                                     std::optional<double> value) {
    if (!target.envelope) return std::optional<Id>{};
    const model::Session s = app.view();
    const model::FxInstance& fx = *s.fx.find(fxId);
    std::optional<Id> empty;
    for (const auto& e : s.envelopes) {
        const model::Envelope& env = *e.value;
        if (env.target.object != fxId) continue;
        if (env.target.param != target.canonical) {
            const auto other = modulatableParam(app, fx, env.target.param);
            if (!other || other->info.id != target.param) continue;
        }
        if (env.active && hasPoints(s, e.id, env)) return std::optional<Id>{};
        if (env.active) {
            empty = e.id;
            break;
        }
        return Error("env.exists",
                     e.id.str() + " automates " + app.fx().paramName(fxId, target.canonical) +
                         " and is off, so it carries no modulation",
                     "", "turn it on with env.set {env: \"" + e.id.str() + "\", active: true}");
    }
    if (!value) {
        auto now = app.fx().envelopeValue(fxId, fx, target.canonical, target.param);
        if (!now) return std::move(now).error();
        value = *now;
    }
    if (empty) {
        app.txn().modify<model::Envelope>(
            *empty, [&](model::Envelope& env) { env.points = {{0.0, *value}}; });
        return empty;
    }
    model::Envelope env;
    env.target = {fxId, target.canonical};
    if (clipKindOfFx(s, fxId) == model::ClipKind::Audio) env.timebase = model::Timebase::Time;
    env.points = {{0.0, *value}};
    return std::optional<Id>(app.txn().create(std::move(env)));
}

const model::Envelope* carrierOf(EngineApp& app, const model::Session& s,
                                 const model::Cable& cable) {
    const model::FxInstance* fx = s.fx.find(cable.to.object);
    if (!fx) return nullptr;
    const auto active = std::find_if(s.envelopes.begin(), s.envelopes.end(), [&](const auto& e) {
        return e.value->active && e.value->target.object == cable.to.object &&
               e.value->target.param == cable.to.key && !e.value->points.empty();
    });
    if (active == s.envelopes.end()) return nullptr;
    const auto param = modulatableParam(app, *fx, cable.to.key);
    return param && param->envelope ? active->value.get() : nullptr;
}

std::vector<cmd::ErrorSpec> routeErrors(bool add) {
    std::vector<cmd::ErrorSpec> out = {
        {"modulation.source", "the source is not a Mod Out module",
         "use rack.get to find the rack's Mod Out, or add one with module.add"},
        {"modulation.target", "the target is missing, not one object, or not modulatable",
         "check fx.describe or the track's params, and name one fx, track or route"},
        {"modulation.envelope", "the parameter takes routes through an envelope it lacks",
         "add one with env.add, or use modulate, which adds it"},
        {"modulation.depth", "the depth is outside the target's range",
         "-1..1 for a plug-in parameter, -48..48 dB for volume, -200..200 % for pan or width"},
        {"modulation.duplicate", "the same source already reaches that parameter",
         "change that route's depth with modulation.set instead"},
        {"modulation.cycle", "the route would let its rack hear what it modulates",
         "modulate another track, or remove the send into the rack's In module"}};
    if (add)
        out.push_back({"modulation.limit", "the project holds the most routes it can",
                       "remove routes you no longer need with modulation.remove"});
    return out;
}

}  // namespace supple::engine

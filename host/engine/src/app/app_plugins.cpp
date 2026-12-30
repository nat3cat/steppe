// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// EngineApp's plug-ins: what changes the library and what plays together.
#include <algorithm>

#include <clap/ext/params.h>

#include "automation/env_domain.h"
#include "supple/engine/app.h"
#include "supple/engine/racks.h"

namespace supple::engine {

Result<bool> EngineApp::setLoadOverride(const host::PluginInfo& info, LoadMode mode) {
    auto changed = plugins_.setOverride(info, mode, pool_->isStock(info));
    if (!changed || !*changed) return changed;
    pool_->setOverrides(plugins_.overrides());
    pool_->restartPlugin(info.format, info.id);
    for (const auto& entry : head().fx)
        if (plugins_.names(entry.value->plugin, info)) failures_.forget(entry.id);
    headChanged();  // a running engine plays fresh instances from its next plan
    return true;
}

Result<json::Value> EngineApp::setPlainParams(model::Id id, const json::Value& values) {
    auto edit = fx_.withPlainParams(id, values);
    if (!edit) return std::move(edit).error();
    txn().putBlob(*edit->fx.state, std::move(edit->state));
    txn().put<model::FxInstance>(id, std::move(edit->fx));
    return std::move(edit->changed);
}

model::EvenScale EngineApp::evenScale(const model::Session& s, const model::EnvTarget& target) {
    if (target.object.kind != model::Kind::Fx || !s.fx.find(target.object)) return {};
    auto domain = envDomain(*this, s, target, "");
    if (!domain) return {};
    if (domain->semantic) {
        const std::shared_ptr<const params::DescribedParam> spec = std::move(domain->semantic);
        return {[spec](double v) {
                    return params::toNormalized(spec->spec, params::clampPhysical(spec->spec, v));
                },
                [spec](double v) { return params::fromNormalized(spec->spec, v); }};
    }
    // A VST3's own scale, asked of the instance: it lives as long as the pass that asks. A copy
    // that this edit made has none yet, and the plug-in it is of has the same scale.
    const auto runs = [this](model::Id fx) {
        const host::Instance* in = pool_->find(fx);
        return in && !in->failed();
    };
    model::Id asks = target.object;
    if (pool_->size() > 0 && !runs(asks))
        for (const auto& e : s.fx)
            if (e.value->plugin.id == s.fx.find(target.object)->plugin.id && runs(e.id)) {
                asks = e.id;
                break;
            }
    const host::Instance* running = pool_->find(asks);
    if (!running || !running->paramsNormalized() || !domain->paramId) return {};
    const auto asked = [this, asks](auto ask) {
        return [this, asks, ask](double v) {
            const host::Instance* in = pool_->find(asks);
            const auto answer = in ? ask(*in, v) : Result<double>(v);
            return answer ? *answer : v;
        };
    };
    const auto id = *domain->paramId;
    return {asked([id](const host::Instance& in, double v) { return in.normalizedParam(id, v); }),
            asked([id](const host::Instance& in, double v) { return in.plainParam(id, v); })};
}

std::optional<double> EngineApp::ownValue(const model::Session& s, const model::EnvTarget& target) {
    if (const model::FxInstance* fx = s.fx.find(target.object)) {
        const auto domain = envDomain(*this, s, target, "");
        if (!domain || !domain->paramId) return std::nullopt;
        const auto value =
            fx_.envelopeValue(target.object, *fx, domain->canonical, *domain->paramId);
        return value ? std::optional(*value) : std::nullopt;
    }
    const model::RackModule* module = s.modules.find(target.object);
    return module ? moduleKnobValue(*modules_, *module, target.param) : std::nullopt;
}

std::optional<double> EngineApp::controlValue(const model::Session& s,
                                              const model::EnvTarget& target) {
    const bool hosted = target.object.kind == model::Kind::Module ||
                        (target.object.kind == model::Kind::Fx && !model::hostControl(target));
    return hosted ? ownValue(s, target) : model::mixerValue(s, target);
}

bool EngineApp::stepped(const model::Session& s, const model::EnvTarget& target) {
    const auto domain = envDomain(*this, s, target, "");
    if (!domain) return false;
    if (domain->knob) return domain->knob->kind != script::detail::ParamModel::Kind::Continuous;
    if (domain->semantic) return domain->semantic->spec.type != params::Type::Float;
    const auto* fx = s.fx.find(target.object);
    if (!fx) return false;
    const auto params = fx_.params(*fx);
    return params && std::ranges::any_of(*params, [&](const host::ParamInfo& p) {
               return p.id == domain->paramId && (p.flags & CLAP_PARAM_IS_STEPPED);
           });
}

void EngineApp::takeBack(const model::Session& s, const model::EnvTarget& target) {
    const model::FxInstance* fx = s.fx.find(target.object);
    if (!fx) return;
    if (const auto domain = envDomain(*this, s, target, ""); domain && domain->paramId)
        pool_->takeBack(target.object, *fx, *domain->paramId);
}

Status EngineApp::setPluginIsolation(model::Isolation isolation) {
    SUPPLE_TRY(plugins_.setIsolation(isolation));
    pool_->setDefaultIsolation(isolation);
    return okStatus();
}

model::Isolation EngineApp::effectiveIsolation(model::Id fx) const {
    const model::FxInstance* instance = head().fx.find(fx);
    return instance ? pool_->effectiveIsolation(fx, *instance) : model::Isolation::InProcess;
}

model::Isolation EngineApp::inheritedIsolation(model::Id fx) const {
    const model::FxInstance* instance = head().fx.find(fx);
    return instance ? pool_->inheritedIsolation(*instance) : model::Isolation::InProcess;
}

void EngineApp::restartFx(model::Id fx) { restartPlayers({&fx, 1}); }

void EngineApp::restartPlayers(std::span<const model::Id> effects) {
    if (effects.empty()) return;
    for (auto id : effects) {
        pool_->restart(id);
        failures_.forget(id);
    }
    headChanged();  // a running engine gets all the new instances in one plan
}

}  // namespace supple::engine

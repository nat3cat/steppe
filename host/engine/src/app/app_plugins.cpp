// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// EngineApp's plug-ins: what changes the library and what plays together.
#include "automation/env_domain.h"
#include "supple/engine/app.h"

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
    const host::Instance* running = pool_->find(target.object);
    if (!running || !running->paramsNormalized() || !domain->paramId) return {};
    // A VST3's own scale, asked of the instance: it lives as long as the pass that asks.
    const auto asked = [this, fx = target.object](auto ask) {
        return [this, fx, ask](double v) {
            const host::Instance* in = pool_->find(fx);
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
    return std::nullopt;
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

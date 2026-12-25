// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// EngineApp's plug-ins: what changes the library and what plays together.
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

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "plugins/fx_attention.h"

namespace supple::gui {

FxAttention::Mark FxAttention::markOf(model::Id fx, const model::FxInstance& instance) const {
    if (app_.plugins().modeOf(instance.plugin) == engine::LoadMode::Disable) return Mark::Disabled;
    return failed_.contains(fx) ? Mark::Failed : Mark::None;
}

bool FxAttention::chainNeeds(const model::Session& session, const model::Track& track) const {
    for (const auto* chain : {&track.chain, &track.inputChain})
        for (const model::Id& id : *chain)
            if (const model::FxInstance* f = session.fx.find(id); f && markOf(id, *f) != Mark::None)
                return true;
    return false;
}

std::string FxAttention::failureMessage(model::Id fx, std::string label,
                                        std::string_view recovery) const {
    label += " failed";
    if (const auto& reason = failed_.at(fx).reason; !reason.empty()) label += " (" + reason + ")";
    label += ". ";
    return label.append(recovery);
}

bool FxAttention::poll() {
    const auto version = app_.plugins().overridesVersion();
    if (version == overrides_ && failed_ == reports.get()) return false;
    overrides_ = version;
    failed_ = reports.get();
    return true;
}

}  // namespace supple::gui

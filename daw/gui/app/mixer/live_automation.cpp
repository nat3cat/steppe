// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "mixer/live_automation.h"

#include <algorithm>

#include "supple/engine/realtime.h"
#include "supple/model/env_curve.h"
#include "supple/model/groups.h"

namespace supple::gui {

views::AutomatedControls LiveAutomation::read() {
    const engine::EngineApp& app = commands_.app();
    const model::Session& s = app.head();
    if (s.version != version_ || app.projectGeneration() != generation_) {
        version_ = s.version;
        generation_ = app.projectGeneration();
        curves_.clear();
        for (const auto& e : s.envelopes)
            if (e.value->active && model::mixerEnvelope(e.value->target) &&
                !model::levelEnvelope(s, e.id) &&
                model::playingEnvelope(s, e.value->target) == e.id)
                curves_.push_back(e.value->target);
    }
    views::AutomatedControls now;
    if (curves_.empty()) return now;
    const double seconds = commands_.playhead();
    const engine::Engine* engine = app.engine();
    for (const model::EnvTarget& target : curves_)
        if (!engine ||
            std::ranges::find(engine->writeHolds(), target) == engine->writeHolds().end())
            now[target.object][target.param] = model::groupParameterAt(
                s, target.object, target.param, seconds, model::mixerValue(s, target));
    return now;
}

}  // namespace supple::gui

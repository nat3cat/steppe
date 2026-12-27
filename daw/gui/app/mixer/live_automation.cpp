// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "mixer/live_automation.h"

#include <algorithm>

#include "supple/engine/realtime.h"
#include "supple/model/env_curve.h"
#include "supple/model/groups.h"

namespace supple::gui {
namespace {

// Whether a curve is drawn there and plays: one of more than a level.
bool drawn(const model::Session& s, model::Id envelope, const model::Envelope& env) {
    return env.active && !model::levelEnvelope(s, envelope) &&
           model::playingEnvelope(s, env.target) == envelope;
}

// Whether a write pass plays the control in place of its curve.
bool held(const engine::Engine* engine, const model::EnvTarget& target) {
    return engine && std::ranges::find(engine->writeHolds(), target) != engine->writeHolds().end();
}

}  // namespace

views::AutomatedControls LiveAutomation::read() {
    const engine::EngineApp& app = commands_.app();
    const model::Session& s = app.head();
    if (s.version != version_ || app.projectGeneration() != generation_) {
        version_ = s.version;
        generation_ = app.projectGeneration();
        curves_.clear();
        for (const auto& e : s.envelopes)
            if (model::mixerEnvelope(e.value->target) && drawn(s, e.id, *e.value))
                curves_.push_back(e.value->target);
    }
    views::AutomatedControls now;
    if (curves_.empty()) return now;
    const double seconds = commands_.playhead();
    const engine::Engine* engine = app.engine();
    for (const model::EnvTarget& target : curves_)
        if (!held(engine, target))
            now[target.object][target.param] = model::groupParameterAt(
                s, target.object, target.param, seconds, model::mixerValue(s, target));
    return now;
}

views::AutomatedControls LiveCurves::read(const std::vector<model::Id>& objects) {
    const engine::EngineApp& app = commands_.app();
    const model::Session& s = app.head();
    const std::uint64_t loads = app.plugins().overridesVersion();
    if (s.version != version_ || app.projectGeneration() != generation_ || loads != loads_ ||
        objects != objects_) {
        version_ = s.version;
        generation_ = app.projectGeneration();
        loads_ = loads;
        objects_ = objects;
        curves_.clear();
        for (const auto& e : s.envelopes) {
            const model::EnvTarget& target = e.value->target;
            if (std::ranges::find(objects, target.object) == objects.end() ||
                model::mixerEnvelope(target) || !model::recordable(s, target) ||
                !drawn(s, e.id, *e.value))
                continue;
            if (const auto scale = scales_(*e.value))
                curves_.push_back({target, views::EnvelopeCurve(s, e.id, *scale)});
        }
    }
    views::AutomatedControls now;
    if (curves_.empty()) return now;
    const double beat = s.timeMap->beatAt(commands_.playhead());
    for (const Curve& c : curves_)
        if (!held(app.engine(), c.target))
            now[c.target.object][c.target.param] = c.curve.valueAt(beat, 0);
    return now;
}

}  // namespace supple::gui

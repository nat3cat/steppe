// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "items/take_curves.h"

#include <functional>

#include "automation/automation_points.h"
#include "items/audio_args.h"
#include "supple/model/audio_warp.h"
#include "supple/model/take_owner.h"
#include "supple/model/versions.h"

namespace supple::engine {
namespace {
using model::Id;

// Sends every position of the take's curves through `moved`, which counts in beats or seconds, as
// they do.
void moveCurves(EngineApp& app, Id take,
                const std::function<double(PointUnit unit, double pos)>& moved,
                bool always = false) {
    const EditHistory& history = app.history();
    if (!always && history.replaying() && !model::lanesAsNow(history.replayed()->minor)) return;
    const model::Session s = app.view();
    for (const auto& e : s.envelopes) {
        if (e.value->target.object != take || e.value->points.empty()) continue;
        const PointUnit unit = pointUnit(s, *e.value);
        app.txn().modify<model::Envelope>(e.id, [&](model::Envelope& env) {
            for (auto& p : env.points) p.pos = moved(unit, p.pos);
        });
    }
}
}  // namespace

void shiftTakeCurves(EngineApp& app, Id take, double from, double to, bool always) {
    const auto map = app.view().timeMap;
    const double beats = map->beatAt(to) - map->beatAt(from);
    moveCurves(
        app, take,
        [&](PointUnit unit, double pos) {
            return pos - (unit == PointUnit::ClipSeconds ? to - from : beats);
        },
        always);
}

void carryTakeCurves(EngineApp& app, const model::Session& before, Id take) {
    const model::Session s = app.view();
    const auto owner = model::takeOwner(s, take);
    if (!owner) return;
    const model::Take &was = *before.takes.find(take), &now = *s.takes.find(take);
    if (was.source && was.source->kind == model::Kind::Midi) {
        if (was.startOffset == now.startOffset && was.playrate == now.playrate) return;
        return moveCurves(app, take, [&](PointUnit, double pos) {
            return (was.startOffset + pos * was.playrate - now.startOffset) / now.playrate;
        });
    }
    if (was.startOffset == now.startOffset && was.stretchMarkers == now.stretchMarkers &&
        model::audioSpeed(was) == model::audioSpeed(now))
        return;
    const double loop = audioSpan(s, *owner, now).loop;
    const model::AudioWarpMap from(was, loop), to(now, loop);
    const auto moved = [&](double seconds) { return to.itemAt(from.sourceAt(seconds)); };
    const auto& map = *s.timeMap;
    const model::Item* item = s.items.find(*owner);
    const auto span = item ? model::itemSpan(s, *item) : model::ItemSpan{};
    moveCurves(app, take, [&](PointUnit unit, double pos) {
        if (unit == PointUnit::ClipSeconds) return moved(pos);
        const double at = map.secondsAt(span.startBeat + pos) - span.startSec;
        return map.beatAt(span.startSec + moved(at)) - span.startBeat;
    });
}

}  // namespace supple::engine

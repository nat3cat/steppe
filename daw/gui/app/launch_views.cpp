// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "launch_views.h"

#include "supple/engine/realtime.h"

namespace supple::gui {

views::LaunchViews launchViews(const std::vector<engine::TrackLaunch>& state) {
    using Plays = engine::TrackLaunch::Plays;
    using Action = engine::LaunchLogEntry::Action;
    views::LaunchViews out;
    for (const auto& t : state) {
        views::LaunchView v;
        v.plays = t.plays == Plays::Clip      ? views::LaunchView::Plays::Clip
                  : t.plays == Plays::Held    ? views::LaunchView::Plays::Held
                  : t.plays == Plays::Stopped ? views::LaunchView::Plays::Stopped
                                              : views::LaunchView::Plays::Arrangement;
        if (t.plays == Plays::Clip || t.plays == Plays::Held) v.clip = t.clip;
        v.position = t.position;
        if (t.queued) {
            const auto& request = t.queued->request;
            v.queued = request.action == Action::Clip ? views::LaunchView::Queued::Clip
                       : request.action == Action::Arrangement
                           ? views::LaunchView::Queued::Arrangement
                           : views::LaunchView::Queued::Stop;
            if (request.action == Action::Clip) v.queuedClip = request.clip;
        }
        out[t.track] = v;
    }
    return out;
}

views::LaunchRefusals launchRefusalViews(const engine::EngineApp::LaunchRefusals& refusals) {
    views::LaunchRefusals out;
    for (const auto& [clip, error] : refusals.clips) out.clips.emplace(clip, error.code);
    for (const auto& [scene, error] : refusals.scenes) out.scenes.emplace(scene, error.code);
    return out;
}

void RefusalWatch::update(const engine::EngineApp& app, views::ArrangeView& view) {
    if (!view.launcherShown()) return;  // asked again when it shows
    const std::uint64_t generation = app.launchRefusalGeneration();
    if (generation == seen_) return;
    seen_ = generation;
    ++asked_;
    view.setLaunchRefusals(launchRefusalViews(source_ ? source_(app) : app.launchRefusals()));
}

}  // namespace supple::gui

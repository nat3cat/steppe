// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/launch_refusals.h"
#include <optional>
#include <utility>
#include "launcher/scene_launch.h"
#include "supple/engine/realtime.h"

namespace supple::engine {
namespace {

// The path of an error is the one the command's caller receives: the bus puts /args before it.
std::optional<Error> clipRefusal(const model::Session& s, const model::Clip& c, model::Id clip,
                                 const Engine* engine) {
    if (const auto* track = s.tracks.find(c.track); track && track->freeze)
        return trackFrozen(c.track, "/args/clip");
    if (!engine) return std::nullopt;
    auto refused = engine->launchRefusal({c.track, LaunchLogEntry::Action::Clip, clip, {}});
    if (refused) refused->path = "/args/clip";
    return refused;
}

}  // namespace

LaunchRefusals launchRefusals(const model::Session& s, const Engine* engine) {
    LaunchRefusals out;
    for (const auto& c : s.clips)
        if (auto refused = clipRefusal(s, *c.value, c.id, engine))
            out.clips.emplace(c.id, std::move(*refused));
    if (!engine) return out;
    // A request's refusal does not depend on the scene it is launched with: it is the clip's.
    const auto selections = sceneLaunches(s, engine->clipsSkipped());
    for (const auto& scene : s.scenes) {
        const auto refuse = [&](Error error) {
            error.path = "/args/scene";
            out.scenes.emplace(scene.id, std::move(error));
        };
        const auto selection = selections.find(scene.id);
        if (selection == selections.end() || selection->second.requests.empty()) {
            refuse(sceneHasNoClip(scene.id));
            continue;
        }
        for (const LaunchRequest& r : selection->second.requests)
            if (const auto refused = out.clips.find(r.clip); refused != out.clips.end()) {
                refuse(refused->second);
                break;
            }
    }
    return out;
}

}  // namespace supple::engine

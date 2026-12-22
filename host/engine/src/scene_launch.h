// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Which clips a scene launches, and why it leaves some out.
#pragma once

#include <map>
#include <string>
#include <vector>

#include "supple/base/result.h"
#include "supple/engine/realtime.h"
#include "supple/model/session.h"

namespace supple::engine {

// The tracks in display order: each master in project order, each track
// followed depth-first by its children.
std::vector<model::Id> tracksInDisplayOrder(const model::Session& s);

// launch.scene's selection: the scene's clips in track display
// order, each track's in the session's order, leaving out frozen tracks'
// clips (track.frozen) and those in `skipped`, whose audio did not fit the
// prepared-audio budget (launch.memory).
struct SceneLaunch {
    struct Left {
        const char* code;  // track.frozen or launch.memory
        model::Id track, clip;
    };
    std::vector<LaunchRequest> requests;
    std::vector<Left> left;
};
// Every scene's selection at once, by scene (a scene with no clip has no
// entry): the one place the choice is made, for launch.scene,
// EngineApp::sceneLaunchRefusal and EngineApp::launchRefusals.
std::map<model::Id, SceneLaunch> sceneLaunches(const model::Session& s,
                                               const std::vector<model::Id>& skipped);
// One scene's selection, from sceneLaunches.
SceneLaunch sceneLaunchRequests(const model::Session& s, model::Id scene,
                                const std::vector<model::Id>& skipped);
// launch.scene's error when its selection is empty.
Error sceneHasNoClip(model::Id scene);
// launch.clip's refusal of a frozen track's clip (and EngineApp::launchRefusal's).
Error trackFrozen(model::Id track, const std::string& path);

}  // namespace supple::engine

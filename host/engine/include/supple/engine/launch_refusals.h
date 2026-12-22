// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Why launching a clip or a scene would be refused now, without launching it: what the launcher
// pane shows on every pad.
#pragma once

#include <map>
#include "supple/base/result.h"
#include "supple/model/session.h"

namespace supple::engine {
class Engine;

// Every clip and scene that would be refused, with the error launch.clip or launch.scene gives.
// A clip: track.frozen (engine or not), launch.memory or launch.clip. A scene: it holds no clip to
// launch (those of frozen tracks and without memory left out), or the first clip of it the engine
// refuses. What depends on the transport (engine.stopped, launch.later, launch.queue) is not
// reported.
struct LaunchRefusals {
    std::map<model::Id, Error> clips, scenes;
};
// `engine`: null while stopped. Linear in the session, plus a plan check for each clip.
LaunchRefusals launchRefusals(const model::Session& s, const Engine* engine);

}  // namespace supple::engine

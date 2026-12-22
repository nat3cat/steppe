// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What a clip can hold, and what an edit that removes clips says.
#pragma once

#include <string>
#include <vector>

#include "supple/base/result.h"
#include "supple/cmd/bus.h"
#include "supple/model/session.h"

namespace supple::engine {
class EngineApp;

// Refuses a take whose audio is warped: the clip player does not warp
// (clip.unsupported).
Status checkClipTakeUnwarped(const model::Session& s, model::Id take, const std::string& path);

// The clip.memory check: the clips' resident audio in `after` must all fit
// beside the arrangement's within the preparation budget (ADR-0097 "Memory").
Status checkClipMemory(EngineApp& app, const model::Session& after, const std::string& path);

// The clip.removed warning naming `clips`, or none when there are none.
void warnClipsRemoved(cmd::Context& ctx, const std::vector<model::Id>& clips,
                      const std::string& path);

}  // namespace supple::engine

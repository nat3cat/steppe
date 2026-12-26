// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What an edit that removes clips says.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "supple/cmd/bus.h"
#include "supple/model/session.h"

namespace supple::engine {

// Refuses a track that holds no clips (clip.track).
Status checkClipTrack(const model::Session& s, model::Id track, const std::string& path);

// Refuses a cell with another clip than `except` in it (clip.occupied).
Status checkCellFree(const model::Session& s, model::Id track, model::Id scene,
                     const std::string& path, std::optional<model::Id> except = std::nullopt);

// The clip.removed warning naming `clips`, or none when there are none.
void warnClipsRemoved(cmd::Context& ctx, const std::vector<model::Id>& clips,
                      const std::string& path);

}  // namespace supple::engine

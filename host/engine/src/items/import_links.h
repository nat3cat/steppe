// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Which of the files that an import finds alike it makes one recording
// (docs/specs/session-model.md#media).
#pragma once

#include <set>
#include <string>
#include <utility>
#include <vector>

#include "supple/model/session.h"

namespace supple::engine {

// For each recording, an item or clip that plays each of its files, of `made` where one does: what
// audio.recording.join takes. `alike` names files by their hashes, two by two
// (MediaImport::ofOneSound). Left alone are files
// - that only one track plays, one at a time, such as the scenes of a drum part;
// - of a recording that is stretched, locked or printed already, since an import doesn't change
//   how what is there sounds, or that an older project left open (model::kRecordingUnknown).
std::vector<std::vector<model::Id>> recordingsToLink(
    const model::Session& s, const std::vector<std::pair<std::string, std::string>>& alike,
    const std::set<model::Id>& made);

}  // namespace supple::engine

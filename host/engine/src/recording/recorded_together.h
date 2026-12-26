// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: which recorded files hold the same moments.
#pragma once

#include <vector>

#include "supple/engine/recording_types.h"

namespace supple::engine::detail {

// Gives the audio files that were recorded together a name in common
// (RecordedTake::recording). Those are files of different tracks that begin at one
// moment and went through the song alike; one that was cut off sooner is among them.
// A file with no company gets none.
void nameRecordings(std::vector<RecordedTake>& takes);

// The longest of the files recorded with `take`: it knows best how the song moved.
const RecordedTake& longestOf(const std::vector<RecordedTake>& takes, const RecordedTake& take);

}  // namespace supple::engine::detail

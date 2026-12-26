// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Where the transport's places (the loop, the punch, the position) are after a change of tempo:
// on their beats, as items and markers are, or at their seconds in a project that counts in those.
#pragma once
#include "supple/model/session.h"

namespace supple::engine::detail {

inline bool keepsBeats(const model::Session& session) {
    return session.project->timebase != model::Timebase::Time;
}

// Where what is at `seconds` under `from` is in `to`.
inline double keptPlace(double seconds, const time::TimeMap& from, const model::Session& to) {
    if (&from == to.timeMap.get() || !keepsBeats(to)) return seconds;
    return to.timeMap->secondsAt(from.beatAt(seconds));
}

}  // namespace supple::engine::detail

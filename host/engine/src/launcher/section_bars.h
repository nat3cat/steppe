// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Sections and the items under them, as the scene commands compare and name them.
#pragma once

#include <string>

#include "supple/model/session.h"
#include "supple/time/timeline.h"

namespace supple::engine {

inline constexpr double kEps = 1e-6;  // beats

inline std::string barLabel(const model::Session& s, double beat) {
    return "bar " + std::to_string(s.timeMap->barBeat(beat).bar);
}

}  // namespace supple::engine

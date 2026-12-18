// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

#include "supple/model/objects.h"

namespace supple::model::detail {

inline constexpr std::size_t kMaxMusicSource = 65536;  // bytes
inline constexpr std::size_t kMaxMusicLanguage = 64;   // bytes
inline constexpr std::size_t kMaxMusicProfile = 32;    // bytes
inline constexpr std::size_t kMaxMusicControls = 64;
inline constexpr std::size_t kMaxMusicTempoPoints = 4096;
inline constexpr std::size_t kMaxMusicControlName = 64;  // bytes
inline constexpr int kMaxMusicInputFrames = 12000000;
inline constexpr std::int64_t kMaxMusicFirstFrame = 9007199254740991;
inline constexpr double kMaxMusicLength = 4096.0;  // quarter beats
inline constexpr int kMusicPartPpq = 960;
inline constexpr std::int64_t kMaxMusicPartTicks = 4096 * std::int64_t{kMusicPartPpq};
inline constexpr std::size_t kMaxMusicPartNotes = 4096;
inline constexpr std::size_t kMaxMusicPartControls = 4096;

// Reports each rule `recipe` breaks, with the member's path inside it
// ("/controls/2/value"). The file's schema and the commit share these rules.
// The code is never run, and its output is never compared with the hash. A part's events
// are read once, in place, and each list reports only its first bad event.
using MusicFault = std::function<void(std::string path, std::string message, std::string hint)>;
void checkMusicRecipe(const MusicRecipe& recipe, const MusicFault& fault);

}  // namespace supple::model::detail

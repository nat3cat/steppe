// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the EngineApp sources split from app.cpp (app*.cpp) share.
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>

#include "recording_files.h"
#include "supple/engine/app.h"

namespace supple::engine {

namespace fs = std::filesystem;

constexpr std::uint64_t kAutosaveIntervalMs = 60'000;
constexpr std::size_t kAutosaveKeep = 5;
constexpr std::uint64_t kRestartGiveUpMs = 30'000;
// Every project file the engine reads (opened, autosaves listed or
// recovered) checks its saved steps with the same rule (ADR-0076).
Status replayableStep(const model::Invocation& step);

}  // namespace supple::engine

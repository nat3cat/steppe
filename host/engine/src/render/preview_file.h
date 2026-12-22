// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <filesystem>
#include <functional>
#include "supple/audio/audio_file.h"
#include "supple/json/json.h"

namespace supple::engine {
// A synchronous or background preview can return a content-addressed file.
// Device auditions stay in memory and never enter this path.
Result<json::Value> writePreviewFile(const std::filesystem::path& directory, json::Value report,
                                     const audio::AudioData& sound, bool mp3,
                                     const std::function<bool()>& cancelled);
}  // namespace supple::engine

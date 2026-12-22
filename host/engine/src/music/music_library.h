// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <supple/music/music.h>
#include <map>
#include "commands/command_helpers.h"

namespace supple::engine::music_code {

struct LibraryScore {
    std::string schema = "supple.music-source/1.0", language{music::kLanguage};
    std::string source, about, hash;
    double length = 4;
    int seed = 1;
    std::map<std::string, double> controls;
    bool material = false, usesPart = false;
    // End of the function prelude in bytes. Zero means no example marker.
    std::size_t functions = 0;
};

// Prefix available to "insert functions" and to song-wide comparisons.
std::size_t functionsEnd(std::string_view source);
Result<LibraryScore> readLibraryScore(const EngineApp& host, const std::string& name);
void registerLibrary(cmd::Registry& registry);

}  // namespace supple::engine::music_code

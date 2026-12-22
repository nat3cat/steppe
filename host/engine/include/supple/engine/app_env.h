// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string_view>
#include "supple/engine/app_options.h"
#include "supple/json/json.h"

namespace supple::engine {
// What EngineApp lends the services it is made of. Each outlives them.
struct AppEnv {
    const AppOptions& options;
    // Tests can fix both.
    std::function<std::uint64_t()> clockMs;    // the time of day, for what is saved
    std::function<std::uint64_t()> serviceMs;  // steady, for deadlines
    // Has the model thread run EngineApp::tick() soon. Any thread but the audio thread.
    std::function<void()> wake;
    std::function<void(std::string_view topic, json::Value payload)> emit;
};

// Something outside the engine that opens the media of an unsaved project by path on a thread of
// its own (the GUI's waveform worker). A first save calls it, on the model thread, after the
// project points at the copies under `to` and before the files under `from` are removed: it lets go
// of every file there (Windows cannot remove an open file) and returns what the save calls when it
// is done with them. The save holds the list of readers meanwhile, so a reader must not add one.
using ScratchReader = std::function<std::function<void()>(const std::filesystem::path& from,
                                                          const std::filesystem::path& to)>;
}  // namespace supple::engine

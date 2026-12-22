// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstdint>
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
}  // namespace supple::engine

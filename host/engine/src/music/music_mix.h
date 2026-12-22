// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include "music/music_automation.h"

namespace supple::engine::music_code {
// Captured on the owner thread. No reference back to the live session.
struct Mix {
    std::vector<host::PluginInfo> catalogue;
    host::HostIdentity identity;
    LoadOverrides overrides;
    OfflineSettings settings;
    using Clock = std::vector<std::pair<std::int64_t, double>>;
    std::shared_ptr<Clock> clock;
    double position = 0, length = 0;
};
Status prepareMix(EngineApp& app, Request& work);
Result<audio::AudioData> mixPreview(Request& work, const music::Program& program,
                                    json::Value& report, const std::function<bool()>& cancelled);
}  // namespace supple::engine::music_code

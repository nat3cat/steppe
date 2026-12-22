// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Offline renders away from the model thread.
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "supple/base/result.h"
#include "supple/engine/offline.h"

namespace supple::engine {
class EngineApp;

// What such a render needs of the app, copied on the model thread.
struct RenderHost {
    std::vector<host::PluginInfo> catalogue;
    host::HostIdentity identity;
    LoadOverrides overrides;
    std::shared_ptr<const rack::Catalog> modules;
    std::filesystem::path projectDir;

    static Result<RenderHost> of(EngineApp& app);
    // renderSnapshot(), with the modules and the media of this project.
    Result<OfflineResult> render(const model::Session& session, OfflineSettings settings) const;
};

// Renders with plug-in instances of its own, after checkRenderRange().
Result<OfflineResult> renderSnapshot(const model::Session& session, OfflineSettings settings,
                                     const std::vector<host::PluginInfo>& catalogue,
                                     const host::HostIdentity& identity,
                                     const LoadOverrides& overrides);
// Whether the range is one the engine can hold; `sampleRate` is the file's,
// by default the project's render rate.
Status checkRenderRange(const model::Session& session, const OfflineSettings& settings,
                        std::optional<std::int64_t> sampleRate = {});

// The project and branch a job was started for. checkRenderTarget() tells
// whether they are still the current ones: "render.stale_target".
struct RenderTarget {
    std::uint64_t generation;
    std::string branch;
};
RenderTarget renderTarget(const EngineApp& app);
Status checkRenderTarget(const EngineApp& app, const RenderTarget& target);

}  // namespace supple::engine

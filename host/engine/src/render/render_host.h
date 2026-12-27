// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Offline renders away from the model thread.
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "supple/base/result.h"
#include "supple/engine/offline.h"

namespace supple::engine {
class EngineApp;
class NewMedia;

// What a render on another thread needs of the app, copied on the model thread.
struct RenderHost {
    std::vector<host::PluginInfo> catalogue;
    host::HostIdentity identity;
    LoadOverrides overrides;
    std::shared_ptr<const rack::Catalog> modules;
    std::filesystem::path projectDir;
    // What the renders of one job have in common, one after the other.
    std::shared_ptr<MediaCache> media;

    // `plugins`: whether there are any in what it will render. The first look at the
    // catalogue is a scan, which a render without them doesn't wait for.
    static Result<RenderHost> of(EngineApp& app, bool plugins);
    // renderSnapshot(), with the modules and the media of this project.
    Result<OfflineResult> render(const model::Session& session, OfflineSettings settings) const;
    // The same into a new file of the project's, whatever its length.
    Result<OfflineResult> render(const model::Session& session, OfflineSettings settings,
                                 NewMedia& to, const std::string& name) const;
};

// The first of a render's warnings that is about one of `ids`, or about nothing
// it names: an object's warning starts with its id.
std::optional<std::string> warningAbout(const std::vector<std::string>& warnings,
                                        const std::set<model::Id>& ids);
// The first that something is not in the render as it should be. That a file is missing
// which only has a say in how others are stretched is not one: they play that way too.
std::optional<std::string> warningOfLack(const std::vector<std::string>& warnings);

// Renders with plug-in instances of its own, after checkRenderRange().
Result<OfflineResult> renderSnapshot(const model::Session& session, OfflineSettings settings,
                                     const std::vector<host::PluginInfo>& catalogue,
                                     const host::HostIdentity& identity,
                                     const LoadOverrides& overrides);
// The longest render that is held, and the longest that goes to a sink.
inline constexpr std::int64_t kHeldFrames = (std::int64_t{1} << 28) - 8192;
inline constexpr std::int64_t kFileFrames = model::kMaxMediaFrames - 8192;
// Whether the range lasts no more than `atMost` frames; `sampleRate` is the
// file's, by default the project's render rate.
Status checkRenderRange(const model::Session& session, const OfflineSettings& settings,
                        std::optional<std::int64_t> sampleRate = {},
                        std::int64_t atMost = kHeldFrames);

// The project and branch a job was started for. checkRenderTarget() tells
// whether they are still the current ones: "render.stale_target".
struct RenderTarget {
    std::uint64_t generation;
    std::string branch;
    std::shared_ptr<const model::Session> began;  // held: its IDs are what the work goes by
};
RenderTarget renderTarget(const EngineApp& app);
Status checkRenderTarget(const EngineApp& app, const RenderTarget& target);

}  // namespace supple::engine

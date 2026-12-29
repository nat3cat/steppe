// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "render/render_settings.h"
#include "supple/schema/schema.h"

namespace supple::engine {

enum class RenderAnalyze { Summary, Full };

// What a call names beside the render settings, and short forms that set one of
// them (format, bit_depth, secondary, mode, tap, target).
struct RenderSelectors {
    std::optional<std::string> master, branch, branchName, name;
    std::optional<std::int64_t> version;
    std::optional<rs::Source> operation;
    std::optional<std::vector<std::string>> regions, tracks;
    std::optional<rs::Format> format;
    std::optional<std::int64_t> bitDepth;
    std::optional<json::Value> secondary;
    std::optional<rs::StemMode> mode;
    std::optional<rs::StemTap> tap;
    std::optional<double> target;
    std::optional<RenderAnalyze> analyze;
    std::optional<json::Value> performance;  // render.md
    bool job = false;
    bool asHeard = false;
    bool includeAudio = false;
    bool preview = false;
};
struct RenderArgs {
    RenderSelectors sel;
    rs::Settings settings;
};

// The selectors and every render setting in one flat object (render.md).
schema::Schema<RenderArgs> renderArgsSchema();

// "render.args": an argument that does not apply.
Error renderArgsError(std::string message, std::string path, std::string hint);

// The session a call renders: a branch's head, a version, or what is open.
Result<model::Session> sessionToRender(EngineApp& app, const std::optional<std::string>& branch,
                                       std::optional<std::int64_t> version = std::nullopt);

struct ResolvedSettings {
    rs::Settings effective;  // every member filled in
    RenderOrigins from;      // the layer each one comes from
    std::optional<rs::Settings> userDefault;
};
Result<ResolvedSettings> resolveRenderArgs(EngineApp& app, const model::Session& s,
                                           const RenderArgs& a);
// The contradictions render.md lists, for one operation.
Status checkRenderSettings(const rs::Settings& settings, rs::Source operation,
                           const RenderOrigins& from);

}  // namespace supple::engine

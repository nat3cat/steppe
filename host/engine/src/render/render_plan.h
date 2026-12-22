// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What a render writes, decided before anything renders: the files with their
// names and formats, the range of each, and what is left out.
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "render/render_args.h"
#include "render/render_chain.h"
#include "render/render_performance.h"
#include "supple/audio/audio_file.h"
#include "supple/engine/offline.h"

namespace supple::engine {

struct RenderFile {
    std::filesystem::path path;
    RenderEncoding encoding;
};

// One pass over the session, written as one file per output.
struct RenderTask {
    model::Session session;
    std::shared_ptr<const model::Session> pin;
    OfflineSettings settings;
    std::vector<RenderFile> outputs;
    std::string label;
    std::optional<model::Id> track, region;
    int channels = 2;
    bool exists = false;   // a destination was there when planned
    audio::FileTags tags;  // metadata text with the file's tokens expanded

    // Timeline seconds a second of the file plays, a playrate envelope aside.
    double playrate() const {
        return settings.applyMasterPlayrate ? session.project->playrate.rate : 1.0;
    }
};

struct RenderPlan {
    rs::Source operation = rs::Source::Mix;
    rs::Settings settings;  // effective, complete
    std::string branch;
    std::uint64_t version = 0;
    std::vector<RenderTask> tasks;
    json::Value skipped = json::Value::array();
    // Stems that share the master's gain (normalize.scope master): the master
    // mix over their range, measured first.
    std::optional<RenderTask> masterGain;
    std::optional<RenderAnalyze> analyze;
    std::vector<std::uint8_t> cover;
    std::string coverMime;
    std::optional<RenderPerformance> performance;  // render.md
};

// What a plan is made from. A caller may change its copy of the session and the
// settings first (render.audition: a temporary solo, its own range).
struct RenderInput {
    model::Session session;
    std::string branch;  // named in the result
    rs::Source operation = rs::Source::Mix;
    rs::Settings settings;  // effective, complete
    RenderSelectors sel;
    std::optional<RenderPerformance> performance;
};

// What `command` (render.mix, .stems, .regions or .dry-run) and its arguments
// ask for: each of version, session, settings and performance is read once.
Result<RenderInput> renderInput(EngineApp& app, std::string_view command, const RenderArgs& args);

// Dry: nothing will be rendered, so large inputs (the cover) are only checked.
Result<RenderPlan> planRender(EngineApp& app, const RenderInput& input, bool dry = false);

// {path, format, bit_depth?, sample_rate} of one output.
json::Value outputJson(const RenderFile& file);
// render.dry-run's list: every file, and every one left out.
json::Value plannedFiles(const RenderPlan& plan);

}  // namespace supple::engine

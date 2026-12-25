// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Renders a plan: render.md's chain for every task, then its files, and the
// job that does so in the background.
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "app/background_job.h"
#include "project/media_import.h"
#include "render/render_host.h"
#include "render/render_plan.h"
#include "supple/cmd/bus.h"

namespace supple::engine {

// What a run has written so far. A job that stops early keeps its files and
// lists them in its result: the entries of the tasks it finished, as a finished
// job lists them, and the paths an unfinished task had already written.
struct RenderWritten {
    json::Value files = json::Value::array();
    json::Value unfinished = json::Value::array();
    std::optional<json::Value> result() const;
};

// Where a plan renders and what comes of it beside the files.
struct RenderRun {
    EngineApp& app;
    RenderHost host;
    JobRun job = {};
    RenderWritten written = {};
    std::map<std::string, json::Value> meters = {};  // each FX's, of the last mix
    // Gets the files of a plan that adds them to the project.
    std::shared_ptr<MediaImport> imports = {};
};

// Whether something in the plan has a plug-in (RenderHost::of).
bool rendersPlugins(const RenderPlan& plan);

struct RenderedAudio {
    RenderSound sound;
    std::uint32_t outputLatency = 0;
    std::vector<std::string> warnings;
    std::map<std::string, json::Value> meters;
};
// The task's range and tail as audio at the chain's rate: a seamless loop
// folded, mono when the task is. The task is the `index`th of `count` renders.
Result<RenderedAudio> renderTask(const RenderRun& run, const RenderPlan& plan,
                                 const RenderTask& task, std::size_t index = 0,
                                 std::size_t count = 1);

// Every task: {files, skipped?}.
Result<json::Value> runRender(RenderRun& run, const RenderPlan& plan);

// Renders while the caller waits. The files then join the project where the
// settings say so, and a mix leaves its meters for fx.meters.
Result<json::Value> renderNow(cmd::Context& ctx, const RenderPlan& plan);

// Several plans as one job, one after another.
struct RenderJob {
    std::vector<RenderPlan> plans;
    // The job's result, from runRender's of each plan (worker).
    std::function<json::Value(const std::vector<json::Value>&)> result;
    // Called on the model thread with how many plans finished, once all did or one
    // could not; not when the project or branch is another by then.
    std::function<void(std::size_t)> finished = {};
};
Result<std::string> startRenderJob(cmd::Context& ctx, RenderJob job);

// Final publication, on the model thread. A stale job fails with
// render.stale_target, keeps its files in the result and publishes nothing.
void completeRenderJob(EngineApp& app, cmd::Dispatcher& dispatcher, cmd::JobManager& jobs,
                       std::string id, RenderTarget target, json::Value result,
                       std::function<void()> publish);

}  // namespace supple::engine

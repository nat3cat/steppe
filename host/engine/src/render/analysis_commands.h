// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <filesystem>
#include <memory>

#include "app/background_job.h"
#include "supple/analysis/analysis.h"
#include "supple/base/frames.h"
#include "supple/cmd/bus.h"

namespace supple::engine {
// A file's sound for a job, whose cancelling ends the reading of it.
Result<std::unique_ptr<FrameSource>> openSound(const std::filesystem::path& file,
                                               const JobRun& job);
Result<json::Value> analyzeAudio(FrameSource& sound, analysis::Detail detail);
// {notable, ltas_rms_db, summary}: how the second differs from the first.
Result<json::Value> compareAudio(FrameSource& reference, FrameSource& test);
void registerEngineAnalysisCommands(cmd::Registry& registry);
}  // namespace supple::engine

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include "supple/analysis/analysis.h"
#include "supple/audio/audio_file.h"
#include "supple/cmd/bus.h"

namespace supple::engine {
Result<json::Value> analyzeAudio(const audio::AudioData& data, analysis::Detail detail);
// {notable, ltas_rms_db, summary}: how the second differs from the first.
Result<json::Value> compareAudio(audio::AudioData reference, audio::AudioData test);
void registerEngineAnalysisCommands(cmd::Registry& registry);
}  // namespace supple::engine

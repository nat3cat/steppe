// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <supple/model/objects.h>
#include <string_view>

namespace supple::engine {
class EngineApp;

// Only instruments generated from music code carry an independent score.
bool isMusicInstrument(const model::PluginRef& plugin);
// Compare the actual settings, including a live player's knobs. This stays
// on the model thread and never reads a score or decodes a recording.
bool sameInstrument(EngineApp& app, model::Id fx, std::string_view hash);
}  // namespace supple::engine

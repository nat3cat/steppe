// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <supple/model/objects.h>
#include <cstddef>
#include <string_view>

namespace supple::model {
struct Session;
}

namespace supple::engine {
class EngineApp;

// Only instruments generated from music code carry an independent score.
bool isMusicInstrument(const model::PluginRef& plugin);
// Compare the actual settings, including a live player's knobs. This stays
// on the model thread and never reads a score or decodes a recording.
bool sameInstrument(EngineApp& app, model::Id fx, std::string_view hash);
namespace music_code {
// The piano roll needs a count on each edit, with no serialization of
// the scores it would update. An unavailable part has no current reading.
struct PartReaders {
    std::size_t total = 0, changed = 0;
    bool available = false;
};
PartReaders readers(const model::Session& song, model::Id item);
// Count other scores using an interval from this audio item, including drawings.
// The arrange menu only needs the count. No file access or score evaluation.
std::size_t recordingReaders(const model::Session& song, model::Id item);
}  // namespace music_code
}  // namespace supple::engine

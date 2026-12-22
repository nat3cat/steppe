// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include "supple/cmd/bus.h"
#include "supple/model/session.h"

namespace supple::engine {
class EngineApp;
namespace detail {
struct MidiPreviewArgs {
    std::string item;
    std::vector<std::int64_t> notes;
    std::optional<std::string> word, fx;
    bool keepOthers = false, preview = true, job = false, play = false;
    std::optional<bool> includeAudio;
    std::optional<int> pass;
    std::optional<double> from, to;
    double tail = .6;
};

struct MidiSelection {
    model::Id item, take, track;
    midi::Sequence sequence;
    std::size_t changed = 0;
    double origin = 0, period = 0;  // midi.notes beat zero on pass zero, and the increment per pass
};

// Use the edit's interpreter and check the entire roll for collisions
// before isolating the selected notes for playback.
Result<MidiSelection> midiSelection(EngineApp& app, const model::Session& session,
                                    const MidiPreviewArgs& args);
void registerMidiPreview(cmd::Registry& registry);
}  // namespace detail
}  // namespace supple::engine

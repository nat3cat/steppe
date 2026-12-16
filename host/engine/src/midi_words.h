// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include "midi_turns.h"

namespace supple::engine::detail {

struct TurnSetting {
    midi::Knob knob;
    double amount = 0;
};

// A word names a set of offsets, never a persistent setting on the note.
// Knobs outside the vocabulary belong to the player and stay untouched.
struct NoteWords {
    model::Id fx;
    std::string instrument;
    std::set<midi::Knob> knobs;
    std::map<std::string, std::vector<TurnSetting>> words;

    json::Value describe() const;
    Result<std::vector<TurnSetting>> spell(const std::string& word, bool keepOthers) const;
};

Result<NoteWords> noteWords(EngineApp& app, const model::Session& s,
                            std::span<const TurnPlayer> players, std::string_view fx);
}  // namespace supple::engine::detail

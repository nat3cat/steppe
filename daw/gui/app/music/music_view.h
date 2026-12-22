// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the music editor's page says about the draft (docs/specs/gui-editors.md#music-code): which
// parts show, what its buttons do and the status line. It is worked out from
// the draft, the song and the last check, without a widget, so every state a
// draft can be in has a test that needs no window.
#pragma once

#include <supple/engine/music_results.h>
#include <bitset>
#include <cstdint>
#include <optional>
#include <string>
#include "music/music_draft.h"

namespace supple::gui {
namespace music_results = engine::music_results;
}
namespace supple::gui::music_view {

struct Facts {
    const music_draft::Draft& draft;
    const model::Session& song;
    const music_results::Check& check;  // the last check to finish
    bool checked = false;               // it is of the draft exactly as it stands
    // It is of the same code. A control, a setting or the song may differ, so
    // its notes and keys still fit what is on screen while the next one runs.
    bool sameCode = false;
    bool everChecked = false;  // this draft has had a check
    bool conflict = false;     // the draft's target changed or went
    bool busy = false;         // a write owns the draft
    bool playing = false, inside = false, mix = false, cover = false;
    std::string voice = {};         // the named instrument chosen
    std::string lane = {};          // the lane a drawing is for, by name
    std::string voiceProgram = {};  // an instrument file's code as it was opened
    std::optional<music_draft::RackNotes> rackNotes = {};
    std::string status = {}, alert = {};
};

struct Action {
    std::string text, hint = {};
    bool enabled = false;
};

struct View {
    bool ready = false;  // the draft can be changed and sent
    // One of these describes the score, or none before its first check.
    bool gesture = false, analysis = false, audio = false, midi = false;
    bool revising = false;  // the draft came from a player and goes back to it
    bool onlyKeys = false;  // an instrument with no phrase
    bool edited = false;    // the take has piano-roll edits to keep or leave
    // An untouched instrument file: Add phrase stands in for Create item.
    bool offerPhrase = false;
    bool instrument = false;  // the playable voice and its keys belong on the page
    // The lane has a curve in this span, which a drawing covers when asked.
    bool covers = false;
    bool neighbor = false;  // the span runs into another drawing

    std::string title, mark, place;
    Action target, preview, write, voice, live;
    bool voiceTooLarge = false;
    std::string edits, drawing, voiceTitle;
    // The keys the voice answers, once a check has told.
    std::optional<std::bitset<128>> keys;
    std::string status;
};

View describe(const Facts& facts);
// A checked instrument with no phrase: Preview plays a key.
bool onlyKeys(const Facts& facts);

// The score in one line: what it holds, and how long it lasts or how far its
// automation moves.
std::string summary(const music_results::Check& check);
// How much of the largest render the score takes, in percent.
double budgetPercent(const music_results::Check& check);

}  // namespace supple::gui::music_view

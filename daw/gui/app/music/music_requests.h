// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The engine command behind each of the music editor's actions
// (docs/specs/gui-editors.md#music-code), worked out from the draft, its last check and the choices
// on the page. Nothing here touches a widget or starts a job.
#pragma once

#include <supple/engine/music_results.h>
#include <supple/json/value.h>
#include <functional>
#include <optional>
#include <string>
#include "music/music_draft.h"

namespace supple::gui {
namespace music_results = engine::music_results;
}
namespace supple::gui::music_requests {

enum class Action {
    Check,
    Preview,
    Write,     // a take, an item or a drawing
    Library,   // the voice, saved for any project
    Keyboard,  // the voice on a new instrument track
    Phrase,    // the same, with the score's notes
    OpenFile,
    SaveFile,
    OpenFx,
    Revise,  // the voice, back on the player it was opened from
    Rack     // the voice as a rack's Plugin module
};
// Whether the action changes the song or a file. A later edit never cancels it.
bool publishes(Action action);

// An instrument being opened beside the current draft.
struct Opening {
    std::optional<music_draft::Instrument> target;  // absent for a file, which has no player
    std::uint64_t project = 0;
    std::string branch;
    // What the target is called when it has been read: noteIds().
    std::function<std::optional<model::Id>(model::Id)> now{};
};

struct Request {
    Action action = Action::Check;
    // One strike: a written event, or a test key. Neither plays the score.
    int event = 0;
    int key = -1;
    double velocity = 1;
    // Listen at one stage of that strike, or with one of its inputs muted.
    std::string tap = {}, without = {};
    bool followStrike = false, tuning = false;
    int eventLine = 0;
    std::string path = {};
    std::optional<model::Id> rack = {};  // Action::Rack: the rack it joins
    bool locate = false;                 // Action::OpenFile: the draft's own file, moved
    std::optional<Opening> opening = {};
    std::optional<std::string> noteWord = {};  // absent means as written, empty means plain
    std::string stage = {}, operation = {};    // original stage ID and proposed operation
    bool compareWord = false;  // commit the trial to the picker only after playback starts
    json::Value levels = {};   // sparse harmonic changes on the written stage
};

// What a command reads besides the request.
struct Page {
    const music_draft::Draft& draft;
    const model::Session& song;
    // The check of exactly this draft, or null when it has changed since.
    const music_results::Check* check = nullptr;
    // The named voice and how its test key is played.
    std::string voice = {}, word = {};
    double holdSeconds = .35;
    std::optional<double> pressure = {};  // when the voice reads it, 0 to 1
    std::optional<music_draft::RackNotes> rackNotes = {};
    bool loop = false, mix = false, cover = false;
    std::optional<double> playhead = {};  // the song beat a check reports the score at
};

struct Command {
    std::string name;
    json::Value args;
    std::string status = {};  // while it runs; empty leaves the status line alone
};
// Every field of the page a command sends must have passed fieldError first.
Command command(const Page& page, const Request& request);
// music.trace for the strike. The caller adds what part of it to measure.
Command trace(const Page& page, const Request& strike);

// A seed or length that cannot be sent as typed, in the words of the score
// summary, the inspector and the status line.
struct FieldError {
    const char *summary, *inspector, *status;
};
const FieldError* fieldError(const music_draft::Draft& draft);

}  // namespace supple::gui::music_requests

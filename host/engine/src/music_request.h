// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <supple/music/trace.h>
#include "music_patch.h"
#include "music_publish.h"

namespace supple::engine::music_code {
enum class Operation { Check, Trace, Preview, Write, Instrument, Automate };
struct StageSwap {
    std::string stage, op;
    std::optional<std::vector<music::HarmonicLevel>> levels;
};
struct ScoreArgs {
    std::optional<std::string> source, name, track, item, input, library, libraryHash;
    std::optional<std::string> env, automation, expectHash, edits, expectMidiHash;
    std::optional<std::string> part, expectPartHash, expectInputHash;
    bool refreshInput = false;  // music.revise resolves this from the guarded recipe
    std::optional<std::string> voiceFile, voiceHash, path, fx, fxHash;
    std::optional<std::vector<Replacement>> patch;
    std::optional<std::vector<std::string>> codeLanes;
    bool cover = false, mix = false, includeSource = false;
    std::optional<double> position, length, at;
    std::optional<int> bar, seed, event, key;
    std::optional<double> hold, velocity, pressure;
    std::optional<std::string> tap, without;
    std::optional<StageSwap> swap;
    music::Strike strike() const;  // after validating event or key
    bool detail = false, connections = false;
    int first = 1, limit = 16, bins = 0;
    double seconds = 0, windowSeconds = 0;
    bool outline = false, newTrack = false, recall = false;
    std::optional<std::map<std::string, double>> controls;
    bool job = false, preview = true, play = false, loop = false, copyNotes = false;
    std::optional<std::string> instrument, word;
    std::string target = "source";
    std::optional<bool> includeAudio;
};

schema::Schema<Replacement> replacementSchema();
Result<Id> musicItem(const model::Session& s, const std::string& text);

// Resolve on the model thread. Compilation, including loading a recording
// and reading a performance, uses only this immutable view.
Result<Request> request(EngineApp& host, ScoreArgs args, Operation op);
Result<music::Program> compileScore(Request& work, const ScoreArgs& args, Operation op,
                                    const std::function<bool()>& cancelled,
                                    music::StageEdit* stageEdit = nullptr);
json::Value droppedControls(const Request& work, const music::Score& score);
void registerRevise(cmd::Registry& registry, const std::shared_ptr<InputCache>& inputs);
}  // namespace supple::engine::music_code

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <supple/music/trace.h>
#include <variant>
#include "music_patch.h"
#include "music_publish.h"

namespace supple::engine::music_code {
enum class Operation { Check, Trace, Preview, Write, Instrument, Automate };
struct StageSwap {
    std::string stage, op;
    std::optional<std::vector<music::HarmonicLevel>> levels;
};

// Arguments as the six score commands decode them: flat JSON members, in
// groups shared by the commands they apply to. A command's struct holds
// only its own members, so its schema and reference list nothing else.
struct CodeArgs {
    std::optional<std::string> source, library, libraryHash, expectHash;
    std::optional<std::vector<Replacement>> patch;
    std::optional<std::string> part, expectPartHash, expectInputHash, input;
    std::optional<double> position, length;
    std::optional<int> bar, seed;
    std::optional<std::map<std::string, double>> controls;
    bool recall = false, job = false;
};
struct VoiceArgs {
    std::optional<std::string> fx, fxHash, voiceFile, voiceHash;
};
struct MidiArgs {
    std::optional<std::string> edits, expectMidiHash;
    std::optional<std::vector<std::string>> codeLanes;
};
struct LaneArgs {
    std::optional<std::string> env, automation;
    bool cover = false;
};
struct ItemArgs {
    std::optional<std::string> item;
};
struct TrackArgs {
    std::optional<std::string> track;
    bool newTrack = false;
};
// music.check, music.preview and music.write (ADR-0154). Absent is
// interactive, except that a write to an item keeps its take's saved profile.
struct ProfileArgs {
    std::optional<music::Profile> profile;
};
struct StrikeArgs {
    std::optional<int> event, key;
    std::optional<std::string> instrument, word;
    std::optional<double> velocity, pressure, hold;
};

struct CheckArgs : CodeArgs, VoiceArgs, MidiArgs, ItemArgs, LaneArgs, ProfileArgs {
    static constexpr auto kOperation = Operation::Check;
    bool includeSource = false, outline = false;
    std::optional<double> at;
};
struct TraceArgs : CodeArgs, VoiceArgs, ItemArgs, StrikeArgs {
    static constexpr auto kOperation = Operation::Trace;
    int bins = 0, first = 1, limit = 16;
    double seconds = 0, windowSeconds = 0;
    bool detail = false, connections = false;
};
struct PreviewArgs : CodeArgs,
                     VoiceArgs,
                     MidiArgs,
                     ItemArgs,
                     LaneArgs,
                     TrackArgs,
                     StrikeArgs,
                     ProfileArgs {
    static constexpr auto kOperation = Operation::Preview;
    bool mix = false, preview = true, loop = false, play = false;
    std::optional<std::string> tap, without;
    std::optional<StageSwap> swap;
    std::optional<bool> includeAudio;
};
struct WriteArgs : CodeArgs, VoiceArgs, MidiArgs, ItemArgs, TrackArgs, ProfileArgs {
    static constexpr auto kOperation = Operation::Write;
    std::optional<std::string> name;
    // A rack's Notes module (mo_N), or a rack (rk_N) with one Notes module,
    // that plays the written notes. See music-rack-destination.md.
    std::optional<std::string> rack;
};
struct InstrumentArgs : CodeArgs, VoiceArgs, ItemArgs {
    static constexpr auto kOperation = Operation::Instrument;
    std::optional<std::string> instrument, path;
    std::optional<std::string> rack;  // target rack: the rack that receives a plugin module
    std::string target = "source";
    bool copyNotes = false;
};
struct AutomateArgs : CodeArgs, LaneArgs {
    static constexpr auto kOperation = Operation::Automate;
    std::optional<std::string> name;
};

// The either/or choices of a validated request, one value each.
struct InlineCode {
    std::string text;
};
struct LibraryCode {
    std::string name;
    std::optional<std::string> hash;
};
using Code = std::variant<std::monostate, InlineCode, LibraryCode>;

struct FxVoice {
    std::string fx;
    std::optional<std::string> hash;
};
struct FileVoice {
    std::string path;
    std::optional<std::string> hash;
};
using Voice = std::variant<std::monostate, FxVoice, FileVoice>;

struct ItemTarget {  // another take on a music item
    std::string item;
};
struct TrackTarget {  // a new item on an existing channel
    std::string track;
};
struct NewTrackTarget {};
struct RackTarget {         // notes for a rack's Notes module
    std::string rack;       // rk_N or mo_N
    bool newTrack = false;  // always a new channel routed into the module
};
struct LaneTarget {  // a new drawing on an envelope
    std::string env;
};
struct DrawingTarget {  // regenerate an automation item
    std::string automation;
};
using Destination = std::variant<std::monostate, ItemTarget, TrackTarget, NewTrackTarget,
                                 LaneTarget, DrawingTarget, RackTarget>;

struct EventStrike {
    int event;                        // 1-based, from music.check
    std::optional<std::string> word;  // empty removes the written word
};
using Strike = std::variant<EventStrike, music::KeyPress>;

struct Tap {
    std::string stage;
};
struct Without {
    std::string address;
};
using Listen = std::variant<std::monostate, Tap, Without, StageSwap>;

// A score request whose combinations have been checked. Code may revise a
// voice (fx or voice_file) or an item's saved recipe, so code, voice and
// destination are independent choices.
struct ScoreSpec {
    Code code;
    Voice voice;
    Destination destination;
    std::optional<Strike> strike;
    Listen listen;
    bool mix = false, cover = false;
    std::optional<std::vector<Replacement>> patch;
    std::optional<std::string> expectHash, name;
    std::optional<std::string> part, expectPartHash, input, expectInputHash;
    bool refreshInput = false;  // music.revise resolves this from the guarded recipe
    std::optional<std::string> edits, expectMidiHash;
    std::optional<std::vector<std::string>> codeLanes;
    std::optional<double> position, length, at;
    std::optional<int> bar, seed;
    std::optional<std::map<std::string, double>> controls;
    bool recall = false;
    bool play = false;  // music.preview on the running device
    bool job = false;   // a background job, which a larger profile needs
    // Background or Extended only for a job: a check, a dry preview or an
    // audio or MIDI write (ADR-0154). It changes which scores are accepted,
    // never their sound. A write records it in the recipe. `profileGiven` is
    // whether the caller named one; otherwise a write or revision of an item
    // keeps the saved profile (Request::profile has the one that applies).
    // Drawings, traces and instruments keep Interactive.
    music::Profile profile = music::Profile::Interactive;
    bool profileGiven = false;

    bool drawing() const {
        return std::holds_alternative<LaneTarget>(destination) ||
               std::holds_alternative<DrawingTarget>(destination);
    }
    const ItemTarget* item() const { return std::get_if<ItemTarget>(&destination); }
    const DrawingTarget* automation() const { return std::get_if<DrawingTarget>(&destination); }
    const RackTarget* rack() const { return std::get_if<RackTarget>(&destination); }
    const EventStrike* event() const {
        return strike ? std::get_if<EventStrike>(&*strike) : nullptr;
    }
    const music::KeyPress* key() const {
        return strike ? std::get_if<music::KeyPress>(&*strike) : nullptr;
    }
    music::Strike traced() const;  // the strike as music::trace takes it
};

Result<ScoreSpec> validate(const CheckArgs& args);
Result<ScoreSpec> validate(const TraceArgs& args);
Result<ScoreSpec> validate(const PreviewArgs& args);
Result<ScoreSpec> validate(const WriteArgs& args);
Result<ScoreSpec> validate(const InstrumentArgs& args);
Result<ScoreSpec> validate(const AutomateArgs& args);

schema::Schema<Replacement> replacementSchema();
Result<Id> musicItem(const model::Session& s, const std::string& text);

// Resolve on the model thread. Compilation, including loading a recording
// and reading a performance, uses only this immutable view.
Result<Request> request(EngineApp& host, const ScoreSpec& spec, Operation op);
// With a larger profile and `refusal`, the accepted score is evaluated
// again under Interactive, and `refusal` gets the error a write's limits
// give it, if any. Otherwise `refusal` is left as it was.
Result<music::Program> compileScore(Request& work, const ScoreSpec& spec, Operation op,
                                    const std::function<bool()>& cancelled,
                                    music::StageEdit* stageEdit = nullptr,
                                    std::optional<Error>* refusal = nullptr);
json::Value droppedControls(const Request& work, const music::Score& score);
void registerRevise(cmd::Registry& registry, const std::shared_ptr<InputCache>& inputs);
}  // namespace supple::engine::music_code

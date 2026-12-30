// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
// Types and helpers the core command files share (commands.cpp and the
// per-namespace *_commands.cpp files split from it).
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "commands/command_validation.h"
#include "supple/engine/app.h"
#include "supple/model/automation_move.h"
#include "supple/model/session_edits.h"
#include "supple/notation/notation.h"

namespace supple::dsp_commands {
struct Host;  // supple/commands/dsp.h
}

namespace supple::engine {
struct EnvDomain;  // automation/env_domain.h

std::vector<schema::Warning> removeRacksOn(model::EditTxn& t, const model::Session& s,
                                           model::Id track);
schema::Schema<SyncReport> syncStatusSchema();

using cmd::Command;
using cmd::Context;
using cmd::Kind;
using cmd::NoArgs;
using model::Id;
namespace fs = std::filesystem;

inline json::Value j(std::string_view text) { return json::parse(text).value(); }

inline EngineApp& app(Context& ctx) { return ctx.service<EngineApp>(); }

// Runs a command inside this one, in the same undo step; `at` goes before the
// paths of its errors.
inline Result<json::Value> invokeCommand(const char* name, json::Value args, Context& ctx,
                                         const std::string& at = {}) {
    auto r = ctx.service<const cmd::Registry>().find(name)->invoke(args, ctx);
    if (r || at.empty()) return r;
    Error error = std::move(r).error();
    error.path.insert(0, at);
    return error;
}

inline std::vector<std::string> idStrings(const std::vector<Id>& ids) {
    std::vector<std::string> out;
    for (const Id id : ids) out.push_back(id.str());
    return out;
}

// mixesDry (plugin_layout.h) of an effect. One that can't be asked is taken to: its wet level is
// then set for when it can.
bool mixesDry(EngineApp& app, Id id, const model::FxInstance& fx);

schema::Schema<std::string> idArg(const char* kindPrefix, const char* what);

// "track.unknown", "item.unknown"…: one code per kind of object.
template <class T>
std::string unknownCode() {
    return std::string(model::kindWord(model::Traits<T>::kind)) + ".unknown";
}

// The object an id names, or an error whose hint lists the ones there are, or the command that
// adds one when there are none.
template <class T>
Result<Id> existing(const model::Session& s, const std::string& text, std::string path) {
    auto id = Id::parse(text);
    const auto& map = model::Traits<T>::map(s);
    if (id && id->kind == model::Traits<T>::kind && map.contains(*id)) return *id;
    const std::string word(model::kindWord(model::Traits<T>::kind));
    if (map.empty())
        return Error(unknownCode<T>(), "no " + text, std::move(path),
                     "there are none yet: " + word + ".add makes one");
    std::string some;
    int n = 0;
    for (const auto& e : map) {
        if (n++ == 8) {
            some += ", …";
            break;
        }
        some += (some.empty() ? "" : ", ") + e.id.str();
    }
    return Error(unknownCode<T>(), "no " + text, std::move(path), "existing: " + some);
}

// A place given as beats, a bar or seconds; beat 0 without one.
inline double beatsOf(const model::Session& s, std::optional<double> beats,
                      std::optional<std::int64_t> bar, std::optional<double> seconds = {}) {
    if (bar) return s.timeMap->beatOfBar(static_cast<int>(*bar));
    if (seconds) return s.timeMap->beatAt(*seconds);
    return beats.value_or(0.0);
}

using cmd::Empty;

struct TextResult {
    std::string text;
};

schema::Schema<model::RouteWarningReason> routeWarningReasonSchema();
schema::Schema<RecordingWarning> recordingWarningSchema();

schema::Schema<RecordedInfo> recordedSchema();

// Compiles notation into a MIDI source; the length in beats is the item's.
std::function<midi::Meter(int)> meterContext(const model::Session& s, double atBeat);

// What compiling notation gives: the source, its length in beats, and the chord symbols
// the text voiced (ADR-0098), for the commands that record them as a clip's context.
struct NotationCompiled {
    model::MidiSource source;
    double beats = 0;
    std::vector<notation::ChordSymbol> chords;
};

Result<NotationCompiled> compileNotationFull(const model::Session& s, const std::string& text,
                                             double atBeat);

Result<std::pair<model::MidiSource, double>> compileNotation(const model::Session& s,
                                                             const std::string& text,
                                                             double atBeat);

// A model entry the session itself refers to (an item's takes, a take's chain):
// an id the model hands back must resolve, and a dangling one is a structured
// error rather than a crash.
template <class T>
Result<const T*> dangling(const model::Session& s, Id id, std::string path) {
    const T* found = model::Traits<T>::map(s).find(id);
    if (found) return found;
    return Error(unknownCode<T>(), id.str() + " is missing from the model", std::move(path),
                 "the session refers to it; reload the project or fix the file");
}

// Tells the automation that a command moved a control (AutomationWriter::record), and warns where
// a curve plays instead of the value.
void recordMove(Context& ctx, const model::EnvTarget& target, double value);

// The same after a command that replaced all the settings of plug-in `fx`, as a preset does:
// `now` gives a parameter's value, if it has one. What the command left as it was in `before` is
// no move, but a level lane goes to the setting all the same.
void recordSettings(Context& ctx, const model::Session& before, Id fx,
                    const std::function<std::optional<double>(const EnvDomain&)>& now);
// `patch` is what the plug-in has now, with every parameter in it.
void recordPatch(Context& ctx, const model::Session& before, Id fx, const json::Value& patch);

// The envelopes on the plug-ins of an item's takes lie in the song: moves those of `takes`, which
// are its own or, once a command has made them, copies of them, with it to beat `to`. `from` is the
// session `item` is read in.
void carryTakeLanes(EngineApp& app, const model::Session& from, const model::Item& item,
                    const std::vector<Id>& takes, double to);

// A strip as every new one starts: under the main master (a master has no parent),
// a channel with the user's default monitoring, a channel or buss in the palette
// colour the fewest tracks have. model::addTrack adds it, and names it if need be.
model::Track newStrip(EngineApp& app, model::StripType type = model::StripType::Channel);

// Where the parameters of the plug-ins in `s` move evenly.
model::ScaleOf scalesOf(EngineApp& app, const model::Session& s);

struct IdResult {
    std::string id;
};

schema::Schema<IdResult> idResultSchema();

// A cycle's path by name, a rack marked as one: "Keys -> Synth (rack) ->
// Synth". With ids, each name is followed by its id instead, "Keys (tr_2) ->
// Synth (rk_1)", for a message an agent acts on.
std::string cycleText(const model::Session& s, const std::vector<Id>& path, bool ids);

// The dsp.* commands' view of `app`: its script library, and renders at `sampleRate`.
dsp_commands::Host dspHost(EngineApp& app, double sampleRate);

}  // namespace supple::engine

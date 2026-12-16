// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <supple/music/music.h>
#include "command_helpers.h"
#include "render_commands.h"

namespace supple::engine::music_code {
struct InputCache;
struct Request {
    model::Session snapshot;
    RenderTarget target;
    fs::path projectDir, mediaDir, previews;
    std::optional<Id> track, item, previous;
    std::optional<Id> inputRef, inputMedia;
    std::string inputNotice, libraryHash;
    std::shared_ptr<InputCache> inputCache;
    std::optional<model::Take> playback;
    bool newTrack = false;
    std::string name;
    double position = 0;
    double deviceRate = 0;
    std::int64_t auditionFrames = 0;
    std::uint64_t auditionTicket = 0;
    model::MusicRecipe recipe;
    std::map<std::string, double> controls, defaults;
};

std::shared_ptr<InputCache> makeInputCache();
Status bindInput(Request& work, const std::optional<std::string>& selector);
bool inputCurrent(const Request& work, const model::Session& now);
Result<std::shared_ptr<const audio::AudioData>> loadInput(const Request& work,
                                                          const std::function<bool()>& cancelled);

struct Commit {
    Id track;
    std::optional<Id> item, previous;
    std::string name;
    double position = 0;
    model::MusicRecipe recipe;
    std::optional<model::MediaSource> audio;
    std::optional<model::MidiSource> midi;
    std::optional<double> offset;
    std::optional<std::vector<double>> anchors;
    bool notesOnly = false;  // an independent piano-roll copy, with no generator
};

struct Live {
    music::Instrument instrument;
    std::string target;
    std::vector<std::uint8_t> material;
    std::string materialHash;
    std::optional<model::MidiSource> phrase;
    json::Value params = json::Value::object();
    std::vector<std::string> warnings;
};
Result<Live> prepareLive(const music::Program& program, const std::string& name,
                         const std::string& target, bool copyNotes, double length);
Result<json::Value> publishLive(EngineApp& host, cmd::Dispatcher& bus, const cmd::Origin& origin,
                                const Request& work, Live&& live);
Result<json::Value> commit(cmd::Dispatcher& bus, const cmd::Origin& origin, const Commit& result);

Status mapSource(Request& work, const model::Item& item, const model::Take& take);
Status rememberTempo(model::MusicRecipe& recipe, const time::TimeMap& map, double origin);
Status current(EngineApp& host, const Request& work);
std::string midiHash(const model::MidiSource& midi);
Status destination(const model::Session& s, Id track, std::optional<Id> item,
                   std::optional<Id> previous);
Result<json::Value> publish(EngineApp& host, cmd::Dispatcher& bus, const cmd::Origin& origin,
                            const Request& work, Commit result,
                            std::span<const std::uint8_t> bytes);
void registerExamples(cmd::Registry& registry);
void registerCommit(cmd::Registry& registry);
}  // namespace supple::engine::music_code

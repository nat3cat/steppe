// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <supple/music/music.h>
#include "commands/command_helpers.h"
#include "music/music_midi.h"
#include "music/music_voice_file.h"
#include "project/new_media.h"
#include "render/render_host.h"

namespace supple::engine::music_code {
struct InputCache;
struct Mix;
struct Lane {
    Id env;
    std::optional<Id> item;
    std::string unit;
    double minimum = 0, maximum = 0;
    bool covers = false, cover = false;
    std::optional<Error> blocked;
};
// The Notes module a write plays through, as resolved on the snapshot.
// Source and Home write on an existing channel; Route makes a new channel
// and a MIDI route from it into the module in the same undo step.
struct RackFeed {
    enum class Wiring { Source, Home, Route };
    Id rack, module;
    Wiring wiring = Wiring::Home;
    model::RackModule seen;  // the module as resolved, compared at publication
};
struct Request {
    model::Session snapshot;
    RenderTarget target;
    fs::path projectDir, mediaDir, previews, scriptDir;
    std::vector<fs::path> scriptFolders;  // where installed voices are read
    // Where a write puts the audio of its take. Unset for anything that
    // leaves no take behind.
    std::optional<NewMedia> files;
    std::optional<Id> track, item, previous;
    std::optional<Lane> lane;
    std::optional<Id> inputRef, inputMedia, partRef;
    std::optional<json::Value> partInfo;
    std::string libraryHash, recipeHash;
    std::shared_ptr<InputCache> inputCache;
    std::shared_ptr<VoiceCache> voiceCache;
    std::shared_ptr<const VoiceFile> voiceFile, recording;
    std::string sampleInput;
    std::optional<Installed> installed;
    std::shared_ptr<Mix> mix;
    std::optional<model::Take> playback;
    bool newTrack = false;
    std::optional<RackFeed> rack;
    std::string name;
    double position = 0;
    double deviceRate = 0;
    std::int64_t auditionFrames = 0;
    std::uint64_t auditionTicket = 0;
    model::MusicRecipe recipe;
    std::map<std::string, double> controls, defaults;
    std::map<std::string, double> adjustments;
    void rememberControls(model::MusicRecipe& result, const music::Score& score) const;
};

std::string recipeHash(const model::MusicRecipe& recipe, json::Value* encoded = nullptr);
std::shared_ptr<InputCache> makeInputCache();
Status bindInput(Request& work, const std::optional<std::string>& selector);
bool inputCurrent(const Request& work, const model::Session& now);
// A recording has no hash until a worker has read it. A score that reads it before then finds it
// out itself (on its own worker), and the project gets it from the first of the two (model thread).
Status nameInput(Request& work, const std::function<bool()>& cancelled);
void keepInputHash(EngineApp& host, const Request& work);
std::string rangeHash(const model::MusicInput& range);
json::Value describeInput(const model::Session& s, const model::MusicInput& saved);
Result<std::shared_ptr<const audio::AudioData>> loadInput(const Request& work,
                                                          const std::function<bool()>& cancelled);

// A snapshot of an unrolled MIDI performance. Fresh selections use the
// current item span and are materialized when the score runs.
Status bindPart(Request& work, const std::optional<std::string>& selector, bool useStart,
                bool useLength);
Status readPart(Request& work, const std::optional<std::string>& expected);
bool partCurrent(const Request& work, const model::Session& now);
// A song listing can have many scores listening to the same performance.
// Cache the digest only for the lifetime of that immutable view.
using PartHashes = std::map<Id, std::optional<std::string>>;
json::Value describePart(const model::Session& s, const model::MusicPart& part,
                         bool justCaptured = false, PartHashes* currentParts = nullptr);

// Source timing shared by event traces and the audition cursor.
struct SourceLocation {
    std::int64_t frame;
    double beat;
};
SourceLocation sourceLocation(const Request& work, const music::Score& score, double beat);
std::function<double(double)> scoreClock(const Request& work, const music::Score& score,
                                         std::optional<int> event);

// What of the previous take a new one copies. While a performance is
// made, a newer setting on the same knob may follow its take, but no
// other plug-in or envelope: TakeState::index counts on the order.
struct Processing {
    std::vector<Id> objects;
    std::vector<std::string> plugins;
    bool operator==(const Processing&) const = default;
};

// Capture opaque take settings on the host, including a file selected
// in an editor before the plug-in reports it dirty. The index always
// refers to the original chain whose order is checked above.
struct TakeState {
    std::size_t index;
    model::FxInstance fx;  // with the state, whose bytes are in `blob`
    std::shared_ptr<const model::Blob> blob;
};
Result<std::vector<TakeState>> takeStates(EngineApp& app, const model::Session& session, Id take);

struct Commit {
    Id track;
    std::optional<Id> item, previous;
    std::string name;
    double position = 0;
    model::MusicRecipe recipe;
    std::optional<model::MediaSource> audio, material;
    std::optional<model::MidiSource> midi;
    std::optional<double> offset;
    std::optional<std::vector<double>> anchors;
    std::optional<std::string> basisHash, playedHash;
    // Earlier commits deliberately left all processing on the old take.
    std::optional<Processing> processing;
    bool notesOnly = false;  // an independent piano-roll copy, with no generator
};

// A prospective take is identical for publication and for mix preview.
// Only its audio differs: files that wait in work.files for the project, or
// a decoded buffer for a private offline render.
struct Performance {
    Commit edit;
    music::PoolHold hold;  // the pool's share of `samples`
    std::shared_ptr<const audio::AudioData> samples;
};
// The most a staged audio take of `frames` stereo frames holds while it is
// encoded: the float output, the WAV encoder's interleaved payload and
// writer buffer, and the returned file.
std::size_t publicationMemory(std::int64_t frames);
Result<Performance> stageTake(Request& work, const music::Program& program,
                              const std::function<bool()>& cancelled);
// `merged`: a branch did it, and the previous take may have other effects and envelopes here. The
// new one gets a copy of those.
Result<Id> putTake(const model::Session& session, model::EditTxn& txn, const Commit& result,
                   bool merged = false);

json::Value keyboardInfo(const music::Keyboard& keyboard);
struct Live {
    music::Instrument instrument;
    std::string target;
    std::vector<std::uint8_t> material;
    std::string materialHash;
    // The recording as the job left it for the library: written there under
    // another name, or found in place, as it was then.
    std::optional<StagedFile> recording;
    std::optional<FileStamp> installed;
    std::string origin;
    std::vector<std::string> compatible;  // keys safe for existing connections
    std::vector<midi::Knob> displaced;    // knob identities lost in a revision
    std::optional<Export> file;
    std::optional<model::MidiSource> phrase;
    std::string rack;  // target rack: the rk_N that receives the plugin module
    json::Value params = json::Value::object();
    std::vector<std::string> warnings;
};
Status prepareRevision(const Request& work, const music::Score& score, Live& live);
Status checkRevision(const model::Session& song, Id fx, const std::vector<std::string>& compatible,
                     const std::vector<midi::Knob>& displaced);
Status reviseInstrument(EngineApp& host, cmd::Dispatcher& bus, const cmd::Origin& origin,
                        const Request& work, const Live& live, json::Value& result);
void registerRevision(cmd::Registry& registry);
void registerTransfer(cmd::Registry& registry);
void registerProjectCollect(cmd::Registry& registry);
// On the worker: writes or checks what saveMaterial() puts into the library.
Status stageMaterial(Live& live, const fs::path& library);
Result<fs::path> saveMaterial(const Live& live, const fs::path& library);
Result<Live> prepareLive(const music::Program& program, const std::string& name,
                         const std::string& target, bool copyNotes, double length);
Result<json::Value> publishLive(EngineApp& host, cmd::Dispatcher& bus, const cmd::Origin& origin,
                                const Request& work, Live&& live);
// target rack (music_rack.cpp). checkRack runs before the script is
// installed; installRack adds the plugin module in one undo step.
Status checkRack(const model::Session& song, const std::string& rack);
Status installRack(cmd::Dispatcher& bus, const cmd::Origin& origin, const Live& live,
                   json::Value& result);
// The cable ends a rack plugin module exposes for a music instrument.
json::Value rackPorts(const json::Value& module);
json::Value rackKnobs(const music::Instrument& voice, const std::string& fx);
Result<json::Value> commit(cmd::Dispatcher& bus, const cmd::Origin& origin, const Commit& result);

Status mapSource(Request& work, const model::Item& item, const model::Take& take);
Status rememberTempo(model::MusicRecipe& recipe, const time::TimeMap& map, double origin);
Status current(EngineApp& host, const Request& work);
Status destination(const model::Session& s, Id track, std::optional<Id> item,
                   std::optional<Id> previous);
// Puts a staged take into the song, and work.files into its media folder.
Result<json::Value> publish(EngineApp& host, cmd::Dispatcher& bus, const cmd::Origin& origin,
                            Request& work, Commit result);
void registerExamples(cmd::Registry& registry);
void registerCommit(cmd::Registry& registry);
}  // namespace supple::engine::music_code

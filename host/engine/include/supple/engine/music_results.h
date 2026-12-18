// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Typed results of music.check, music.preview and music.trace. The engine
// encodes through these schemas, the GUI decodes through them and the
// command reference prints them, so the three cannot drift apart.
#pragma once
#include <supple/schema/schema.h>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace supple::engine::music_results {

// A measurement that is null when it is not finite.
struct Reading {
    std::optional<double> value;
    double or0() const { return value.value_or(0.); }
    bool operator==(const Reading&) const = default;
};
Reading reading(double x);

struct Turn {
    double base = 0, amount = 0, value = 0;
    bool clamped = false;
};
using Turns = std::map<std::string, Turn>;  // by control name

struct Control {
    std::string name;
    double minimum = 0, maximum = 0, initial = 0, value = 0;
    bool signal = false;
};

// One scheduled strike, numbered from 1 as music.preview and music.trace take it.
struct Event {
    std::int64_t event = 0;
    int line = 0;
    double beat = 0, length = 0;
    int pitch = 0;
    double cents = 0, offset = 0, send = 0, gain = 0, pan = 0, velocity = 0;
    std::string instrument;
    std::int64_t startFrame = 0, endFrame = 0;
    std::optional<int> column;
    std::optional<std::string> word;
    std::optional<Turns> turn;
    std::optional<double> ring;
    std::optional<int> channel, noteIndex, releaseVelocity;
    std::optional<bool> byHand;
};

struct MidiPoint {
    std::string lane;
    double beat = 0;
    int channel = 0;
    std::string kind;
    int number = 0;
    std::int32_t value = 0;
};

struct BufferPlay {
    int line = 0;
    std::int64_t frames = 0;
    Reading sampleRate, seconds, peak, rms;
};
struct Buffers {
    std::int64_t created = 0, work = 0, workLimit = 0, memoryLimit = 0, playLimit = 0;
    std::vector<BufferPlay> played;
    bool offlineOnly = false;
    std::optional<std::string> live;
};

struct Input {
    std::string hash;
    std::int64_t firstFrame = 0;
    int frames = 0;
    std::string rangeHash;
    std::optional<std::string> item, status, currentHash, notice;
    std::optional<double> sampleRate;
    std::optional<int> channels;
    std::optional<double> seconds;
    std::optional<std::string> selector;
    std::optional<bool> wrap;
    std::optional<int> hits;
};

struct Keyboard {
    double gain = 0;
    int voices = 0;
    std::string dynamics;
    double articulation = 0;
    std::optional<bool> pressure;
};

// Automation lane context, only when checking or previewing a drawing.
struct Lane {
    std::string param, object;
    double minimum = 0, maximum = 0;
    std::string unit;
    bool covers = false;
    double start = 0, end = 0;
    std::optional<std::vector<double>> profile;
};
struct Blocked {
    std::string code, message, hint;
    std::optional<int> line;
};
struct CurvePoint {
    double beat = 0;
    Reading scaled;
    double value = 0;
    std::string shape;
    double tension = 0;
    int line = 0;
    double base = 0;
};
struct CurveAt {
    double beat = 0, sourceBeat = 0, base = 0, value = 0;
    int line = 0;
    Reading scaled;
};

struct VoiceCost {
    std::string instrument;
    int line = 0, events = 0;
    std::int64_t nodes = 0, nodeSamples = 0;
};

struct DroppedControl {
    std::string name;
    double value = 0;
};
struct MidiLane {
    std::string id, owner;
    std::int64_t events = 0;
    bool codeChanged = false, playerChanged = false;
    std::int64_t playedEvents = 0, codeEvents = 0;
};
struct TurnCount {
    int events = 0, clamped = 0;
};
struct KeptEdits {
    int removed = 0, added = 0, absorbed = 0, codeNotes = 0;
    bool unchanged = false;
    double period = 0;
    std::int64_t controls = 0, sysex = 0;
};
struct Part {
    std::string hash;
    double length = 0;
    std::int64_t notes = 0, controls = 0;
    std::optional<std::string> item;
    std::string status;
    std::optional<std::string> currentHash;
    std::optional<int> ignoredSysex, ignoredTurns;
};

// Members every score operation can add after it runs.
struct Common {
    std::optional<std::vector<DroppedControl>> controlsDropped;
    std::optional<std::vector<MidiLane>> midiLanes;
    std::optional<std::int64_t> midiControls;
    std::optional<TurnCount> turns;
    std::optional<KeptEdits> edits;
    std::optional<Part> part;
    std::optional<std::string> fxHash, voiceHash;
    std::optional<std::vector<std::string>> warnings;
};

// What the score produced, shared by music.check and music.preview.
struct Summary : Common {
    std::string kind;  // audio, midi, analysis or automation
    double position = 0, length = 0;
    int seed = 1;
    double sampleRate = 0;
    std::int64_t frames = 0;
    double seconds = 0;
    std::int64_t events = 0;
    std::vector<Control> controls;
    std::vector<std::string> instruments;
    std::optional<std::string> libraryHash, recipeHash;
    std::optional<double> itemPosition, itemLength;
    std::optional<Input> input;
    std::optional<Buffers> buffers;
    // A drawing on an automation lane.
    std::optional<std::string> env, automationItem;
    std::optional<Lane> lane;
    std::optional<bool> loop;
    std::optional<double> baseline, amplitude;
    std::optional<Blocked> blocked;
    std::optional<std::vector<CurvePoint>> points;
};

struct Check : Summary {
    std::optional<CurveAt> at;
    std::optional<std::vector<Event>> outline;
    std::optional<std::vector<MidiPoint>> midiOutline;
    std::optional<double> sourceBeat;
    std::optional<std::int64_t> sourceFrame;
    std::optional<std::vector<Event>> active;
    std::optional<int> activeCount;
    std::optional<std::string> source;
    std::optional<json::Value> report;
    std::int64_t liveNodeLimit = 0;
    std::map<std::string, std::int64_t> instrumentNodes;
    std::optional<std::map<std::string, Keyboard>> instrumentKeyboard;
    std::optional<std::map<std::string, std::map<std::string, Turns>>> instrumentWords;
    std::optional<std::vector<std::string>> instrumentMaterial;
    std::optional<std::map<std::string, std::vector<int>>> instrumentKeys;
    std::int64_t nodeSamples = 0, renderBudget = 0;
    bool renderable = false;
    // A background or extended check only: its profile, and when renderable
    // is false, the error an interactive write would return.
    std::optional<std::string> profile;
    std::optional<Blocked> refusal;
    // With profile: whether a write job under that profile renders the score
    // (ADR-0154), that profile's render work limit and, when it does not, why.
    std::optional<bool> profileRenderable;
    std::optional<std::int64_t> profileRenderBudget;
    std::optional<Blocked> profileRefusal;
    std::vector<VoiceCost> voiceCosts;
};

// A test key on one named instrument, as preview and trace describe it.
struct Key {
    std::optional<int> key;
    std::optional<double> hold, velocity;
    std::optional<Keyboard> keyboard;
    std::optional<double> pressure;
    std::optional<std::string> word;
    std::optional<Turns> turn;
};

struct Replacement {
    int line = 0, column = 0;
    std::string before, after;  // "old" and "new" on the wire
};
struct StageEdit {
    std::vector<Replacement> patch;
    int events = 0;
    std::vector<std::string> instruments;
};
struct WordEdit {
    std::optional<std::string> reason;
    std::optional<std::vector<Replacement>> patch;
    std::optional<std::vector<int>> events;
};
struct InlineAudio {
    std::string path;
    std::optional<std::int64_t> bytes;
    std::optional<std::string> mimeType, reason;
};

struct Preview : Summary, Key {
    std::optional<std::string> instrument;  // with key
    std::optional<StageEdit> stageEdit;
    std::optional<WordEdit> wordEdit;
    std::optional<bool> mix;
    std::optional<std::string> tap, without;
    std::optional<double> listenGainDb;
    std::optional<bool> dcRemoved;
    std::optional<Event> solo;
    double peak = 0;
    bool referenceVoice = false;
    std::optional<std::vector<std::string>> referenceControllers;
    // play true. Summary::loop then says whether the audition repeats.
    std::optional<std::string> audition;
    std::optional<double> auditionSeconds;
    std::optional<bool> truncated;
    // a preview file
    std::optional<std::string> path, format;
    std::optional<double> fileSampleRate;
    std::optional<std::vector<InlineAudio>> inlineAudio;
};

struct TraceComponent {
    std::string name;
    std::vector<std::string> inputs;
    int states = 0, instructions = 0, cost = 0;
    std::string source;
};
struct TraceHarmonic {
    double sine = 0, cosine = 0;
    Reading level;
};
// One end of a connection: a step in the page, from 1.
struct TraceSite {
    int step = 0;
    std::string op, label;
    int line = 0;
    std::optional<std::string> channel;  // left or right when only one side
    std::optional<std::vector<std::string>> knobs;
};
struct TraceFeed : TraceSite {
    std::string id, input;
    std::optional<std::string> side;
};
struct TraceInput {
    std::string id, name;
    double value = 0;
    std::optional<bool> atStart;
    std::optional<std::string> unit;
    std::optional<double> right;
    std::optional<std::string> rightId, mute;
    std::optional<TraceSite> source, rightSource;
};
struct TraceStage {
    std::string id, op, label;
    int line = 0, uses = 0;
    bool stereo = false, output = false, sound = false, listen = false, bypass = false;
    double peak = 0, rms = 0, mean = 0, value = 0;
    std::optional<std::vector<std::string>> alternatives;
    std::optional<std::vector<TraceHarmonic>> harmonics;
    std::optional<TraceComponent> component;
    std::optional<double> right;
    std::optional<Turn> turn;
    std::optional<std::string> unit;
    std::optional<std::vector<TraceInput>> inputs;
    std::optional<std::vector<std::vector<double>>> bins;  // [low, high, first sample]
    std::optional<bool> weightList;
    std::optional<int> step;
    std::optional<std::vector<TraceFeed>> feeds;
};
struct TraceWindow {
    std::int64_t firstFrame = 0, frames = 0;
};

struct Trace : Common, Key {
    std::string instrument;
    std::optional<std::string> kind;  // audio for a test key
    double seconds = 0, sampleRate = 0, peak = 0;
    std::int64_t frames = 0;
    double cursor = 0;
    int first = 1, total = 0;
    std::vector<TraceStage> stages;
    std::optional<TraceWindow> window;
    std::optional<int> next;
    std::map<std::string, std::string> lines;  // source text by line number
    std::optional<bool> linesOmitted;
    std::optional<std::string> recipeHash, libraryHash;
    std::optional<Event> solo;
};

const schema::Schema<Input>& inputSchema();
const schema::Schema<Part>& partSchema();
const schema::Schema<std::vector<DroppedControl>>& droppedSchema();
const schema::Schema<Check>& checkSchema();
const schema::Schema<Preview>& previewSchema();
const schema::Schema<Trace>& traceSchema();
// Read the members a drawing adds (kind, item_length, the lane, its points
// and, for a check, at) from a lane description written elsewhere.
Status readDrawing(const json::Value& lane, Check& into);
Status readDrawing(const json::Value& lane, Preview& into);
// The members a mixed audition (mix, position, length, frames, seconds,
// warnings) or a preview file (path, format, file_sample_rate) adds.
Status readMix(const json::Value& mix, Preview& into);
Status readFile(const json::Value& file, Preview& into);
// What a score operation adds after it runs, for results without a schema.
const schema::Schema<Common>& commonSchema();

// The registered result: the typed reply, or {job} with job true.
schema::Schema<json::Value> checkReply();
schema::Schema<json::Value> previewReply();
schema::Schema<json::Value> traceReply();

// A consumer reading a finished result. Unknown members are ignored, so an
// older client still reads a newer engine. Missing or mistyped members fail.
Result<Check> readCheck(const json::Value& result);
Result<Preview> readPreview(const json::Value& result);
Result<Trace> readTrace(const json::Value& result);

// The name a GUI shows for a TraceStage or TraceSite op, read from the music
// library's operation table. Empty when the operation has none: show its label.
std::string operationName(std::string_view op);

}  // namespace supple::engine::music_results

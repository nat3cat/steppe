// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Session object types (docs/specs/session-model.md). Plain value structs: immutable once
// shared through an IdMap; edited only by copying in an EditTxn. Their JSON
// form (schemas.h) is the project file's and the command bus's.
//
// Units: positions and lengths are in the domain their timebase implies
// (seconds for `time`, beats = quarter notes for `beats`); levels in dB
// (kSilenceDb = -inf), pan in percent, pitch in semitones.
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "supple/json/json.h"
#include "supple/midi/midi.h"
#include "supple/model/ids.h"
#include "supple/sync/timecode.h"

namespace supple::model {

inline constexpr double kSilenceDb = -150.0;  // levels at or below this are silence (-inf)
// The highest effective strip level: Console 9's native fader top, 20·log10(4).
inline constexpr double kFaderCeilingDb = 12.041199826559248;

enum class Timebase : std::uint8_t { Time, Beats, BeatsPosition };
enum class ItemTimebase : std::uint8_t { Track, Time, Beats, BeatsPosition };
enum class TrackTimebase : std::uint8_t { Project, Time, Beats, BeatsPosition };

inline constexpr double kMinPlayrate = 0.25, kMaxPlayrate = 4.0;
struct Playrate {
    double rate = 1.0;
    bool preservePitch = false;
    bool operator==(const Playrate&) const = default;
};

// Pan laws: the centre's attenuation for a mono source, as REAPER offers
// them. Boost (gain compensation) keeps the centre at 0 dB and raises the
// sides instead.
inline constexpr std::array<double, 5> kPanLawsDb = {0.0, -2.5, -3.0, -4.5, -6.0};
struct PanLaw {
    double db = 0.0;  // one of kPanLawsDb
    bool boost = false;
    bool operator==(const PanLaw&) const = default;
};
// How a channel's or buss's pan places its two inputs: pan (balance
// stereo, pan mono), dual (each input panned on its own) or width
// (mid/side width, then pan).
enum class PanMode : std::uint8_t { Pan, Dual, Width };

// When a launch lands: the next bar, beat or grid line, or as soon as the
// executors can agree (None).
enum class LaunchQuantize : std::uint8_t {
    Bar,
    Beat,
    Half,
    Quarter,
    Eighth,
    Sixteenth,
    ThirtySecond,
    None
};

// The console summing algorithms: every strip's encode and every buss's and
// master's decode. None is the level-matched linear stage (Console 9 off);
// the curves are libs/console.
enum class ConsoleAlgorithm : std::uint8_t {
    None,
    Console9,
    Original,
    SinAsin,
    Console6,
    Console7,
    BShifty,
    ConsoleZero
};
inline constexpr unsigned kConsoleAlgorithms = 8;

struct Project {
    std::string name, title, author, notes;
    double sampleRate = 48000.0;
    int ppq = 960;
    Timebase timebase = Timebase::Beats;
    std::string mediaDir = "media";
    // Project-wide console stages; file fields console_encode and
    // console_decode, with the legacy console9 bool derived from them.
    ConsoleAlgorithm consoleEncode = ConsoleAlgorithm::Console9;
    ConsoleAlgorithm consoleDecode = ConsoleAlgorithm::Console9;
    PanLaw panLaw;  // channels' and busses' default
    Playrate playrate;
    // The project's timecode: its frame rate, and the label at timeline 0.
    // MTC, LTC and the timecode display use it.
    sync::TimecodeMapping timecode{sync::FrameRate::Fps30, {}};
    std::vector<Id> masters{kMaster};
    std::uint64_t seed = 0;
    std::uint64_t historyBudgetBytes = 1ULL << 30;
    json::Value render = json::Value::object();           // render.* defaults and matrix
    LaunchQuantize launchQuantize = LaunchQuantize::Bar;  // clips' default
    bool operator==(const Project&) const = default;
    // The legacy console9 switch: both stages Console 9 when on, both linear
    // (None) when off.
    void setConsole9(bool on) {
        consoleEncode = consoleDecode = on ? ConsoleAlgorithm::Console9 : ConsoleAlgorithm::None;
    }
    // `p` with Console 9 (`on`) or linear summing (no console curves) both
    // ways, e.g. for level tests.
    static Project withConsole9(bool on, Project p) {
        p.setConsole9(on);
        return p;
    }
    static Project withConsole9(bool on) { return withConsole9(on, Project{}); }
    static Project linear(Project p) { return withConsole9(false, std::move(p)); }
    static Project linear() { return linear(Project{}); }
};

struct TempoPointObj {
    double beat = 0.0;
    double bpm = 120.0;
    bool ramp = false;  // ramp linearly (in beats) to the next point
    bool operator==(const TempoPointObj&) const = default;
};

struct MeterObj {
    int bar = 1;
    int numerator = 4, denominator = 4;
};

enum class Solo : std::uint8_t { Off, On, InPlace, Defeat };
enum class Monitor : std::uint8_t { Off, On, Auto };
enum class RecordMode : std::uint8_t { Input, MidiOverdub, MidiReplace };

struct ParentSend {
    bool enabled = true;
    bool operator==(const ParentSend&) const = default;
};

struct RecordSettings {
    bool armed = false;
    std::optional<Id> input;  // audio input, or a legacy MIDI-only input
    Monitor monitor = Monitor::Off;
    RecordMode mode = RecordMode::Input;
    std::optional<Id> midiInput;  // sole MIDI input; input may alias this route
    bool operator==(const RecordSettings&) const = default;
};

enum class StripType : std::uint8_t { Channel, Buss, Master };
std::string_view stripTypeName(StripType);

// Track colours for organizing: a small named set the GUI draws in each theme's
// tones, or "#rrggbb"; "" = none.
inline constexpr std::array<std::string_view, 8> kTrackColors = {
    "red", "orange", "yellow", "green", "teal", "blue", "violet", "grey"};
bool validTrackColor(std::string_view color);

// A strip's channels at most: the main pair and up to 126 auxiliary
// channels (a multi-out instrument's outputs), as REAPER.
inline constexpr int kMaxTrackChannels = 128;
// A device's channels at most: the inputs a track can record, and the outputs a
// master can play to.
inline constexpr int kMaxDeviceInputs = 64;
inline constexpr int kMaxDeviceOutputs = 64;

// Whole-chain pre-fader render, with original objects retained.
struct TrackFreeze {
    Id source;
    std::int64_t contentFrames = 0, tailFrames = 0, latencyFrames = 0;
    std::string dependencyHash;
    bool operator==(const TrackFreeze&) const = default;
};

// MIDI learn: a controller message that drives a parameter. The device is
// an input port's name, matched like a MIDI route's (a case-insensitive
// substring; empty: any device).
enum class ControlKind : std::uint8_t { Cc, Note, PitchBend, Program };
// How a CC's value moves the parameter: to the knob's position (absolute),
// by signed steps in one of three encoder conventions (relative 1: 127 = -1,
// 1 = +1; relative 2: 63 = -1, 65 = +1; relative 3: 65 = -1, 1 = +1), or
// flipping it on each press (toggle: a value above 0).
enum class ControlMode : std::uint8_t { Absolute, Relative1, Relative2, Relative3, Toggle };

struct MidiControl {
    ControlKind kind = ControlKind::Cc;
    int channel = 1;  // 1..16
    int number = 0;   // the CC, note or program number (0..127); 0 for pitch bend
    std::string device;
    bool operator==(const MidiControl&) const = default;
};

// What every MIDI learn binding has, whatever it moves (a plug-in parameter,
// a strip's or a send's control, an action in the GUI): the controller, how
// a CC moves the target, and soft takeover.
struct ControlBinding {
    MidiControl control;
    ControlMode mode = ControlMode::Absolute;
    bool softTakeover = false;  // absolute: follow only once the knob reaches the value
    bool operator==(const ControlBinding&) const = default;
};

// MIDI learn on a track's, a send's or a VCA's own controls: the fader, pan
// and buttons. `param` names the control: volume, pan, mute, solo,
// phase_invert, mono, armed, monitor or lane_mute on a track; volume, pan,
// mute, phase_invert, mono or tap:post_fader|pre_fader|pre_fx on a send;
// volume, mute or solo on a VCA. Soft takeover applies to a level or pan.
struct ControlLearn : ControlBinding {
    std::string param;
    bool operator==(const ControlLearn&) const = default;
};

// What a track's FX chain does with its MIDI. bus: the chain is a MIDI bus
// (every plug-in with a note input hears it, note-output plug-ins feed it);
// instrument: as before 2.10, only the first plug-in with a note input hears
// the track's MIDI and plug-ins' note output goes nowhere.
enum class ChainMidi : std::uint8_t { Bus, Instrument };

struct Track {
    StripType type = StripType::Channel;
    std::string name, color, notes;
    std::optional<Id> parent;  // empty exactly for masters
    std::vector<Id> children;
    // 1-2: the strip's main pair; 3..kMaxTrackChannels add auxiliary channels
    // that routes and plug-in pins address, outside the fader, pan and parent
    // send.
    int channels = 2;
    double volumeDb = 0.0;
    double pan = 0.0;  // % -100..100
    // Pan mode and law (channels and busses: a master balances). `width` is
    // used in width mode, `panLeft`/`panRight` in dual mode; an absent law
    // follows the project's.
    PanMode panMode = PanMode::Pan;
    double width = 100.0;                       // % -100..100
    double panLeft = -100.0, panRight = 100.0;  // % -100..100
    std::optional<PanLaw> panLaw;
    bool mute = false;
    // Polarity and mono switches on the main pair, after the chain and before
    // the fader (docs/specs/session-model.md).
    bool phaseInvert = false, mono = false;
    Solo solo = Solo::Off;
    ParentSend parentSend;
    // Masters only: the device output channels the main pair plays to,
    // 1-based: two (left, right), one (mono, (L+R)/2) or none. Unset: the main
    // master plays to 1/2, other masters to none (hardwareOutputs()).
    std::optional<std::vector<int>> hwOutput;
    // Masters only: silences the master's own items (its prints), nothing
    // else.
    bool laneMute = false;
    RecordSettings record;
    TrackTimebase timebase = TrackTimebase::Project;
    std::vector<Id> chain, inputChain;
    ChainMidi chainMidi = ChainMidi::Bus;
    // UI intent (kept in the model, ignored by merges' conflict checks).
    bool locked = false, hiddenTcp = false, hiddenMixer = false;
    std::optional<TrackFreeze> freeze;
    int folderCompact = 0;            // 0 normal, 1 small, 2 collapsed
    std::vector<ControlLearn> learn;  // MIDI learn, one per control
    bool operator==(const Track&) const = default;
};

// The pan law a strip uses: its own, else the project's.
inline PanLaw panLawOf(const Project& project, const Track& track) {
    return track.panLaw.value_or(project.panLaw);
}
// Whether a strip hears its control `param`. The pan mode picks among pan, width, pan_left and
// pan_right; the others keep their values and envelopes. A master always pans.
inline bool panModeHears(const Track& track, std::string_view param) {
    const PanMode mode = track.type == StripType::Master ? PanMode::Pan : track.panMode;
    if (param == "pan") return mode != PanMode::Dual;
    if (param == "width") return mode == PanMode::Width;
    if (param == "pan_left" || param == "pan_right") return mode == PanMode::Dual;
    return true;
}

// A master's device output channels (1-based), with the default resolved.
inline std::vector<int> hardwareOutputs(const Track& track, Id id) {
    if (track.type != StripType::Master) return {};
    if (track.hwOutput) return *track.hwOutput;
    return id == kMaster ? std::vector<int>{1, 2} : std::vector<int>{};
}

// Track edit links and an optional audio-free VCA control
// (docs/specs/session-model.md).
inline constexpr std::size_t kMaxVcaControllers = 32;
struct Vca {
    double volumeDb = 0.0;
    bool mute = false, solo = false;
    std::vector<Id> followers;
    std::vector<ControlLearn> learn;  // MIDI learn, one per control
    bool operator==(const Vca&) const = default;
};
struct TrackGroup {
    std::string name, color;
    bool active = true;
    std::vector<Id> members;
    std::vector<std::string> links{"volume", "mute", "solo"};
    std::optional<Vca> vca;
    bool operator==(const TrackGroup&) const = default;
};

enum class FadeShape : std::uint8_t { Linear, Slow, Fast, SlowFast, FastSlow, Cos, Exp };
struct Fade {
    double length = 0.0;  // seconds
    FadeShape shape = FadeShape::Linear;
    double curve = 0.0;  // % -100..100
    bool operator==(const Fade&) const = default;
};

struct Item {
    Id track = kMaster;
    std::optional<Id> lane;
    double position = 0.0;
    double length = 0.0;
    ItemTimebase timebase = ItemTimebase::Track;
    bool loop = false, mute = false, locked = false;
    double gainDb = 0.0;
    Fade fadeIn, fadeOut;
    std::vector<Id> takes;
    std::optional<Id> activeTake;
    double snapOffset = 0.0;
    std::optional<Id> group;
    std::string color, notes;
    bool operator==(const Item&) const = default;
};

enum class ChannelMode : std::uint8_t { Normal, ReverseStereo, MonoMix, Left, Right };

struct StretchMarker {
    double sourcePos = 0.0, itemPos = 0.0, slope = 0.0;
    bool operator==(const StretchMarker&) const = default;
};
inline constexpr std::size_t kMaxAudioMarkers = 65536;
struct Transients {
    std::string algorithm = "flux-v1", sourceHash;
    double sensitivity = 0.5;
    std::vector<double> positions;
    bool operator==(const Transients&) const = default;
};
struct TakeMarker {
    double pos = 0.0;
    std::string name, color;
};

// A point of the project's context track: a key or a chord that holds from
// `beat` until the next point of its type. The strings are data: a later build
// may write a scale or a chord quality this one lacks, so the model keeps them
// and only the commands (and the harmony library) judge them.
enum class ContextType : std::uint8_t { Key, Chord };
inline constexpr std::size_t kMaxContextPoints = 4096;  // per type
struct ContextPoint {
    double beat = 0.0;  // beats from project start
    ContextType type = ContextType::Key;
    std::string tonic, scale;  // Key: a spelled pitch class and a scale name
    std::string symbol;        // Chord: "" is "no chord from here"
    bool operator==(const ContextPoint&) const = default;
};

// What a MIDI take's or clip's notes sound as: as written, by the key, or by the chords. A
// clip's `follow` is how it plays when launched and the default when it is laid; a take's
// `follow` is how its own notes sound (schema 2.21, "Take context and follow").
enum class ClipFollow : std::uint8_t { None, Key, Chords };

// The code a take's audio or MIDI, or an automation item's points, were rendered from
// (schema 2.25): provenance only. Nothing in the model or in playback runs it: the take's
// source or the item's points are what play, and they may since have been edited, so
// `outputHash` need not match them.
struct MusicControl {
    std::string name;
    double initial = 0, minimum = 0, maximum = 1, value = 0;
    bool signal = false;
    // A patch can bring the default to a value the player already chose.
    // Remember that choice when a later patch moves the default away.
    bool retained = false;
    bool adjusted() const { return retained || value != initial; }
    bool operator==(const MusicControl&) const = default;
};
// A range in immutable project media. IDs may change across merges and
// paths across saves. Never accept a path from a program or its recipe.
struct MusicInput {
    std::string hash;
    std::int64_t firstFrame = 0;
    int frames = 0;
    // The item the musician chose. Only a hint for checking and refreshing.
    // Loading the saved audio never needs the item or its current take.
    std::optional<Id> item = std::nullopt;
    bool operator==(const MusicInput&) const = default;
};
// A MIDI performance the code read, held by value: one period as the host resolved and
// unrolled it, at 960 PPQ in `Sequence::canonicalize` order. Rendering again reads only
// `sequence`. The optional origin hint may name an item that is gone. A clipboard
// copy from a different branch can bring the notes without a matching origin.
struct MusicPart {
    std::optional<Id> item;
    midi::Sequence sequence;
    int ignoredSysex = 0;  // messages the host left out: `sequence` holds none
    int ignoredTurns = 0;  // sounding notes whose knob turns the host left out
    bool operator==(const MusicPart&) const = default;
};

struct MusicRecipe {
    std::string language = "lua/1", source;  // a language this build does not know is kept
    int seed = 1;
    double length = 4.0;  // quarter beats of the rendered source, its tail included
    std::vector<MusicControl> controls;
    std::string outputHash;  // "sha256:<hex>" of the rendered output
    // Audio only. The segment at the source origin and any changes across
    // it (including the point after a ramp). A future split can convert a
    // source-second offset back to its original musical beat.
    double origin = 0;
    std::vector<TempoPointObj> tempo;
    std::optional<MusicInput> input;
    std::optional<MusicPart> part = std::nullopt;
    bool operator==(const MusicRecipe&) const = default;
};

// A take a `rack.capture {link: true}` printed and keeps linked to its rack (schema 2.29,
// music-racks.md#linked-captures): what renders it again, the hash of the notes it last wrote
// (edits by hand differ from it) and the fingerprints of what it heard. Never rendered on its own:
// only an explicit refresh replaces the take's notes. The rack may be gone; the link then reads
// missing.
struct RackCaptureFingerprint {
    // "sha256:<hex>" each, of the canonical JSON of: the rack, its modules, their plug-ins and
    // the cables leaving them; the automation of those; tempo, meters, sample rate and
    // master playrate; the MIDI the Notes modules play in the window and the routes into the
    // rack's In modules.
    std::string rack, automation, timing, inputs;
    bool operator==(const RackCaptureFingerprint&) const = default;
};
struct RackCapture {
    // What the listener turns into the take: "midi" (pitch, gate and velocity ports to
    // notes, a MIDI source) or "audio" (ports.audio's samples, any signal kind, to a mono float
    // WAV media source; music-racks.md#capture). A kind this build does not know is kept and reads
    // unsupported.
    std::string kind = "midi";
    Id rack{Kind::Rack, 0};
    std::map<std::string, std::string> ports;  // role ("pitch", "gate", ...) -> "mo_N.key"
    double fromBeat = 0, beats = 16;
    std::optional<double> quantize;
    std::optional<std::string> notes;  // notation the rack's Notes modules also play
    std::string outputHash;  // midiHash of the notes, or the WAV's file hash, it last wrote
    RackCaptureFingerprint fingerprint;
    bool operator==(const RackCapture&) const = default;
};

// A file that goes through a stretcher with a take's own (stretched_together.h).
struct StretchedFile {
    Id source;
    double offset = 0;  // seconds ahead of the take's own file it is read
    bool operator==(const StretchedFile&) const = default;
};

struct Take {
    std::string name;
    std::optional<Id> source;  // md_* or mi_*; empty = an empty take
    double startOffset = 0.0;  // seconds into audio, beats into MIDI
    double playrate = 1.0;
    bool preservePitch = true;
    double pitch = 0.0;  // semitones
    std::string pitchMode = "signalsmith";
    double gainDb = 0.0, pan = 0.0;
    bool phaseInvert = false;
    ChannelMode channelMode = ChannelMode::Normal;
    std::vector<StretchMarker> stretchMarkers;
    std::optional<Transients> transients;
    std::vector<Id> warpPeers;
    // What it was warped with, but for the files of its own recording (schema 2.33): they have
    // their say in how it sounds also when no take plays them any more.
    std::vector<StretchedFile> warpedWith;
    std::vector<TakeMarker> takeMarkers;
    std::vector<Id> chain;
    // A MIDI take's key and chords and how its notes follow them (schema 2.21). `context` is
    // in context beats, which run with the source: a note's context beat is `contextPhase`
    // plus its unwrapped source beat, modulo `contextPeriod` when there is one. Only an
    // item's MIDI take holds any of the four; a clip's takes and audio takes hold none
    // (model/follow.h has the rules and the readers).
    std::vector<ContextPoint> context;
    std::optional<double> contextPeriod;
    double contextPhase = 0.0;
    ClipFollow follow = ClipFollow::None;
    std::optional<MusicRecipe> music;        // any take may hold one, a clip's included
    std::optional<RackCapture> rackCapture;  // 2.29: never with `music`
};

// The longest audio a project plays, prints or renders: 99 hours at 48 kHz.
inline constexpr std::int64_t kMaxMediaFrames = std::int64_t{1} << 34;
// The events that the repeats of looping MIDI items may add to one track.
inline constexpr std::size_t kMaxRepeatedMidiEvents = 4'000'000;
// The audio of an item that a file has as it sounded. In seconds.
struct PrintedAudio {
    double start = 0, end = 0;  // where it is in the file, on its frames
    double from = 0, to = 0;    // and where the item began and ended, which may be between two
    Id source;
    // As the take had it (Take), and the item.
    double startOffset = 0, playrate = 1;
    bool preservePitch = true;
    double pitch = 0;
    std::string pitchMode = "signalsmith";
    bool loop = false;
    bool fadesIn = false, fadesOut = false;  // and so does the print
    double gainDb = 0;                       // that is in the print, of the take and the item
    // Of audio that is stretched and goes round: how far on from its start it began, all passes
    // counted. The stretch has that phase there.
    std::optional<double> round;
    std::vector<StretchMarker> stretchMarkers = {};  // from `from` on
    bool operator==(const PrintedAudio&) const = default;
};

struct MediaSource {
    std::string path;    // relative to the project's media_dir when inside it
    std::string hash;    // "sha256:<hex>" of the file bytes; empty in older projects
    std::string format;  // "wav", "aiff", "flac", "mp3", "vorbis"
    double sampleRate = 0.0;
    int channels = 0;
    std::int64_t frames = 0;
    // The same in files that were recorded together (schema 2.32): a frame of one was
    // heard at the same moment as that of another, so they are stretched together
    // (stretched_together.h). Empty for a file that is a recording of its own, or
    // kRecordingUnknown. recordings.h names them.
    std::string recording = {};
    // What it is a print of (schema 2.35), by where it begins: the items beside an item that plays
    // it go on into that, as they went on into what was printed (docs/specs/playrate.md#stretch).
    std::vector<PrintedAudio> prints = {};
};
// Of a file of an older project, whose takes with stretch markers sound as they did there
// only if each is stretched from where its item begins (migration.cpp).
inline constexpr std::string_view kRecordingUnknown = "unknown";

struct MidiSource {
    midi::Sequence sequence;
    bool pooled = false;
    // The code's own notes when `sequence` has since been edited by hand (schema 2.25): the
    // base for carrying those edits across a new performance. Provenance only: never played,
    // not part of a recipe's `outputHash`, and the model does not match it to any owner.
    std::optional<midi::Sequence> musicBase = std::nullopt;
};

enum class Isolation : std::uint8_t { Inherit, InProcess, SharedBridge, Dedicated };
enum class PdcMode : std::uint8_t { Compensate, Ignore };
// A note-output plug-in's place on its track's MIDI bus: its output
// replaces what reached it, or is merged with it.
enum class MidiOutputMode : std::uint8_t { Replace, Merge };

struct PluginRef {
    std::string format = "clap";  // clap | vst3 | lv2 | container
    std::string id, name, vendor, version;
    bool operator==(const PluginRef&) const = default;
};

// Which of its track's channels (1-based) a plug-in reads and writes: its
// main input pair, its main output pair, and its sidechain (key) input — a
// detector fed from, say, channels 3/4. Empty: 1/2 in and out, the key from
// key routes only. Each goes on past its first two entries for a plug-in with
// more: a track channel for each channel its main ports and its key have past
// the pair, then in `out` for each of its auxiliary output channels, in order
// (a multi-out instrument's "Kick" on 3/4). 0 leaves one unconnected.
struct PinMap {
    std::vector<int> in, out, key;
    bool empty() const { return in.empty() && out.empty() && key.empty(); }
    bool operator==(const PinMap&) const = default;
};

struct ParamLearn : ControlBinding {
    std::string param;  // a semantic key, or a plain parameter's id
    // Enable only while the effect's track is selected, while its window or
    // editor has the focus, or while one of them shows (a window app; a
    // headless engine has neither, so such a binding waits).
    bool whenSelected = false, whenFocused = false, whenVisible = false;
    bool operator==(const ParamLearn&) const = default;
};

struct FxInstance {
    PluginRef plugin;
    PinMap pins;
    std::string label;
    bool bypass = false, offline = false;
    double wet = 100.0;  // %
    Isolation isolation = Isolation::Inherit;
    int oversampling = 1;  // 1, 2, 4, 8
    bool parallel = false;
    PdcMode pdc = PdcMode::Compensate;
    bool autoBypassOnSilence = false;
    MidiOutputMode midiOutput = MidiOutputMode::Replace;  // plug-ins with note output
    // State: the canonical patch (semantic plugins) or a blob reference plus
    // the last known CLAP values (display/diff only; the blob is authoritative).
    std::optional<json::Value> patch;
    std::optional<std::string> state;  // "sha256:<hex>" into Session::blobs
    std::map<std::uint32_t, double> params;
    // Those of `params` that `state` has at another value, because an envelope or modulation held
    // them there as it was read. A plug-in that loads the state is given them too (2.33).
    std::set<std::uint32_t> displaced;
    std::vector<ParamLearn> learn;  // MIDI learn, one per parameter
    bool operator==(const FxInstance&) const = default;
};

enum class Tap : std::uint8_t { PostFader, PreFader, PreFx };

struct RouteEnd {
    std::optional<Id> track;
    std::optional<Id> fx;  // to only: a plug-in's sidechain input (key), ADR-0020
    std::optional<std::vector<int>> hwChannels;  // hw_input (from) / hw_output (to), 1-based
    std::optional<std::string> midiDevice;  // MIDI input (from) or hardware output (to), by name
    // A rack's module: from an Out module (a channel's record input), to an In
    // module (a send into the rack).
    std::optional<Id> module;
    bool operator==(const RouteEnd&) const = default;
};

struct ChannelMap {
    std::vector<int> from, to;  // 1-based; empty = identity on the first N
    bool operator==(const ChannelMap&) const = default;
};

struct MidiRouting {
    int fromChannel = 0;  // 0 = all
    int toChannel = 0;    // 0 = original
    bool operator==(const MidiRouting&) const = default;
};

// A send follows its source strip's pan unless explicitly positioned.
struct RoutePan {
    std::optional<double> percent;
    RoutePan() = default;
    RoutePan(double value) : percent(value) {}
    double resolve(double stripPan) const { return percent.value_or(stripPan); }
    bool operator==(const RoutePan&) const = default;
};

struct Route {
    RouteEnd from, to;
    Tap tap = Tap::PostFader;
    double volumeDb = 0.0;
    RoutePan pan;
    bool mute = false, phaseInvert = false, mono = false;
    ChannelMap channels;
    std::optional<MidiRouting> midi;  // empty = audio only
    std::vector<ControlLearn> learn;  // MIDI learn, one per control
    bool operator==(const Route&) const = default;
};

enum class EnvMode : std::uint8_t { Read, Touch, Latch, Write };
// Whether moves of the control are written into the envelope while it plays.
constexpr bool writes(EnvMode mode) { return mode != EnvMode::Read; }
enum class PointShape : std::uint8_t { Linear, Square, Slow, FastStart, FastEnd, Bezier };

// The points one envelope may come to, the repeats of its automation items written out.
inline constexpr std::size_t kMaxEnvelopePoints = 1'000'000;
struct EnvPoint {
    double pos = 0.0, value = 0.0;
    PointShape shape = PointShape::Linear;
    double tension = 0.0;
    bool operator==(const EnvPoint&) const = default;
};

struct EnvTarget {
    Id object = kMaster;  // tr_*, sd_*, fx_*, tk_* or a VCA gr_*
    std::string param;    // volume|pan|mute, pitch for takes, playrate on tr_0, or plugin key/id
    bool operator==(const EnvTarget&) const = default;
};
// What the host does around a plug-in, on the FX beside the plug-in's own parameters: how much of
// its output is heard, in percent, and its bypass, on from 0.5.
inline constexpr std::string_view kWetParam = "host.wet", kBypassParam = "host.bypass";
inline bool hostControl(const EnvTarget& t) {
    return t.object.kind == Kind::Fx && (t.param == kWetParam || t.param == kBypassParam);
}

struct Envelope {
    EnvTarget target;
    EnvMode mode = EnvMode::Read;
    bool active = true, armed = false, visible = true;
    Timebase timebase = Timebase::Beats;
    std::vector<EnvPoint> points;  // sorted by pos
    bool operator==(const Envelope&) const = default;
};

// An automation item (gap log #28): a block of envelope on its lane that
// replaces the envelope under its span. Its points are in beats from its
// start over `sourceLength` beats, repeated while `loop` and the item is
// longer; values play as baseline + amplitude x (value - baseline). Items with
// the same `pool` (> 0) share their points and source length: an edit to one
// is an edit to all.
struct AutomationItem {
    Id envelope = kMaster;  // en_*: its lane
    double position = 0.0;  // beats
    double length = 4.0;    // beats
    double sourceLength = 4.0;
    bool loop = true;
    int pool = 0;  // 0: its own points
    std::vector<EnvPoint> points;
    double baseline = 0.0, amplitude = 1.0;
    std::string name;
    std::optional<MusicRecipe> music;  // the item's own: the model does not match it in a pool
};

// --- modular racks (rack.md#in-the-project) ----------------------------------------------

inline constexpr std::size_t kMaxRacks = 1024;
inline constexpr std::size_t kMaxRackModules = 512, kMaxRackCables = 4096;
inline constexpr std::size_t kMaxRackOuts = 32, kMaxRackIns = 32;
inline constexpr double kMaxRackCoordinate = 1e6;

// The host module types the model knows by id (rack.md#host-modules): Out modules feed
// channels, In modules take sends, Plugin modules hold a plug-in instance,
// Notes modules play a track's MIDI.
inline constexpr std::string_view kOutModule = "com.suppleaudio.rack.out";
inline constexpr std::string_view kInModule = "com.suppleaudio.rack.in";
inline constexpr std::string_view kPluginModule = "com.suppleaudio.rack.plugin";
inline constexpr std::string_view kNotesOutModule = "com.suppleaudio.rack.notes-out";
inline constexpr std::string_view kNotesModule = "com.suppleaudio.rack.notes";
// A rack's way out for control signals: inputs in_1.. in_16.
inline constexpr std::string_view kModOutModule = "com.suppleaudio.rack.mod-out";
inline constexpr int kModOutInputs = 16;
inline constexpr std::size_t kMaxRackModOuts = 32;
// Explicit internal latency alignment across up to four paired lanes.
inline constexpr std::string_view kAlignModule = "com.suppleaudio.rack.align";
inline constexpr int kAlignLanes = 4;

// A patching space, homed on a channel.
struct Rack {
    Id track = kMaster;
    std::string name;  // "": its home track's label
    bool operator==(const Rack&) const = default;
};

// A module in a rack: an instance of a module type, by id. Its knobs are
// by key in physical units, as a semantic plug-in's patch: a number, a
// choice's key or a toggle's bool. Only values that differ from the type's
// defaults are kept (commands drop the rest; the model cannot see types).
struct RackModule {
    Id rack{Kind::Rack, 0};
    std::string type, version, label;
    double x = 0.0, y = 0.0;  // its top-left corner, design units
    json::Value params = json::Value::object();
    bool bypass = false;
    std::optional<Id> source;  // Notes: unset uses the home track
    bool sourceOff = false;    // Notes: source "none", device and incoming sends still play
    // Notes: hears the MIDI sends into its source track. Files older than 2.10
    // load with false where such a send exists.
    bool sourceSends = true;
    // Notes: a live MIDI input it always plays, matched as a MIDI route's
    // device (a case-insensitive substring; "": any device).
    std::optional<std::string> device;
    std::optional<Id> fx;  // Plugin: its plug-in instance, in no chain
    std::vector<ParamLearn> learn;
    bool operator==(const RackModule&) const = default;
};

// One end of a cable: "mo_3.out", "mo_4.cutoff", "fx_9.cutoff".
struct CableEnd {
    Id object{Kind::Module, 0};  // mo_* (a port or parameter) or fx_* (a plugin module's)
    std::string key;
    std::string str() const { return object.str() + "." + key; }
    static std::optional<CableEnd> parse(std::string_view text);
    bool operator==(const CableEnd&) const = default;
};

// From an output to an input, or to a parameter by `amount` (in the
// parameter's modulation unit, rack.md#in-the-project).
struct Cable {
    CableEnd from, to;
    std::optional<double> amount;  // exactly when `to` is a parameter
    std::string color;             // a track colour or "#rrggbb"; "": by signal kind
    bool operator==(const Cable&) const = default;
};

// A modulation route (docs/specs/automation.md#modulation): a Mod Out
// input moves a parameter by signal x depth, on top of its base. `target`
// uses the envelope addressing; `depth` is in the target's unit (a
// fraction of a plug-in parameter's range, dB, or percent).
struct ModSource {
    Id module{Kind::Module, 0};  // a Mod Out module
    std::string input;           // in_1 .. in_16
    bool operator==(const ModSource&) const = default;
};
struct Modulation {
    ModSource source;
    EnvTarget target;
    double depth = 0.0;
    bool enabled = true;
    bool lane = true;  // the GUI shows the target's lane
    bool operator==(const Modulation&) const = default;
};
inline constexpr std::size_t kMaxModulations = 4096;

// The clip launcher (docs/specs/launcher.md#scenes-and-clips). A scene is
// a column; a clip is a channel's material for one scene, holding ordinary
// takes. A clip is not an Item: timeline code never sees one.
struct Scene {
    std::string name, color;
    int order = 0;  // the column; distinct across scenes, kept 0 .. n-1
    bool operator==(const Scene&) const = default;
};
// The content window that repeats inside a clip, from its take's start
// offset, in the clip's unit.
struct ClipLoop {
    bool on = false;
    double start = 0.0, length = 0.0;
    bool operator==(const ClipLoop&) const = default;
};
enum class ClipMode : std::uint8_t { Loop, Once };
// Fixed when the clip is made: a take whose source does not match is
// refused, so the unit never changes under a clip.
enum class ClipKind : std::uint8_t { Midi, Audio };
struct Clip {
    Id track = kMaster;  // a channel
    Id scene{Kind::Scene, 0};
    ClipKind kind = ClipKind::Midi;
    std::vector<Id> takes;
    std::optional<Id> activeTake;
    // The clip's period. Its unit, as loop's and its take envelopes', is
    // beats for a MIDI clip and seconds of played take time (source time
    // over the take's playrate) for an audio clip.
    double length = 0.0;
    ClipLoop loop;
    ClipMode mode = ClipMode::Loop;
    std::optional<LaunchQuantize> quantize;  // unset: the project's
    std::string name, color;
    bool mute = false;
    double gainDb = 0.0;
    // Audio clips only (schema 2.22): an item's fades, shaping each pass of
    // the period, in seconds of played time.
    Fade fadeIn, fadeOut;
    // The key and chords the clip was written against: the context track's
    // points with `beat` counted from the clip's start in beats, by beat and
    // then type (key first), each on the 1/960 grid. An audio clip holds at
    // most a key at 0. `follow` other than None needs a MIDI clip with a
    // readable key at 0.
    std::vector<ContextPoint> context;
    ClipFollow follow = ClipFollow::None;
    bool operator==(const Clip&) const = default;
};
inline constexpr std::size_t kMaxScenes = 1024;
inline constexpr std::size_t kMaxClips = 16384;

struct Marker {
    double pos = 0.0;
    Timebase timebase = Timebase::Beats;
    std::string name, color;
};

struct Region {
    double start = 0.0, end = 0.0;
    Timebase timebase = Timebase::Beats;
    std::string name, color;
    bool section = true;  // a section of the song; false: a plain range
};

}  // namespace supple::model

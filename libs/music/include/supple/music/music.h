// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Music code (ADR-0121). All calls are offline, on a private snapshot.
// A Program owns no Lua state and can be rendered more than once.
#pragma once

#include <supple/audio/audio_file.h>
#include <supple/harmony/harmony.h>
#include <supple/json/value.h>
#include <supple/midi/midi.h>
#include <supple/time/timeline.h>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace supple::music {

inline constexpr std::size_t kLiveNodeLimit = 192;
inline constexpr std::uint64_t kWorkLimit = 800000000;
inline constexpr std::string_view kLanguage = "lua/1";
// Bytes of score source, wherever a program's text is checked or stored.
inline constexpr std::size_t kSourceBytes = 65536;
// Frames of input audio, which a sampled instrument keeps as its material.
inline constexpr std::int64_t kMaterialFrames = 12000000;
// The longest Interactive item, and in every profile the longest single
// rendered note or buffer.render. Only the Extended profile below lengthens
// the item; input material (kMaterialFrames) never changes.
inline constexpr std::int64_t kMaxFrames = 12000000;

inline constexpr std::size_t kPartLimit = 4096;  // notes and controls, separately
inline constexpr std::size_t kCurveLimit = 1024;
// Numerical buffers in the score (ADR-0150). Live native memory, the sum of
// charged work units and the number of distinct buffers one program may play,
// counted across all its voices.
inline constexpr std::size_t kBufferBytes = 128 * 1024 * 1024;
inline constexpr std::uint64_t kBufferWork = 600000000;
inline constexpr std::size_t kBufferPlays = 64;
// Lua score evaluation: VM instructions and heap bytes.
inline constexpr std::uint64_t kInstructionLimit = 2000000;
inline constexpr std::size_t kHeapBytes = 8 * 1024 * 1024;

// Execution profiles (docs/specs/music-code.md, "Execution profiles").
// Interactive is the default and the only profile for drawings, stage edits,
// traces, instruments and live voices. Background and Extended are opt-in for
// a cancellable background music.check, music.preview or music.write: they
// change whether a score is accepted, never the samples of one that is. A take
// records its profile and regenerates under it (ADR-0154).
enum class Profile { Interactive, Background, Extended };

struct Budget {
    std::uint64_t instructions;  // Lua VM instructions while the score runs
    std::size_t heapBytes;       // Lua heap
    std::uint64_t renderWork;    // node samples over all events
    std::uint64_t bufferWork;    // buffer work units
    std::size_t bufferBytes;     // live buffer memory, and one operation's scratch
    double seconds;              // longest item in seconds, 0 for no time cap
    std::int64_t frames;         // longest item in frames, at any rate
    // A whole-score render's output, separate send bus and parallel note
    // scratch together, and the share of the parallel scratch within it. Zero
    // leaves both unchecked as they always were for Interactive.
    std::size_t renderBytes, scratchBytes;
    // Bytes reserved from the process-wide pool (kProfilePoolBytes) while
    // the score is evaluated. Zero for Interactive.
    std::size_t compileBytes() const { return renderBytes ? heapBytes + bufferBytes : 0; }
    // The longest item at `sampleRate`: the time cap, then the frame cap.
    std::int64_t maxFrames(double sampleRate) const;
};

inline constexpr std::size_t kMiB = std::size_t{1} << 20;
inline constexpr Budget kInteractiveBudget{
    kInstructionLimit, kHeapBytes, kWorkLimit, kBufferWork, kBufferBytes, 0, kMaxFrames, 0, 0};
// About 100x the Lua, 20x the render work and 4x the buffer memory. One
// core renders roughly 0.5 G node samples a second, and the parallel renderer
// spreads a whole-score render over up to eight helpers.
inline constexpr Budget kBackgroundBudget{200000000,   256 * kMiB,  16000000000,
                                          12000000000, 512 * kMiB,  0,
                                          kMaxFrames,  1280 * kMiB, 256 * kMiB};
// Background, with the item measured in time: 300 seconds at up to 192 kHz
// (57,600,000 frames), and 4x the render work. At higher rates the frame cap
// binds first. Output, sends and scratch stay within 1.25 GiB.
inline constexpr double kExtendedSeconds = 300;
inline constexpr Budget kExtendedBudget{200000000,   256 * kMiB,  64000000000,
                                        12000000000, 512 * kMiB,  kExtendedSeconds,
                                        57600000,    1280 * kMiB, 256 * kMiB};
// Memory that every Background and Extended evaluation and render in the
// process reserves from together: a request that does not fit fails with
// music.busy instead of waiting, and Interactive work never reserves.
inline constexpr std::size_t kProfilePoolBytes = 2560 * kMiB;

const Budget& budgetFor(Profile profile);
std::string_view profileName(Profile profile);
std::optional<Profile> profileNamed(std::string_view name);
struct Automation {
    double minimum, maximum;
    std::string unit;                    // the lane's physical unit
    std::function<double(double)> base;  // underlying value at an item-relative beat
};
struct CurvePoint {
    double beat = 0, value = 0;
    std::string shape = "linear";
    double tension = 0;
    int line = 0;
};

// Original, unedited code output and the subsequent piano-roll performance.
// Borrowed for the duration of compile(). Never exposed to Lua.
struct EditedMidi {
    const midi::Sequence& generated;
    const midi::Sequence& played;
    bool loop = false;  // apply the ambiguity check across the played seam
    // Selected controller lanes the writer explicitly returns to the score.
    std::vector<std::string> codeLanes = {};
};

struct WordTrial {
    std::size_t event;         // zero-based scheduled strike
    std::string word;          // empty plays it without the written word
    bool suggestEdit = false;  // also check a change to the note's literal spelling
};

// A proposed replacement for one token in this exact source. Compilation
// checks its effect on the entire performance, including repeated bars.
struct WordEdit {
    SourceLoc at{};
    std::size_t offset = 0;
    std::string before, after;
    std::vector<std::size_t> events;  // zero-based, including the selected strike
    std::string reason;               // audition only if nonempty
};

struct Context {
    const time::TimeMap& tempo;
    std::function<harmony::Place(double)> placeAt;  // optional, absolute quarter beat
    double sampleRate = 48000;
    double position = 0;  // absolute quarter beats
    double length = 4;    // quarter beats including tails
    int seed = 1;
    std::map<std::string, double> controls;
    bool inspectOnly = false;  // allow a score over the full render budget for profiling and solo
    bool allowInstrumentOnly = false;  // checking or exporting a voice without a phrase
    bool recall = false;  // apply only the overrides matching declared names and ranges
    // One explicitly selected range in source coordinates. Never a path.
    std::shared_ptr<const audio::AudioData> input = {};
    std::function<Result<std::vector<double>>(const audio::AudioData&, double,
                                              const std::function<bool()>&)>
        detectHits = {};
    // Trusted as data only. Ignore saved library settings that no longer fit.
    std::map<std::string, double> defaults = {};
    std::optional<Automation> automation = {};
    std::optional<EditedMidi> edits = {};
    // An independent, unrolled performance. Borrowed only during compile().
    const midi::Sequence* part = nullptr;
    // For a dry audition only. The program cannot observe this substitution.
    std::optional<WordTrial> tryWord = {};
    // The limits this evaluation and the Program's whole-score render use.
    Profile profile = Profile::Interactive;
};

struct Control {
    std::string name;
    double initial, minimum, maximum, value;
    bool signal;
    bool operator==(const Control&) const = default;
};

// A performance can move a knob for one strike. Keep the requested
// amount as well as the value the instrument actually played.
struct Turn {
    std::size_t control;  // index in Score::controls
    double base, amount, value;
    bool clamped;
    bool operator==(const Turn&) const = default;
};

// The vocabulary of a single instrument. The amounts are in the same
// units as direct turns. An empty word plays the plain key.
using Words = std::map<std::string, std::vector<Turn>>;

struct Event {
    double beat, duration;  // relative quarter beats
    int pitch;              // MIDI, 69 for an unpitched emit
    double gain, pan, velocity;
    int line;                      // 1-based source line
    std::string instrument;        // empty for an unnamed expression
    std::int64_t start, end;       // relative frames [start,end), including release
    double cents = 0;              // fine tuning from the nearest MIDI key
    double send = 1;               // amount sent to the shared echo and room
    double offset = 0;             // per-hit time in seconds, available to the offset signal
    int channel = 0;               // MIDI 1..16 only
    bool byHand = false;           // player note, no source line
    int releaseVelocity = 0;       // MIDI 0..127
    int noteIndex = -1;            // zero-based in the resulting piano roll, MIDI only
    double ring = 0;               // extended MIDI gate in quarter beats, zero unless sustained
    std::vector<Turn> turns = {};  // up to eight, in control declaration order
    std::string word = {};         // written name, if any. Playback reads the resolved turns.

    int column = 0;       // first byte of a known phrase token, from 1
    double pressure = 0;  // a test key held at a given pressure
    bool operator==(const Event&) const = default;

    const Turn* turn(std::size_t index) const {
        for (const auto& t : turns)
            if (t.control == index) return &t;
        return nullptr;
    }
};

struct VoiceCost {
    std::string instrument;
    int line = 0, events = 0;
    std::size_t nodes = 0;  // weighted work per frame, including harmonic bands
    std::uint64_t samples = 0;
};
// A computed buffer that at least one voice plays, in order of first use.
// Offline only: a voice that plays one cannot become a live instrument.
struct BufferUse {
    int line = 0;  // the first b:play(position) of this buffer
    std::int64_t frames = 0;
    double sampleRate = 0;
    double peak = 0, rms = 0;
    bool operator==(const BufferUse&) const = default;
};
struct BufferStats {
    std::uint64_t work = 0;       // charged units, at most kBufferWork
    std::size_t created = 0;      // buffers produced, including garbage
    std::size_t peakBytes = 0;    // most native buffer bytes alive at once
    std::size_t collections = 0;  // full collections forced by the memory limit
    bool operator==(const BufferStats&) const = default;
};
// The controller names and grouped lane ids used by part_controls() and the editor.
const char* controlKindName(midi::ControlKind kind);
std::string controllerLane(const midi::Control& point);
struct MidiLane {
    std::string id;  // ch1:cc64, ch2:bend etc. Paired controllers share a lane.
    std::size_t events = 0;
    bool byHand = false, codeChanged = false;
    bool playerChanged = false;  // stays true when explicitly returning this lane to code
    std::size_t playedEvents = 0, codeEvents = 0;
};
struct CarriedMidi {
    midi::Sequence generated;  // the new pure output, before the player's changes
    int removed = 0, added = 0, absorbed = 0, codeNotes = 0;
    bool unchanged = false;  // the result matches the preceding performance
};
// Keyboard response of a named voice. Scheduled events have their own gain
// and articulation. A velocity-sensitive patch may couple these or use one.
struct Keyboard {
    enum class Dynamics { Level, Articulation, Both };
    double gain = .25, articulation = 1.;
    int voices = 8;
    Dynamics dynamics = Dynamics::Both;
    bool pressure = false;  // the instrument reads pressure on each playing key
    bool operator==(const Keyboard&) const = default;
    std::string_view response() const {
        return dynamics == Dynamics::Level          ? "level"
               : dynamics == Dynamics::Articulation ? "articulation"
                                                    : "both";
    }
};

struct Score {
    double sampleRate = 0;
    std::int64_t frames = 0;
    std::vector<Control> controls;
    std::vector<Event> events;
    std::vector<std::string> instruments;
    std::map<std::string, std::size_t> instrumentNodes;
    std::map<std::string, Keyboard> keyboards;
    std::map<std::string, Words> instrumentWords;            // only voices with words
    std::vector<std::string> instrumentMaterial;             // named graphs that read the recording
    std::map<std::string, std::vector<int>> instrumentKeys;  // sparse voices only
    std::optional<midi::Sequence> midi;
    std::optional<CarriedMidi> edits;
    std::vector<MidiLane> midiLanes;
    std::vector<CurvePoint> curve;  // local automation points, mutually exclusive with notes
    std::uint64_t work = 0;
    std::vector<VoiceCost> costs;  // descending node samples
    std::vector<BufferUse> buffers;
    BufferStats bufferStats;
    double master = 1;
    std::optional<int> hitCount;
    std::optional<WordEdit> wordEdit;
    json::Value report = json::Value::object();  // inert snapshots from report()
};

// Versions of the DSP generator that writes an instrument's script
// (ADR-0153). Every emitted byte belongs to one version. New instruments use
// kVoiceGenerator; an installed script is verified by regenerating it with
// the version that wrote it, never by trusting its text. Generator 1 has no
// version line, and later versions put "// Music voice generator N" on the
// line after the include.
inline constexpr int kVoiceGenerator = 1;
inline constexpr int kOldestVoiceGenerator = 1;
// Version of the canonical voice serialization behind Instrument::fingerprint.
inline constexpr std::string_view kVoiceFingerprint = "music-voice-1";

// A stand-alone DSP script with an ID and library name derived from its
// contents. Parameters map control names to stable semantic patch keys.
// Generating source never touches a library or loads a plug-in.
struct Instrument {
    // `id` and `script` name the exact implementation: a digest of `source`,
    // so the same voice written by two generators has two IDs.
    std::string name, id, script, source;
    // Names the voice independently of the generator: a digest of the
    // reachable graph, its knobs, keyboard, keys, words and baked seed,
    // prefixed with kVoiceFingerprint. Equal fingerprints mean the same voice
    // definition, not the same bytes; it never replaces the exact match.
    std::string fingerprint;
    int generator = kVoiceGenerator;  // the version that wrote `source`
    std::map<std::string, std::string> parameters;
    Keyboard keyboard;
    std::optional<int> randomSeed;  // only noise and drift bake the seed into DSP
    bool usesVelocity = false;
    bool usesOffset = false;
    std::vector<int> mappedKeys;  // empty for a chromatic instrument
    // A sample-reading instrument needs this audio on the 'material' property.
    std::shared_ptr<const audio::AudioData> material;
};

namespace detail {
struct Plan;
struct Inspector;
class Reservation;
}  // namespace detail
class Program;

// Bytes of kProfilePoolBytes that stay reserved after the call that took
// them returns, so the audio a write publishes counts against the pool until
// the take is handed off. Copies share one hold, which returns to the pool
// with the last of them. Empty for Interactive work, which never reserves.
class PoolHold {
  public:
    PoolHold() = default;
    std::size_t bytes() const;
    // Returns all but `bytes` to the pool. Copies share the smaller hold.
    void keep(std::size_t bytes);

  private:
    std::shared_ptr<detail::Reservation> share_;
    friend Result<audio::AudioData> render(const Program&, const std::function<bool()>&,
                                           std::size_t, PoolHold&);
};

// An independent strike on a named voice. The keyboard uses the initial
// live patch's level and articulation, without score effects or master.
struct KeyPress {
    int key;
    std::string instrument = {};
    double velocity = 1;
    double hold = .35;  // seconds
    std::string word = {};
    double pressure = 0;
};

class Program {
  public:
    const Score& score() const;

  private:
    std::shared_ptr<const detail::Plan> plan_;
    explicit Program(std::shared_ptr<const detail::Plan> plan) : plan_(std::move(plan)) {}
    friend struct detail::Inspector;
    friend Result<Instrument> instrument(const Program&, std::string_view);
    friend Result<Program> compile(std::string_view, const Context&, const std::function<bool()>&);
    friend Result<audio::AudioData> renderKey(const Program&, const KeyPress&,
                                              const std::function<bool()>&);
    friend Result<audio::AudioData> renderEvent(const Program&, std::size_t,
                                                const std::function<bool()>&);
    friend Result<audio::AudioData> render(const Program&, const std::function<bool()>&);
    friend Result<audio::AudioData> render(const Program&, const std::function<bool()>&,
                                           std::size_t, PoolHold&);
    friend std::size_t renderMemory(const Program&);
    friend Profile profileOf(const Program&);
};

Result<Program> compile(std::string_view source, const Context& context,
                        const std::function<bool()>& cancelled = {});
// An empty name selects the only instrument in the score.
Result<Instrument> instrument(const Program& program, std::string_view name = {});
// For inspecting the metadata of an existing instrument only. Require the
// identical generated script. Do not render test notes on a missing sample.
// Installation always uses instrument() with the actual recording.
// The generator also decides which version must reproduce `installed`, so a
// script from an older supported generator still matches after an upgrade.
Result<Instrument> matchInstrument(const Program& program, std::string_view name,
                                   std::string_view installed);
// The generator version that wrote an installed script, read from its header.
// Fails for text that no supported generator writes, including a newer one.
Result<int> scriptGenerator(std::string_view installed);
// As instrument(), with the probe, but written by the generator that wrote
// `installed`. The caller still requires source == installed byte for byte.
Result<Instrument> regenerateInstrument(const Program& program, std::string_view name,
                                        std::string_view installed);
// Self-contained Lua for the selected live voice. Control decisions are fixed,
// knobs remain playable and sample() uses the separately supplied recording.
// The source declares a local named voice and schedules no phrase.
// An optional keyboard captures the current playing settings of a live patch.
Result<std::string> voiceSource(const Program& program, std::string_view name = {},
                                std::optional<Keyboard> keyboard = {});
// Strike an arbitrary key. No scheduled notes or installed plug-in needed.
Result<audio::AudioData> renderKey(const Program& program, const KeyPress& press,
                                   const std::function<bool()>& cancelled = {});
// Play one dry event from onset to release, retaining its original noise
// stream and articulation. The index is zero-based in score().events.
Result<audio::AudioData> renderEvent(const Program& program, std::size_t index,
                                     const std::function<bool()>& cancelled = {});
// Rendered at the requested level, with no normalization. For a MIDI score a
// fixed reference timbre makes it possible to audition without a plug-in.
Result<audio::AudioData> render(const Program& program,
                                const std::function<bool()>& cancelled = {});
// render() for audio that outlives the call, as a write publishes it. Under a
// profile that reserves render memory it reserves the larger of
// renderMemory(program) and `keepBytes` in one share and hands it to `hold`
// instead of returning it, so the output and what the caller makes of it
// stay charged without being counted twice. Interactive and a failed render
// leave `hold` empty.
Result<audio::AudioData> render(const Program& program, const std::function<bool()>& cancelled,
                                std::size_t keepBytes, PoolHold& hold);
// The most memory render() holds at once: stereo output, a separate stereo
// send bus when the score has one, and the parallel note scratch it may use.
std::size_t renderMemory(const Program& program);
// The profile the program was compiled under, which its render() keeps.
Profile profileOf(const Program& program);

}  // namespace supple::music

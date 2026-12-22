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
// The longest single rendered note or buffer.render, and the longest item a
// command renders without a job.
inline constexpr std::int64_t kMaxFrames = 12000000;

inline constexpr std::size_t kPartLimit = 4096;  // notes and controls, separately
inline constexpr std::size_t kCurveLimit = 1024;
// Numerical buffers in the score (ADR-0150). Live native memory, the sum of
// charged work units and the number of distinct buffers one program may play,
// counted across all its voices.
inline constexpr std::size_t kBufferBytes = 128 * 1024 * 1024;
inline constexpr std::uint64_t kBufferWork = 600000000;
inline constexpr std::size_t kBufferPlays = 64;

inline constexpr std::size_t kMiB = std::size_t{1} << 20;

// What evaluating and rendering one score may use. A command that answers at
// once has the call budget, a cancellable background job (Context::job) the
// job budget. A budget decides only whether a score is accepted, never how it
// sounds.
struct Budget {
    std::uint64_t instructions;  // Lua VM instructions while the score runs
    std::size_t heapBytes;       // Lua heap
    std::uint64_t renderWork;    // node samples over all events
    std::uint64_t bufferWork;    // buffer work units
    std::size_t bufferBytes;     // live buffer memory, and one operation's scratch
    std::int64_t frames;         // longest item at any rate
    // The longest item at `sampleRate`: kMaxFrames or, where `frames` allows
    // more, kJobSeconds.
    std::int64_t maxFrames(double sampleRate) const;
};

inline constexpr Budget kCallBudget{2000000,     8 * kMiB,     kWorkLimit,
                                    kBufferWork, kBufferBytes, kMaxFrames};
// One core renders roughly 0.5 G node samples a second, and a whole score is
// spread over up to eight helpers. The frames are 300 seconds at 192 kHz.
inline constexpr double kJobSeconds = 300;
inline constexpr Budget kJobBudget{200000000,   256 * kMiB, 64000000000,
                                   12000000000, 512 * kMiB, 57600000};
constexpr const Budget& budgetFor(bool job) { return job ? kJobBudget : kCallBudget; }
// The output, send bus, echo and note scratch of one whole-score render.
inline constexpr std::size_t kRenderBytes = 1280 * kMiB;
// Memory shared by every job in the process. A job reserves from it only
// what it needs beyond the call budget, and fails with music.busy instead of
// waiting. Everything within the call budget stays outside it.
inline constexpr std::size_t kJobPoolBytes = 2560 * kMiB;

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
    // A background job: the job budget instead of the call budget.
    bool job = false;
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
    // Accepted only by the job budget: its evaluation or, for audio, its
    // render goes past the call budget.
    bool needsJob = false;
    json::Value report = json::Value::object();  // inert snapshots from report()
};

// A stand-alone DSP script with an ID and library name derived from its
// contents. Parameters map control names to stable semantic patch keys.
// Generating source never touches a library or loads a plug-in.
struct Instrument {
    // `id` and `script` hold a digest of `source`, so they name its exact bytes.
    std::string name, id, script, source;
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

// Bytes of kJobPoolBytes that stay reserved after the call that took them
// returns, so the audio a write publishes counts against the pool until the
// take is handed off. Copies share one hold, which returns to the pool with
// the last of them. Empty for a render within the call budget.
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
    friend std::optional<Error> renderRefusal(const Program&, bool);
};

Result<Program> compile(std::string_view source, const Context& context,
                        const std::function<bool()>& cancelled = {});
// An empty name selects the only instrument in the score.
Result<Instrument> instrument(const Program& program, std::string_view name = {});
// For inspecting the metadata of an existing instrument only. Require the
// identical generated script. Do not render test notes on a missing sample.
// Installation always uses instrument() with the actual recording.
Result<Instrument> matchInstrument(const Program& program, std::string_view name,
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
// render() for audio that outlives the call, as a write publishes it. Past
// the call budget it reserves the larger of renderMemory(program) and
// `keepBytes` in one share and hands it to `hold` instead of returning it, so
// the output and what the caller makes of it stay charged without being
// counted twice. A smaller or a failed render leaves `hold` empty.
Result<audio::AudioData> render(const Program& program, const std::function<bool()>& cancelled,
                                std::size_t keepBytes, PoolHold& hold);
// The most memory render() holds at once: stereo output, a separate stereo
// send bus when the score has one, and the parallel note scratch it may use.
std::size_t renderMemory(const Program& program);
// Why render() refuses the program within the job budget or the call budget:
// its length, its work, its memory, or nothing to play.
std::optional<Error> renderRefusal(const Program& program, bool job);

}  // namespace supple::music

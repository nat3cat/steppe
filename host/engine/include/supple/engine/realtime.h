// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The real-time engine (spec: docs/specs/engine.md §1.6, §2.3): plays a
// session through an audio backend. The main thread compiles a session
// version into a plan and hands it to the audio thread (RtHandoff); the audio
// thread adopts it at the next cycle, starts processing new plugin instances
// and stops removed ones; retired plans and unused instances are freed on the
// main thread (service()). Transport commands travel on a wait-free queue.
//
// Anticipative nodes render ahead; callback-owned nodes use a separate live
// fork-join pool (ADR-0024). Output is bit-identical to the offline renderer for
// block-size-invariant plugins; it lags the render position by the plan's
// output latency (the transport reports the render position).
#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <climits>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "supple/audio/audio_file.h"
#include "supple/base/handoff.h"
#include "supple/base/main_thread_wake.h"
#include "supple/base/rt.h"
#include "supple/base/spsc.h"
#include "supple/base/thread.h"
#include "supple/engine/midi_ports.h"
#include "supple/engine/offline.h"
#include "supple/engine/sync.h"

namespace supple::engine {

namespace detail {
struct Plan;
struct PlayedRateClock;
class BufferPool;
struct ChunkRing;
class SyncRuntime;
class Workers;
class LiveWorkers;
class Recorder;
class HardwareMidiRuntime;
class DeadlineStats;
class DeviceSmoother;
}  // namespace detail

// ADR-0107: Engine checks, in Debug builds without RealtimeSanitizer, that
// each group of its state is touched only by the thread that owns it
// (Engine::checkOwner). Release and rtsan builds compile the checks out.
#if !defined(NDEBUG) && !defined(SUPPLE_RTSAN_ENABLED)
#define SUPPLE_ENGINE_OWNER_CHECKS 1
#else
#define SUPPLE_ENGINE_OWNER_CHECKS 0
#endif

// The executors (ADR-0107): which one runs a plan, the nodes it runs, and
// the two sides of the launch exchange. Here rather than in plan.h, which
// includes this header, so that Engine's declarations use them too. The
// values are fixed: atomics shared between threads hold them as the
// integers they had before these types (pinned below).
enum class Executor : std::uint8_t {
    Callback,  // in-callback (not anticipative): every node, on the device thread
    Renderer,  // anticipative: the rendered nodes, on the renderer thread
    Live,      // anticipative, a split plan's live region, on the device thread
};
// The nodes an executor runs, by Node::live: all of them, the rendered ones
// or the live ones.
enum class NodeClass : std::int8_t { All = -1, Rendered = 0, Live = 1 };
constexpr NodeClass nodeClass(Executor e) noexcept {
    return e == Executor::Callback   ? NodeClass::All
           : e == Executor::Renderer ? NodeClass::Rendered
                                     : NodeClass::Live;
}
// Whether a node, live or not, is one of class `c`.
constexpr bool inClass(NodeClass c, bool live) noexcept {
    return c == NodeClass::All || live == (c == NodeClass::Live);
}
// Executors as bits of a launch slot (Engine::LaunchSlot::done, required,
// left): bit 0 the renderer, bit 1 the device callback's live side; the
// in-callback executor is both.
struct ExecutorMask {
    std::uint8_t bits = 0;
    friend constexpr ExecutorMask operator|(ExecutorMask a, ExecutorMask b) noexcept {
        return {static_cast<std::uint8_t>(a.bits | b.bits)};
    }
    friend constexpr ExecutorMask operator&(ExecutorMask a, ExecutorMask b) noexcept {
        return {static_cast<std::uint8_t>(a.bits & b.bits)};
    }
    // Every executor of `m` is in this mask.
    constexpr bool contains(ExecutorMask m) const noexcept { return (bits & m.bits) == m.bits; }
    friend constexpr bool operator==(ExecutorMask, ExecutorMask) noexcept = default;
};
inline constexpr ExecutorMask kRendererBit{1}, kLiveBit{2}, kBothBits{3};
// An ExecutorMask in one atomic byte, with the operations the slots use.
struct AtomicExecutorMask {
    std::atomic<std::uint8_t> bits{0};
    ExecutorMask load(std::memory_order order = std::memory_order_seq_cst) const noexcept {
        return {bits.load(order)};
    }
    void store(ExecutorMask m, std::memory_order order = std::memory_order_seq_cst) noexcept {
        bits.store(m.bits, order);
    }
    // The mask before.
    ExecutorMask fetchOr(ExecutorMask m,
                         std::memory_order order = std::memory_order_seq_cst) noexcept {
        return {bits.fetch_or(m.bits, order)};
    }
};
// The two sides of the launch exchange: the renderer, and the device
// callback (its in-callback executor or its live region).
enum class Side : std::uint8_t { Renderer = 0, Callback = 1 };
// One T per side, indexed by Side.
template <class T>
struct PerSide {
    std::array<T, 2> v{};
    constexpr T& operator[](Side s) noexcept { return v[static_cast<std::size_t>(s)]; }
    constexpr const T& operator[](Side s) const noexcept { return v[static_cast<std::size_t>(s)]; }
    constexpr auto begin() noexcept { return v.begin(); }
    constexpr auto end() noexcept { return v.end(); }
    constexpr auto begin() const noexcept { return v.begin(); }
    constexpr auto end() const noexcept { return v.end(); }
};
// The values before these types (ADR-0107 step 1): -1/0/1 classes, 1/2/3
// masks in a one-byte atomic, sides 0 and 1.
static_assert(static_cast<int>(NodeClass::All) == -1 &&
              static_cast<int>(NodeClass::Rendered) == 0 && static_cast<int>(NodeClass::Live) == 1);
static_assert(nodeClass(Executor::Callback) == NodeClass::All &&
              nodeClass(Executor::Renderer) == NodeClass::Rendered &&
              nodeClass(Executor::Live) == NodeClass::Live);
static_assert(kRendererBit.bits == 1 && kLiveBit.bits == 2 && kBothBits.bits == 3 &&
              (kRendererBit | kLiveBit) == kBothBits);
static_assert(sizeof(AtomicExecutorMask) == sizeof(std::atomic<std::uint8_t>) &&
              alignof(AtomicExecutorMask) == alignof(std::atomic<std::uint8_t>) &&
              std::atomic<std::uint8_t>::is_always_lock_free);
static_assert(static_cast<int>(Side::Renderer) == 0 && static_cast<int>(Side::Callback) == 1);
static_assert(sizeof(PerSide<std::uint64_t>) == sizeof(std::array<std::uint64_t, 2>));

class MeterBank;  // meters.h: per-strip peak/RMS telemetry (P5.3c)

// Recording (ADR-0014): one armed track's input.
struct RecordTarget {
    model::Id track;
    std::vector<int> inputs;  // device input channels, 0-based (one per file channel)
    std::filesystem::path file;
    // MIDI instead of audio (ADR-0016): which device events it records.
    struct Midi {
        std::uint64_t ports = 0;
        int fromChannel = 0, toChannel = 0;
        // Include Note Out routes, on the destination's musical input clock.
        // startRecording resolves its shift from the loaded plan.
        bool routed = false;
        std::int64_t shift = 0;
    };
    std::optional<Midi> midi;
    // A master's output instead of device input (ADR-0057): two channels,
    // the master's mix before its own items. startRecording sets
    // `outputShift`, the master's timeline shift where that mix is produced.
    bool output = false;
    std::int64_t outputShift = 0;
    // A rack's Out instead of device channels: stereo input, before items
    // and inserts, after input FX. outputShift is its input clock + input FX.
    bool rackInput = false;
};

// A master recording its output (ADR-0057): its own items do not play
// within [startSeconds, endSeconds) (the punch range), or anywhere when
// `everywhere`, so what is heard there is what is recorded.
struct RecordingMaster {
    model::Id master;
    bool everywhere = true;
    double startSeconds = 0, endSeconds = 0;
};

// A recorded MIDI message, where it was heard, and in which run (loop pass).
struct RecordedMidiEvent {
    std::int64_t timeline = 0;
    std::uint32_t run = 0;
    std::uint8_t bytes[3] = {0, 0, 0};
    // Note Out's stable route/voice address; device messages retain -1.
    model::Id route = {};
    int voice = -1;
};

// A contiguous run of a recording on the timeline (ADR-0015): a loop wrap
// starts a new one. Frames from `fileFrame` on were heard at `timeline` on.
struct RecordedSegment {
    std::int64_t fileFrame = 0;
    std::int64_t timeline = 0;
};

// A writer-thread failure, consumed by the model before recording stops.
struct RecordingError {
    model::Id track;
    std::filesystem::path file;
    Error error;
};

// Punch placement in recording sample-rate frames, independent of later transport.
struct RecordedPunch {
    bool enabled = false;
    std::int64_t start = 0, end = 0;
    bool operator==(const RecordedPunch&) const = default;
};

struct RecordedTake {
    model::Id track;
    std::filesystem::path file;
    // Optional known digest (e.g. a recovered take). stopRecording leaves it
    // empty: EngineApp hashes closed audio files in a background job.
    std::string hash;
    std::filesystem::path journal;  // owned audio placement journal, retired after save
    std::int64_t startSample = 0;   // timeline sample of the file's first frame (may be < 0)
    std::int64_t frames = 0;
    // The runs, in file order; the first is {0, startSample}. More than one:
    // loop passes (`loop` is the loop they were recorded in), or runs split
    // by seeks while no loop was active (`loop` is then [0, 0]).
    std::vector<RecordedSegment> segments;
    struct {
        std::int64_t start = 0, end = 0;
    } loop;
    std::uint64_t overflowFrames = 0;  // input lost because the disk fell behind
    std::string error;                 // first file/sidecar error of this target, if any
    std::optional<Error> failure;      // structured first error, including stop/close failures
    std::vector<Error> warnings;       // e.g. recording.loop_runs_full; retained passes are usable
    double sampleRate = 0;             // of the file and of startSample (the engine's rate)
    // MIDI (ADR-0016): no file; `frames` is the length recorded, `segments`
    // the runs, the events in time order.
    std::optional<RecordedPunch> punch = {};  // authoritative when present
    bool isMidi = false;
    std::vector<RecordedMidiEvent> midi;
};

struct BackendConfig {
    double sampleRate = 48000.0;
    std::uint32_t blockSize = 256;
    std::uint32_t inputs = 0, outputs = 2;
    bool midiInputs = false;   // open the device's MIDI inputs too (ADR-0016)
    bool midiOutputs = false;  // open hardware MIDI destinations (ADR-0069)
};

// A file audition (ADR-0094): decoded audio at the device's rate, played on
// outputs 1/2 after the project's output and outside it. Immutable once
// published. `right` empty: mono, played on both. `loop`: its first frame
// follows its last until a stop or a replacement; otherwise it plays once.
struct AuditionVoice {
    std::vector<float> left, right;
    bool loop = false;
    std::size_t frames() const { return left.size(); }
};
// What the callback plays (Engine::auditionState): the voice's serial (0:
// none) and its frame (within one cycle of a loop), and the serial of the last
// request it took (a voice published and not yet taken is newer).
struct AuditionState {
    std::uint64_t serial = 0;
    bool playing = false;
    std::int64_t position = 0;
    std::uint64_t taken = 0;
};

// A short MIDI message from a device input during one callback (ADR-0016).
struct MidiInputEvent {
    std::uint32_t frame = 0;  // within the callback's frames
    std::uint16_t port = 0;   // index into Backend::midiPorts()
    std::uint8_t size = 0;    // 1..3
    std::uint8_t bytes[3] = {0, 0, 0};
};
inline constexpr std::size_t kMaxMidiInputEvents = 1024;  // per callback

// Hardware output, relative to the current engine callback (ADR-0069).
// Complete MIDI 1.0 messages, including system common/realtime and bounded SysEx.
struct MidiOutputEvent {
    std::uint32_t frame = 0;
    std::uint16_t port = 0;  // index into midiOutputPorts()
    std::uint8_t size = 0;   // 1..10, no running status
    std::uint8_t bytes[10]{};
};
inline constexpr std::size_t kMaxMidiOutputEvents = 1024;  // per device period
// Of a period's output events, what only releases and resets may use: note
// streams and clock or MTC stop short of it, so a stop's whole-port
// all-notes-off always fits (16 channels x CC64 + CC123 x 16 ports).
inline constexpr std::size_t kMidiReleaseReserve = 512;
namespace detail {
// Fixed callback staging shared by all backends. Stable frame order at flush.
class MidiOutputCycle {
  public:
    void begin(std::uint32_t frames, std::size_t ports) SUPPLE_RT;
    void chunk(std::uint32_t offset, std::uint32_t frames) SUPPLE_RT;
    bool write(const MidiOutputEvent&) SUPPLE_RT;
    std::size_t size() const SUPPLE_RT { return count_; }  // written this period
    std::span<const MidiOutputEvent> sorted() SUPPLE_RT;
    void drop(std::uint64_t count = 1) SUPPLE_RT {
        dropped_.fetch_add(count, std::memory_order_relaxed);
    }
    std::uint64_t dropped() const { return dropped_.load(std::memory_order_relaxed); }
    void reset() {
        dropped_.store(0);
        begin(0, 0);
    }

  private:
    std::array<MidiOutputEvent, kMaxMidiOutputEvents> events_{}, scratch_{};
    std::size_t count_ = 0, ports_ = 0;
    std::uint32_t offset_ = 0, frames_ = 0;
    std::atomic<std::uint64_t> dropped_{0};
};
}  // namespace detail

// Expected byte length of a MIDI 1.0 channel voice message (0x80..0xEF), or 0.
inline constexpr std::uint8_t channelMidiSize(std::uint8_t status) noexcept SUPPLE_RT {
    if (status < 0x80 || status >= 0xf0) return 0;
    return (status & 0xe0) == 0xc0 ? 2 : 3;
}
namespace detail {
// Whether `bytes[0..size)` is a complete, well-formed MIDI 1.0 channel voice
// message with 7-bit data bytes.
inline bool validChannelMidi(const std::uint8_t* bytes, std::size_t size) noexcept SUPPLE_RT {
    if (!bytes || size == 0) return false;
    const std::uint8_t expected = channelMidiSize(bytes[0]);
    if (expected == 0 || size != expected) return false;
    for (std::uint8_t i = 1; i < expected; ++i)
        if (bytes[i] >= 0x80) return false;
    return true;
}
inline bool validMidiInput(const MidiInputEvent& e) noexcept SUPPLE_RT {
    return e.size <= 3 && validChannelMidi(e.bytes, e.size);
}
}  // namespace detail

// Whether a device event passes a MIDI route: its port is in `ports` (bit
// per Backend::midiPorts() index) and its channel matches `fromChannel`
// (1-based, 0: any). `out` gets the message with its channel set to
// `toChannel` (0: kept). Only valid channel messages pass.
inline bool routeMidi(const MidiInputEvent& e, std::uint64_t ports, int fromChannel, int toChannel,
                      std::uint8_t out[3]) SUPPLE_RT {
    if (!detail::validMidiInput(e) || e.port >= 64 || ((ports >> e.port) & 1u) == 0) return false;
    const std::uint8_t status = e.bytes[0];
    const int ch = status & 0x0f;
    if (fromChannel > 0 && ch != fromChannel - 1) return false;
    out[0] =
        static_cast<std::uint8_t>((status & 0xf0) | (toChannel > 0 ? (toChannel - 1) & 0x0f : ch));
    out[1] = e.bytes[1];
    out[2] = e.size > 2 ? e.bytes[2] : 0;
    return true;
}
// A sync message from a device input (ADR-0071): Clock (F8), Start (FA),
// Continue (FB), Stop (FC), Song Position (F2 lsb msb), an MTC quarter
// frame (F1 dd) or an MTC full frame (F0 7F <id> 01 01 hh mm ss ff F7).
// Backends deliver them beside the channel messages of midiInput(), which
// keeps its contract.
struct SyncMidiEvent {
    std::uint32_t frame = 0;  // within the callback's frames
    std::uint16_t port = 0;   // index into Backend::midiPorts()
    std::uint8_t size = 0;    // 1..10
    std::array<std::uint8_t, 10> bytes{};
};
inline constexpr std::size_t kMaxSyncMidiEvents = 512;  // per callback
// The size of the sync message `bytes` starts with, or 0 when it is not one
// (a full frame needs all ten bytes in place). `size` bytes are readable.
inline std::size_t syncMidiSize(const std::uint8_t* bytes, std::size_t size) SUPPLE_RT {
    if (!bytes || size == 0) return 0;
    switch (bytes[0]) {
        case 0xF8:
        case 0xFA:
        case 0xFB:
        case 0xFC:
            return 1;
        case 0xF1:
            return size >= 2 && bytes[1] < 0x80 ? 2 : 0;
        case 0xF2:
            return size >= 3 && bytes[1] < 0x80 && bytes[2] < 0x80 ? 3 : 0;
        case 0xF0:
            return size >= 10 && bytes[1] == 0x7F && bytes[2] < 0x80 && bytes[3] == 0x01 &&
                           bytes[4] == 0x01 && bytes[5] < 0x80 && bytes[6] < 0x80 &&
                           bytes[7] < 0x80 && bytes[8] < 0x80 && bytes[9] == 0xF7
                       ? 10
                       : 0;
        default:
            return 0;
    }
}
// A device's control message for MIDI learn (ADR-0027): a note, a CC, a
// program change or a pitch bend, as heard, in arrival order.
struct ControlMidiEvent {
    std::uint16_t port = 0;  // index into Backend::midiPorts()
    std::uint8_t bytes[3] = {0, 0, 0};
};
// Note off/on, CC, program change and pitch bend; not aftertouch or system.
inline bool isControlMidi(std::uint8_t status) {
    const std::uint8_t kind = status & 0xf0;
    return kind == 0x80 || kind == 0x90 || kind == 0xb0 || kind == 0xc0 || kind == 0xe0;
}

// The ports a route's device name selects: a case-insensitive substring of
// the port name; "" or "*" selects every port.
std::uint64_t midiPortMask(const std::vector<std::string>& ports, std::string_view device);

// A native MIDI input that could not be opened. Owner thread only.
struct MidiInputWarning {
    std::string device;
    std::int64_t osError = 0;
    std::string message;
    std::string hint = "close the other application and restart the engine";
};

// What a running backend reports (for engine.status).
struct BackendStatus {
    std::uint32_t period = 0;         // the device's period, in frames
    std::uint64_t xruns = 0;          // reported by the device
    std::uint32_t outputLatency = 0;  // frames from the backend's outputs to the device
    std::uint32_t inputLatency = 0;   // frames from the device to the backend's inputs
    bool restartNeeded = false;       // the device's rate changed or it went away
    std::string_view restartReason;   // why, for engine.restarting (may be empty)
    bool midiDevicesChanged = false;  // advisory only; audio keeps running
};

// The device callback against its deadline since the engine started
// (engine.status `deadline`). A quantum is a callback with frames (a backend
// may split its period into several); its budget is its frames over the
// device rate. Apart from xruns, which the device reports.
struct DeadlineReport {
    std::uint64_t quanta = 0;
    std::uint64_t overBudget = 0;  // quanta that took longer than their budget
    // Elapsed over budget at the 99th percentile (nearest rank), rounded up
    // to 1 %; 2 stands for twice the budget or more. 0 before any quantum.
    double p99Load = 0;
    double maxUs = 0;             // the longest quantum
    std::uint64_t oversize = 0;   // callbacks longer than the plan's block: played silent
    std::uint64_t nonfinite = 0;  // NaN or infinite output samples played as 0
};

// Whether the live helpers joined the device's audio workgroup (macOS
// CoreAudio; ADR-0038). `state`: "none" (no workgroup applies: other platforms,
// JACK, dummy), "ready" (found, no helper joined), "joined" (every helper that
// tried), "partial", "failed" (lookup refused or every join refused).
struct WorkgroupStatus {
    std::string state = "none";
    std::uint32_t joined = 0;  // helper threads currently in the workgroup
    std::uint32_t failed = 0;  // helper joins refused since start
    std::int64_t osError = 0;  // the last refusal's OS error, 0 if none
    std::string message, hint;
};

// Main-thread view at startup. The helper handles are borrowed in wake order
// for placeLiveThreads only. Linux also supplies the thread observed in the
// device's own callback.
struct LiveThreads {
    using Handle = std::thread::native_handle_type;
    Handle callback{};
    std::span<const Handle> helpers{};
    bool automatic = true;
};

// Applied CPU placement, independent of the scheduling priority. The preferred
// live helpers exclude the callback and can be fewer than the available pool.
struct CpuPlacement {
    enum class Method { System, Hybrid, Ideal, Workgroup };
    Method method = Method::System;
    std::int64_t preferredLiveHelpers = 0;
};

// An audio device driver. The callback runs on the backend's audio thread.
// Contract for stop(): after the last audio cycle and before stop() returns,
// the backend calls the callback once more with frames == 0 on its audio
// thread (a Manual driver: on the caller, which is its audio thread), so the
// engine can stop every plugin where CLAP requires it.
class Backend {
  public:
    using Callback =
        std::function<void(const float* const* in, float* const* out, std::uint32_t frames)>;
    virtual ~Backend() = default;
    // Install before start; relay outlives stop/close. Default backends have no
    // asynchronous status producers. Null detaches after stop/close.
    virtual void setMainThreadWake(MainThreadWake*) {}
    virtual Status start(const BackendConfig& config, Callback callback) = 0;
    virtual void stop() = 0;
    virtual BackendConfig config() const = 0;
    virtual std::string name() const = 0;
    // True when callbacks run on a thread of the backend's own (a device);
    // false for a backend driven by its caller.
    virtual bool ownsThread() const = 0;
    // Native device helpers apply scheduling on their own thread before work.
    // Setup/cleanup are non-RT; the backend outlives all owned thread joins.
    virtual bool nativeThreadPolicy() const { return false; }
    virtual Status prepareCurrentThread(bool) { return okStatus(); }
    virtual void releaseCurrentThread() {}
    // Audio workgroup membership of the live helpers; reads atomics.
    virtual WorkgroupStatus workgroup() const { return {}; }
    // Main thread after start(), before live jobs: configure an idle helper.
    // Normal/dummy backends keep normal scheduling. RT backends MUST override
    // this and refuse unsafe scheduling/capacity (engine then runs serially).
    virtual unsigned liveThreadCapacity() const { return 64; }
    // Once per start after setting live priorities and before publishing any job.
    // Unsupported placement leaves the system policy intact. An error means
    // the live pool is no longer safe to publish and must be discarded.
    virtual Result<CpuPlacement> placeLiveThreads(const LiveThreads&) { return CpuPlacement{}; }
    virtual Status prepareLiveThread(std::thread::native_handle_type) {
        return Error("engine.live_threads", "backend does not support live helper scheduling", {},
                     "use Audio processing threads Limit 1 or a backend supporting live helpers");
    }
    // Main thread after start(): the device callback thread's scheduling, from
    // which the engine derives its background threads' (engine.md §2.2). None
    // when the backend cannot tell (a manual driver's callback is its caller).
    virtual ThreadPolicy callbackPolicy() { return {}; }
    virtual BackendStatus status() const { return {config().blockSize, 0, 0, 0, false, {}}; }
    // MIDI (ADR-0016). Inside the callback only: this cycle's device events,
    // sorted by frame (at most kMaxMidiInputEvents; more are dropped).
    virtual std::span<const MidiInputEvent> midiInput() const { return {}; }
    // Inside the callback only: this cycle's sync messages (ADR-0071), sorted
    // by frame, from every port (at most kMaxSyncMidiEvents; more are dropped,
    // and counted in midiDropped() where the backend reports drops).
    virtual std::span<const SyncMidiEvent> syncMidi() const { return {}; }
    virtual std::uint64_t midiDropped() const { return 0; }
    // The MIDI input ports, named after their devices (fixed while running).
    virtual std::vector<std::string> midiPorts() const { return {}; }
    virtual std::vector<MidiInputWarning> midiWarnings() const { return {}; }
    // Output writes are callback-only, bounded and allocation-free. False
    // counts a rejected event; accepted events may still be lost downstream.
    virtual bool writeMidi(const MidiOutputEvent&) SUPPLE_RT { return false; }
    // Events accepted so far this device period, by every writer (routed
    // MIDI, clock and MTC), for the shared release reserve.
    virtual std::size_t midiOutputUsed() const SUPPLE_RT { return 0; }
    virtual std::vector<std::string> midiOutputPorts() const { return {}; }
    virtual std::uint64_t midiOutDropped() const { return 0; }
    // Loss after callback acceptance, attributed to an output port.
    virtual std::uint64_t midiOutAsyncDropped(std::size_t) const { return 0; }
    virtual std::vector<MidiInputWarning> midiOutputWarnings() const { return {}; }
    // Audio output latency minus MIDI port latency, in frames (signed).
    // At equal cycle frames, positive means MIDI leaves earlier than audio.
    // Routing must DELAY MIDI by this plus the user's offset to align it.
    // Backends do not apply this compensation implicitly. Owner thread only.
    virtual std::vector<std::int64_t> midiOutputLatency() const { return {}; }
    // What each audio input channel is connected to (index 0 = channel 1;
    // "" when unconnected), fixed while running. Main thread.
    virtual std::vector<std::string> inputNames() const { return {}; }
    // What each audio output channel is connected to, likewise (ADR-0056).
    virtual std::vector<std::string> outputNames() const { return {}; }
};

// No device. `Manual` runs cycles on the caller's thread (deterministic
// tests); `Thread` runs them on its own thread, paced like a device or free.
// Either can capture the output.
class DummyBackend : public Backend {
  public:
    enum class Mode { Manual, Thread };
    struct Options {
        Mode mode = Mode::Manual;
        bool paced = false;              // Thread mode: sleep one block period per cycle
        std::int64_t captureFrames = 0;  // frames of output to keep
        // Tests: the rate start() grants, as a device may, instead of the
        // one requested (0: the requested rate).
        double grantedRate = 0;
        // Tests: fills the input channels before each cycle (on the audio
        // thread; `frame` counts input frames since start). Null: silence.
        std::function<void(float* const* in, std::uint32_t channels, std::uint32_t frames,
                           std::int64_t frame)>
            input;
        // Tests: MIDI input ports and the events of each cycle (appended to
        // `events`, frames within the cycle; `frame` as for `input`).
        std::vector<std::string> midiOutputPorts;
        std::vector<std::int64_t> midiOutputLatency;
        // Captured events use absolute frames since start. Fixed capacity
        // chosen before start; overflow counts as output drops.
        std::size_t midiCaptureEvents = 65536;
        std::vector<std::string> midiPorts;
        std::function<void(std::vector<MidiInputEvent>& events, std::uint32_t frames,
                           std::int64_t frame)>
            midi;
        // Tests: the sync messages of each cycle (ADR-0071), likewise.
        std::function<void(std::vector<SyncMidiEvent>& events, std::uint32_t frames,
                           std::int64_t frame)>
            sync;
    };
    explicit DummyBackend(Options options);
    ~DummyBackend() override;

    Status start(const BackendConfig& config, Callback callback) override;
    void stop() override;
    BackendConfig config() const override { return config_; }
    std::string name() const override { return "dummy"; }
    bool ownsThread() const override { return options_.mode == Mode::Thread; }
    Status prepareLiveThread(std::thread::native_handle_type) override { return okStatus(); }
    ThreadPolicy callbackPolicy() override;  // Thread mode: its thread's
    std::span<const MidiInputEvent> midiInput() const override { return midi_; }
    std::span<const SyncMidiEvent> syncMidi() const override { return sync_; }
    std::uint64_t midiDropped() const override {
        return midiDropped_.load(std::memory_order_relaxed);
    }
    std::vector<std::string> midiPorts() const override { return options_.midiPorts; }

    bool writeMidi(const MidiOutputEvent& event) SUPPLE_RT override {
        return midiOutput_.write(event);
    }
    std::size_t midiOutputUsed() const SUPPLE_RT override { return midiOutput_.size(); }
    std::vector<std::string> midiOutputPorts() const override;
    std::vector<std::int64_t> midiOutputLatency() const override;
    std::uint64_t midiOutDropped() const override { return midiOutput_.dropped(); }
    std::uint64_t midiOutAsyncDropped(std::size_t port) const override {
        return port < 16 ? midiAsyncDrops_[port].load() : 0;
    }
    struct CapturedMidi {
        std::int64_t frame = 0;
        MidiOutputEvent event;
    };
    std::span<const CapturedMidi> midiCapture() const { return midiCapture_; }  // after run/stop

    void run(std::int64_t cycles);  // Manual mode: run cycles now, on this thread
    std::int64_t cycles() const { return cycles_.load(); }
    // Tests: the device changed, as a backend reports it (status() asks for
    // a restart until the next start()); the next `n` starts fail, as a
    // device that will not open; the rate later starts grant.
    void requestRestart(std::string reason);
    void failStarts(int n) { failStarts_ = n; }
    // Tests: runs at each start(), before it opens (a device slow to answer:
    // the test moves its clock there).
    void onStart(std::function<void()> hook) { onStart_ = std::move(hook); }
    void grantRate(double rate) { options_.grantedRate = rate; }
    BackendStatus status() const override;
    // Every output channel; read after stop() / run().
    const audio::AudioData& capture() const { return capture_; }

  private:
    detail::MidiOutputCycle midiOutput_;
    std::vector<CapturedMidi> midiCapture_;
    void captureMidi();  // this callback's MIDI output, into midiCapture_
    std::array<std::atomic<std::uint64_t>, 16> midiAsyncDrops_{};
    std::vector<MidiInputEvent> midi_, midiScratch_;  // this cycle's (preallocated)
    std::vector<SyncMidiEvent> sync_, syncScratch_;   // likewise
    std::atomic<std::uint64_t> midiDropped_{0};
    void cycle();
    void finishMidi();
    Options options_;
    BackendConfig config_;
    Callback callback_;
    std::atomic<bool> restartNeeded_{false};
    std::string restartReason_;
    int failStarts_ = 0;
    std::function<void()> onStart_;
    std::thread thread_;
    std::atomic<bool> running_{false};
    std::atomic<std::int64_t> cycles_{0};
    std::vector<std::vector<float>> outputs_;  // config.outputs channels
    std::vector<float*> outPtrs_;
    std::vector<std::vector<float>> inputs_;
    std::vector<float*> inPtrs_;
    std::int64_t inputFrame_ = 0;
    audio::AudioData capture_;
    std::int64_t captured_ = 0;
};

// The transport's loop (ADR-0015), in plan samples.
struct LoopRange {
    std::int64_t start = 0, end = 0;
    bool on = false;
    bool active() const { return on && end > start; }
    // Frames of [pos, pos + n) before the loop end (n when it is not crossed;
    // a block starting at or past the end never wraps).
    std::uint32_t until(std::int64_t pos, std::uint32_t n) const {
        return active() && pos < end && pos + n > end ? static_cast<std::uint32_t>(end - pos) : n;
    }
    // After frames [from, to): where playback continues.
    std::int64_t next(std::int64_t from, std::int64_t to) const {
        return active() && from < end && to == end ? start : to;
    }
};

struct TransportState {
    bool playing = false;
    bool countingIn = false;  // playing, but the count-in still holds the position
    std::int64_t sample = 0;  // render position
    double seconds = 0.0;
    LoopRange loop;
};

struct BenchProbe;

struct EngineOptions {
    // Render ahead of the playhead on the anticipation thread and the worker
    // pool (ADR-0012). Off: every node runs in the audio callback.
    bool anticipative = true;
    std::uint32_t renderBlock = 1024;  // frames per anticipative block (64 .. 8192)
    // How far ahead of the playhead; the engine renders at least two render
    // blocks, and the device's period and a block, ahead whatever this asks.
    double renderAheadMs = 200.0;
    int workers = -1;                  // helpers per pool; -1: every allowed CPU but three
    BenchProbe* benchProbe = nullptr;  // benchmark only; preallocated, outlives stop()
    // The floor of each callback cycle's bridge deadline (ADR-0081): bridged
    // calls on live nodes wait until the cycle's start plus its period or
    // this, whichever is larger. Tests raise it so that a loaded machine
    // never makes a healthy bridged plug-in late.
    double liveBridgeDeadlineMs = 2.0;
    // The renderer's and background pool's scheduling (engine.md §2.2,
    // ADR-0026). Auto: real-time below a real-time callback, else normal. The
    // others force it for benchmarks and tests (still below a real-time
    // callback, within the same checks).
    enum class Background { Auto, Normal, Fifo };
    Background background = Background::Auto;
    int backgroundPriority = 0;  // Fifo; 0: Engine::kBackgroundPriority
    // Tests (route E stage 5): compile each plan a second time and compare
    // the two (engine.md "Edits are being made cheaper"); a difference fails
    // the load with engine.plan_differs. It doubles each compile's time.
    bool verifyPlans = false;
    // A compile reuses the buffers of plans no executor can reach any more
    // (engine.md, the compile profile's step 3). Off: each allocates anew.
    bool recycleBuffers = true;
    // Tests: the pool fills every buffer it takes back with loud garbage, so
    // a reuse that fails to clear one is heard.
    bool poisonRecycledBuffers = false;
    // The callback's transport de-click (engine.md §2.3): where a stop, a
    // pause, a seek or a gap cuts what the device's playback channels play,
    // the last sample delivered decays to silence over about 3 ms and the
    // first program audio after it rises from silence; channels a monitored
    // path reaches are left alone. Off: the device gets the program as is
    // (tests comparing raw captures across such cuts).
    bool smoothTransport = true;
    // Use the backend's hybrid CPU policy where available. Off keeps the
    // system's CPU placement and the usual audio thread priorities.
    bool hybridScheduling = true;
};

// Output values remain in the host event domain (VST3 normalized). Main-thread
// consumers convert them, honor DontRecord and never echo them back to DSP.
struct PluginOutput {
    model::Id fx;
    // The plan that produced it, and the patch sequence when its block began
    // (ADR-0092): odd while patches are being applied.
    std::uint64_t planGeneration = 0, epoch = 0, patchSequence = 0;
    std::int64_t timelineSample = 0, streamSample = 0;
    host::OutputEvent event;
    bool idle = false, anticipative = false;
};
struct PluginOutputs {
    std::vector<PluginOutput> events;
    std::uint64_t dropped = 0;       // cumulative since this Engine was constructed
    std::uint64_t voiceDropped = 0;  // voice tracking capacity, same lifetime
    // The FX whose outputs were dropped since the last take (each once), or
    // droppedAll when more did than are tracked: only these need recovery.
    std::vector<model::Id> droppedFx;
    bool droppedAll = false;
};

// The bound of Engine::awaitTransport() (main thread): 1 s, the time a
// device that runs has to act on a transport request before the request is
// refused with engine.transport. A test raises it, so a starved runner never
// becomes a refusal (AGENTS.md: no pass or fail by wall-clock time):
// setTransportWaitSeconds in its own process (0 restores the default), or
// SUPPLE_TEST_TRANSPORT_PATIENT=1 (exactly "1": kPatientTransportSeconds) in the
// environment of a process it starts.
inline constexpr double kTransportWaitSeconds = 1.0, kPatientTransportSeconds = 60.0;
double transportWaitSeconds();
void setTransportWaitSeconds(double seconds);

// The default bound of Engine::awaitRendered() and awaitPlan() (main thread,
// tests and tools): 10 s. Tests raise it as they do the transport's, so a
// starved renderer thread never fails a readiness wait: setAwaitSeconds in
// its own process (0 restores the default), or SUPPLE_TEST_TRANSPORT_PATIENT=1 in
// the environment of a process it starts (kPatientTransportSeconds). A call
// that passes its own bound keeps it.
inline constexpr double kAwaitSeconds = 10.0;
double awaitSeconds();
void setAwaitSeconds(double seconds);

// Prepared main-thread rack timing, without instantiating plug-ins for queries.
struct RackLatencyInfo {
    std::int64_t latency = 0;
    std::map<model::Id, std::int64_t> outputs;
};

class Engine {
  public:
    Engine(InstancePool& plugins, MediaCache& media, EngineOptions options = {});
    ~Engine();
    // Main thread before start; wake outlives stop().
    void setMainThreadWake(MainThreadWake& wake) { start_.mainWake_ = &wake; }
    // Main thread: one-shot callback watermark for queued anticipative outputs.
    // INT64_MAX disarms it. Rechecks after arming so consumption cannot be lost.
    void armOutputWake(std::uint64_t epoch, std::int64_t stream);
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    // Starts the backend with the engine's callback.
    Status start(Backend& backend, const BackendConfig& config);
    // Stops processing on every instance (on the audio thread), then the backend.
    void stop();
    bool running() const { return control().backend_ != nullptr; }

    // Compiles `session` and hands the plan to the audio thread. A session
    // that differs from the last one only in strip, send and VCA levels and
    // pans (and in the points of envelopes a write pass holds) updates the
    // running plan instead, without compiling (ADR-0060).
    Status load(const model::Session& session, const std::filesystem::path& projectDir = {});
    // A load() that playrate scheduling deferred returned success before
    // compiling. If the edit then fails to compile (in whichever load() takes
    // it up), it never played: the engine goes back to the session it plays,
    // and this returns that failure, once. Main thread.
    std::optional<Error> takeUnplayedEdit() {
        return std::exchange(control().unplayedEdit_, std::nullopt);
    }
    // The session the engine plays or, while an edit is deferred, will play.
    const std::shared_ptr<const model::Session>& latestSession() const { return control().latest_; }
    // Automation writing (ADR-0061): the volume/pan targets a write pass
    // holds at their static value instead of their envelope. Returns true
    // when releasing a hold needs a load() of the current session to restore
    // the envelope's curve; otherwise `apply` publishes the holds to the
    // running plan (false: a load() follows, and takes them).
    bool setWriteHolds(std::vector<model::EnvTarget> holds, bool apply = true);
    const std::vector<model::EnvTarget>& writeHolds() const { return control().writeHolds_; }
    // Edits load() applied to the running plan without compiling (ADR-0060).
    std::uint64_t mixEdits() const { return control().mixEdits_; }  // main thread
    // Main thread: the plans verifyPlans compiled twice and found equal.
    std::uint64_t verifiedPlans() const { return control().verifiedPlans_; }
    // Buffers compiles took from retired plans, and allocated anew (with
    // recycleBuffers; main thread).
    std::uint64_t buffersReused() const;
    std::uint64_t buffersMade() const;
    // Patch-only FX edits load() applied to the instances without compiling
    // (ADR-0092).
    std::uint64_t patchEdits() const { return control().patchEdits_; }  // main thread
    void play();
    void pause();  // stops the transport; plugin state is reset (no hanging notes)
    void seek(double seconds);
    // Control thread: source preparation completes off-thread before publishing
    // the audible seek epoch. Structured failures leave the old epoch intact.
    Status prepareSeek(double seconds);
    // The transport loop (ADR-0015): playback reaching `end` continues at
    // `start` (a play position at or past the end plays on). Changing it
    // re-renders what was rendered ahead, like a seek to where the listener is.
    void setLoop(double startSeconds, double endSeconds, bool on);
    LoopRange loop() const { return readLoop(); }
    // The metronome: a click on every beat of the meter while the transport
    // plays, the bar's first accented. Live output only (renders and
    // recordings never hear it); any thread.
    void setMetronome(bool on, double gainDb);
    // play() after a count-in: `frames` of clicks (a beat every `beatFrames`,
    // a bar every `beatsPerBar` beats, the first of each accented) while the
    // transport holds its position — nothing plays or records, monitored
    // inputs are heard as when stopped — then playback starts at the frame the
    // count ends. The clicks sound with the metronome off too (at its level).
    // pause() cancels it. Live output only.
    void playCountIn(std::int64_t frames, std::int64_t beatFrames, int beatsPerBar);
    // File audition (ADR-0094). Main thread: `voice` plays from its first
    // sample at the next cycle, on outputs 1/2 after the project's output,
    // in either executor, stopped or playing; what played fades out over
    // 5 ms (a looping voice keeps wrapping under the fade). Null or empty
    // stops. Returns the voice's serial (0 for a stop).
    // A stop of the engine drops it; renders, recordings and meters never
    // contain it.
    std::uint64_t audition(std::shared_ptr<const AuditionVoice> voice);
    // Any thread: the voice playing and its frame.
    AuditionState auditionState() const;
    // Main thread (one consumer): the control messages the devices sent since
    // the last call (ADR-0027), oldest first, appended to `out`; at most
    // kControlRing are held between calls (more are counted as dropped).
    void takeControlMidi(std::vector<ControlMidiEvent>& out);
    std::uint64_t controlMidiDrops() const { return shared_.outputs.controlDrops_.load(); }
    static constexpr std::size_t kControlRing = 1024;
    // The backend's MIDI input ports (ADR-0016); empty when stopped.
    std::vector<std::string> midiPorts() const {
        return control().backend_ ? control().backend_->midiPorts() : std::vector<std::string>{};
    }
    TransportState transport() const;
    // The transport as last asked for: play() at once, before a cycle acts on it.
    bool playRequested() const {
        return shared_.xport.wantPlaying_.load(std::memory_order_acquire);
    }
    // Main thread: the master playrate as heard. Stopped, nothing is heard,
    // and a steady scalar is the rate the play starts at (the builder's song
    // journey 2, F8); an envelope or a sync chase reads as last heard.
    double effectivePlayrate() const;

    // --- external sync (ADR-0071) ----------------------------------------------------
    // Main thread. The configuration the callback runs (now if running, else
    // from start()); a change of listens() or chases() recompiles the plan
    // (a sync plan has every node live, and the rate path on with pitch
    // preserved when it chases).
    Status setSync(const SyncConfig& config);
    const SyncConfig& syncConfig() const { return control().syncConfig_; }
    // What the callback last reported; the default while stopped or off.
    SyncStatus syncStatus() const;
    // The chase scale: the live playrate is the saved rate times it, through
    // the scalar control path (ADR-0046) on a sync plan. Never saved.
    void setSyncRate(double scale);
    double syncRate() const { return control().syncScale_; }
    // MIDI clock and MTC output (ADR-0073): messages written to, and refused
    // by, each Backend::midiOutputPorts() index since start.
    std::uint64_t syncOutputSent(std::size_t port) const {
        return port < kMaxSyncOutputs
                   ? shared_.sync.syncOutSent_[port].load(std::memory_order_relaxed)
                   : 0;
    }
    std::uint64_t syncOutputDropped(std::size_t port) const {
        return port < kMaxSyncOutputs
                   ? shared_.sync.syncOutDropped_[port].load(std::memory_order_relaxed)
                   : 0;
    }
    std::vector<std::string> midiOutputPorts() const {
        return control().backend_ ? control().backend_->midiOutputPorts()
                                  : std::vector<std::string>{};
    }
    std::vector<std::int64_t> midiOutputLatency() const {
        return control().backend_ ? control().backend_->midiOutputLatency()
                                  : std::vector<std::int64_t>{};
    }
    // Main thread: waits (bounded) until the renderer has acted on every
    // transport request, so transport() reports the new state. With the
    // renderer in the callback: two audio cycles (none for a manual backend).
    // Not acted on within the bound (a stalled device or a starved renderer):
    // `engine.transport`, and transport() may still report the old state; the
    // request stays queued and takes effect when the device runs again.
    // Bounded by transportWaitSeconds().
    Status awaitTransport() { return awaitTransport(transportWaitSeconds()); }
    Status awaitTransport(double timeoutSeconds);
    // Anticipative, main thread: waits until `frames` of the current
    // transport epoch are rendered ahead of the playhead (at most the
    // render-ahead amount; before the epoch is heard, at least the whole
    // render block its pre-roll waits for), until the renderer can hold no
    // more, or the transport is paused. False on timeout.
    // Bounded by awaitSeconds() unless a bound is passed.
    bool awaitRendered(std::int64_t frames) { return awaitRendered(frames, awaitSeconds()); }
    bool awaitRendered(std::int64_t frames, double timeoutSeconds);
    // Anticipative, main thread: the frames of the current transport epoch
    // rendered past what the callback has played (0 before the renderer has
    // relocated there; with no anticipation, no limit). A manual backend's
    // caller runs no more cycles than this covers, and at least one (which
    // plays a pre-roll, or drops older epochs' chunks so the renderer has
    // room): what it plays then never depends on when the renderer's thread
    // runs (awaitRendered also answers for a renderer that can do nothing
    // more until the callback runs).
    std::int64_t renderedAhead() const;
    // Main thread (tests, tools): waits until the renderer has adopted the
    // newest plan and queued it for the callback, whose next cycle adopts it
    // (anticipative; immediately true otherwise, where the next cycle does).
    bool awaitPlan() { return awaitPlan(awaitSeconds()); }
    bool awaitPlan(double timeoutSeconds);
    // Audio cycles that found no rendered audio while playing (after the
    // pre-roll of a start or seek).
    std::uint64_t anticipationMisses() const { return shared_.counters.misses_.load(); }
    // Callback cycles in which a bridged plug-in did not answer by the
    // cycle's bridge deadline (ADR-0081): each ran past its period.
    std::uint64_t bridgeLateCycles() const { return shared_.counters.bridgeLate_.load(); }
    // Callback cycles with bridged calls that ran past their period, by
    // cause (ADR-0081 diagnostics): a call's wait reached the deadline; the
    // bridged waits took the overrun without reaching it; or the cycle was
    // not waiting on the bridge (its own work, or its thread descheduled).
    struct BridgeOverruns {
        std::uint64_t lateWait = 0, slowBridge = 0, notWaiting = 0;
        std::int64_t longestCycleNs = 0;  // of the cycles with bridged calls
    };
    BridgeOverruns bridgeOverruns() const {
        return {shared_.counters.overrunLateWait_.load(),
                shared_.counters.overrunSlowBridge_.load(),
                shared_.counters.overrunNotWaiting_.load(),
                shared_.counters.longestBridgedCycle_.load()};
    }
    // Main thread: the callback against its deadline since start().
    DeadlineReport deadlines() const;
    // Recording (main thread): capture starts with the first played cycle,
    // placed where the performer heard it (device and plan latency).
    // Main thread: masters recording their output (ADR-0057), for the plans
    // the next load() builds. Their record taps stay while they are listed.
    void setRecordingMasters(std::vector<RecordingMaster> masters) {
        control().recordingMasters_ = std::move(masters);
    }
    Status startRecording(std::vector<RecordTarget> targets, RecordedPunch punch = {});
    Status setRecordingPunch(RecordedPunch punch);  // model thread only, never the callback
    // Also retrieves takes finalized by stop(), once, after the device stopped.
    Result<std::vector<RecordedTake>> stopRecording();
    std::vector<RecordingError> takeRecordingErrors();
    bool recording() const { return control().recorderOwned_ != nullptr; }
    // Tests: while held, the renderer renders nothing. Wait for its
    // acknowledgement before driving a manual backend into an underrun.
    void holdRenderer(bool hold) {
        shared_.rendered.holdSeen_.store(false, std::memory_order_release);
        shared_.rendered.hold_.store(hold, std::memory_order_release);
        wakeRenderer();
    }
    bool awaitRendererHeld(double timeoutSeconds = 10.0);
    // Tests: the renderer renders each epoch until its stream reaches `stream`
    // and holds there (INT64_MAX: no hold). awaitRendered(stream) then says
    // it has got there, so a manual backend can play into what it left.
    void holdRendererFrom(std::int64_t stream) {
        shared_.rendered.holdFrom_.store(stream, std::memory_order_release);
        wakeRenderer();
    }
    const EngineOptions& options() const { return start_.options_; }
    unsigned liveHelpers() const;  // main thread: enabled capacity, 0 when serial
    // Main thread: the threads that work to the device's deadline, the
    // callback's (once it has run, Linux only) and the live helpers'. For
    // counting their page faults (engine.md §2.2).
    std::vector<std::thread::native_handle_type> deadlineThreads();
    // The background threads' real-time priority (ADR-0026): below the
    // kernel's threaded interrupts (50) and the audio threads rtkit grants
    // other applications (up to 20). Any real-time level outruns normal
    // desktop load, and 200 ms of render-ahead needs no more.
    static constexpr int kBackgroundPriority = 10;
    // What each thread class runs with, recorded (and verified) at start; None
    // for a class without threads, and for all while stopped. Main thread.
    struct Scheduling {
        ThreadPolicy callback, live, renderer, background;
        CpuPlacement placement;
    };
    const Scheduling& scheduling() const { return control().scheduling_; }

    // Main thread, regularly: frees retired plans; once the newest plan is
    // live, destroys instances whose fx left the session. It also takes the
    // device's period and latencies (takeDevice): `device` is the backend's
    // status the caller has just read (EngineApp's tick), or null to read it.
    void service(const BackendStatus* device = nullptr);
    // Main thread: FIFO per executor; no ordering is implied between executor
    // queues and idle flushes. Metadata identifies the plan and transport epoch.
    PluginOutputs takePluginOutputs();
    // Plug-ins that said their state changed (clap.state mark_dirty) beyond
    // what their parameters hold — a sampler's loaded file — since the last
    // call; serviced on the main thread.
    std::vector<model::Id> takeDirtyStates();
    // Main-thread watermark for deferring anticipative output recording.
    std::int64_t playedStream(std::uint64_t epoch) const;
    std::optional<RackLatencyInfo> rackLatencies(model::Id rack, std::uint64_t version) const;
    std::uint64_t planGeneration() const { return control().publishedGen_; }  // main thread
    // Moves by two with each patch-only edit (ADR-0092): plug-in outputs that
    // carry another value were produced before it. Main thread.
    std::uint64_t patchSequence() const {
        return shared_.handoff.patchSeq_.load(std::memory_order_relaxed);
    }
    // Main thread (ADR-0086): the last plan load() published has the device
    // callback process a bridged plug-in (one on a live node, or any with
    // the in-callback executor). False when stopped.
    bool bridgedLive() const { return control().bridgedLive_; }
    std::uint64_t pluginOutputDrops() const {
        return shared_.outputs.outputDrops_.load() + control().idleOutputDrops_;
    }
    // Modulation events that waited past their grid point for room (a full
    // block or a bridged block's cut, ADR-0096): cumulative, any thread.
    std::uint64_t modulationDeferred() const { return shared_.outputs.modDeferred_.load(); }
    // Telemetry (ADR-0096, M2), main thread: each bound modulation route's
    // target's last offset in the newest plan (a plug-in's as a fraction of
    // its CLAP range, a mixer target's in dB or percent). An inert route,
    // or one no plan binds yet, is absent.
    std::map<model::Id, double> modulationOffsets() const;

    // --- The clip launcher (ADR-0097, engine.md §1.4.2; launch_runtime.cpp) ---
    // What one track is to do: start a clip, return to the arrangement, stop.
    struct LaunchRequest {
        model::Id track;
        LaunchLogEntry::Action action = LaunchLogEntry::Action::Clip;
        model::Id clip;
        std::optional<model::Id> scene;  // a scene launch's, logged with it
    };
    // Where a launch was placed: one target for all its tracks (a scene's),
    // in the epoch's stream, and the song position there.
    struct LaunchPlaced {
        std::uint64_t epoch = 0;
        std::int64_t stream = 0, anchorSample = 0;
        double anchorBeat = 0;
        std::int64_t songFrame = 0;  // LaunchLogEntry::songFrame
    };
    // Main thread: queues the requests at the next `quantize` boundary at or
    // after the latest of their tracks' floors (none: the floor; stopped: the
    // play position, applied at the play start). A newer request for a track
    // replaces its pending one. launch.queue when the queue is full,
    // launch.clip when a track's node has no player for the clip.
    Result<LaunchPlaced> launch(std::span<const LaunchRequest> requests,
                                model::LaunchQuantize quantize);
    // Main thread: why launch() would refuse `request` for its clip or
    // track (launch.memory, launch.clip), without placing
    // anything; nullopt when its checks pass or no plan is published. A
    // function of the latest published plan; launch() runs the same checks
    // first. The caller builds the request from the session it reads (the
    // commands', not the engine's: an edit can be on its way). Transport-
    // state refusals (launch.later, launch.queue) are not reported (step E).
    std::optional<Error> launchRefusal(const LaunchRequest& request) const;
    // Main thread: the launches applied since the engine started, in order
    // of epoch and running frame (service() collects them), and the pending
    // ones.
    const std::vector<LaunchLogEntry>& launchLog() const { return control().launchLog_; }
    struct LaunchPending {
        LaunchRequest request;
        LaunchPlaced placed;
    };
    std::vector<LaunchPending> launchesPending() const;
    // Main thread: what each track with clips in the running plan plays as
    // heard (an applied launch not yet heard is still queued), and its
    // queued launch. The GUI's telemetry and launch.state read it.
    struct TrackLaunch {
        enum class Plays : std::uint8_t { Arrangement, Clip, Held, Stopped };
        model::Id track;
        Plays plays = Plays::Arrangement;
        model::Id clip;                  // Clip and Held
        std::optional<double> position;  // Clip: in its period, in the clip's unit
        std::optional<LaunchPending> queued;
        // What the plan's player for the clip it plays (else the one it has
        // queued) follows by (ADR-0098 X4), and whether the follow budget
        // forced that; unset when it plays no clip and has none queued.
        enum class Followed : std::uint8_t { None, Key, Chords };
        std::optional<Followed> followed;
        bool followBudget = false;
    };
    std::vector<TrackLaunch> launchState() const;
    // Main thread: what the running plan's player for `clip` on `track`
    // follows by, and whether the follow budget forced that (ADR-0098 X4c);
    // unset when the plan has no such player.
    struct ClipFollowed {
        TrackLaunch::Followed followed = TrackLaunch::Followed::None;
        bool budget = false;
    };
    std::optional<ClipFollowed> clipFollowed(model::Id track, model::Id clip) const;
    // Main thread: the clips the running plan left out of the memory
    // budget (they cannot be launched; launch.memory).
    std::vector<model::Id> clipsSkipped() const;
    static constexpr std::size_t kLaunchSlots = 256;
    // Capturing a performance (ADR-0097 L4, engine.md §1.4.2). A capture
    // runs from the song sample where it began for `frames` of running
    // time, under the transport loop it ran with. Running time is the
    // song's, in samples (S3 B): stream frames at unity, the song samples
    // played under a master playrate. `launches` holds first, at running
    // frame 0, what each track that was not following the arrangement
    // played as it began (its own anchor kept), then each launch applied
    // within it, its runningFrame the song samples from the start to its
    // boundary.
    // What a capture's performance cannot carry, for a render's as_heard
    // (engine.md §3.1): recorded while it runs, fixed when it ends.
    struct CaptureFacts {
        bool fromPlayStart = false;  // it began where playing began (stream 0)
        // Begun while playing (not from a play start) inside a sounding
        // note, which live holds and its replay, starting inside the note,
        // never starts: an exact replay needs pre-roll (began_in_note).
        bool beganInNote = false;
        bool edited = false;        // the session changed apart from the playrate
        bool rateChanged = false;   // the playrate's controls, or a sync chase's scale
        bool liveInput = false;     // a plan monitoring live input played during it
        bool dropout = false;       // an anticipation miss, a late bridge cycle, an xrun
        bool pluginFailed = false;  // a processing error (processErrors)
        // A launch ack lost to a full ring while it ran, or at any time
        // before it began: the log misses a launch that was heard.
        bool launchUnlogged = false;
        // A launch it lists whose switch is not yet known to have been
        // heard: its epoch ended and that epoch's verdicts are not in
        // (round 201; launch_unsettled).
        bool launchUnsettled = false;
        // A plan that keeps the pitch under a master playrate played during
        // it: its launched audio and the arrangement audio its switches cut
        // read through stretch converters, which launch.commit's items do
        // not reproduce bit for bit (launch.commit.stretched; ADR-0097,
        // revision 2026-11-29). Its as-heard render is exact all the same.
        bool stretched = false;
        bool operator==(const CaptureFacts&) const = default;
    };
    struct LaunchCapture {
        bool on = false;  // still capturing: frames grows
        // Its start was placed (while stopped, at once: it begins where
        // playing starts). Once it has also heard a frame it replaces the capture before it
        // (EngineApp keeps that one until then).
        bool placed = false;
        // The version launch.commit wrote it in (markCaptureCommitted), 0
        // for none; EngineApp counts it committed while the head descends
        // from that version (an undo of the commit makes it uncommitted).
        std::uint64_t committedIn = 0;
        std::uint64_t version = 0;  // the session version playing as it began
        std::int64_t startSample = 0, frames = 0;
        LoopRange loop;
        std::vector<LaunchLogEntry> launches;
        CaptureFacts facts;  // so far, while it runs
        // A quantized end not reached yet: its running frame, and the beat
        // of the sample it ends on (the commit's `to`; after a loop wrap the
        // song's beat in the loop).
        std::optional<std::int64_t> endsFrame;
        std::optional<double> endsBeat;
    };
    // Main thread: starts a capture at the heard position (stopped: the
    // play position, where playing starts), or ends the running one. With
    // no quantize, or None, or stopped, it ends at the heard position;
    // with another, at that quantize's next boundary, placed as a launch
    // of every track with clips made now would be (so a scene launch made
    // with it lands on the same boundary; one track's launch, with a nearer
    // floor, can land a boundary earlier), and launches applied from there
    // on are not in it. On again before that boundary cancels the end; a
    // second end replaces it. A relocation (a seek, a stop, a loop change)
    // ends a capture that has run any frames, ending or not; one that has
    // not starts again where the transport goes. Under a master playrate it
    // runs on the song's count, through rate edits (S3 B), and while the
    // pitch is kept, over launched audio too (revision 2026-11-29).
    Status captureLaunches(bool on, std::optional<model::LaunchQuantize> quantize = std::nullopt);
    // Main thread: the running capture, else the last one; none before the
    // first. Collects the executors' acknowledgements first.
    std::optional<LaunchCapture> launchCapture();
    bool launchCapturing() const { return control().capture_.on; }  // main thread
    // Main thread: this engine has lost a launch ack (a full ring), so the
    // launch log, and launch.state's tracks, may miss a launch that was
    // heard; sticky for the engine's life (round 178 F4).
    bool launchesUnlogged() const {
        return control().launchAcksLost_ || !control().launchAckDropsWaiting_.empty() ||
               shared_.launch.launchAckDropsUnknown_.load(std::memory_order_relaxed) !=
                   control().launchAckDropsUnknownSeen_;
    }
    // Main thread: launch.commit wrote the capture in `version`
    // (EngineApp's captureUncommitted, the stop's warning).
    void markCaptureCommitted(std::uint64_t version) { control().capture_.committedIn = version; }
    // Main thread: a running capture waits for a quantized end's boundary
    // (launch.state's capture_ends), whoever asked for it.
    bool launchCaptureEnding() const { return control().capture_.on && control().capture_.ending; }

    std::uint32_t outputLatency() const;
    void setMidiPreferences(MidiPortPreferences inputs, MidiPortPreferences outputs);
    std::uint64_t midiPortDropped(bool output, std::size_t port) const;
    std::uint32_t midiLeadFrames() const;
    // Owner thread: the shared audio lead (routed notes, clock, SPP and MTC)
    // with one port's offset at a candidate value.
    std::uint32_t midiLeadForOffset(std::size_t port, double offsetMs) const;
    const std::vector<std::string>& warnings() const { return control().warnings_; }

    // --- meters (P5.3c, engine.md §2.3) --------------------------------------------
    // The bank the GUI's meters read. Created with the backend and kept across
    // plan swaps; null while the engine is stopped (and for offline renders,
    // which do not meter). The audio threads write it; read it from the main
    // thread — see EngineApp::meters().
    std::shared_ptr<MeterBank> meterBank() const { return shared_.outputs.meters_; }
    // What the audio callback has played, as a meter may report it: the
    // transport epoch, and the frames of that epoch the listener has heard —
    // the frames the callback played, minus the device's output latency. While
    // the transport is stopped nothing is rendered ahead of the listener, so
    // everything already processed counts as heard.
    struct MeterClock {
        std::uint64_t epoch = 0;
        std::int64_t heardStream = 0;
    };
    MeterClock meterClock() const;
    std::uint64_t processErrors() const { return shared_.counters.processErrors_.load(); }
    // Audio cycles run since start (the main thread's way to see a request acted on).
    std::uint64_t cycles() const { return shared_.played.cycles_.load(std::memory_order_acquire); }
    const BackendConfig& config() const { return start_.config_; }
    // True when the last stop() stopped the plugins in the backend's final
    // (audio-thread) callback, as the Backend contract promises.
    bool lastStopOnAudioThread() const { return shared_.shutdown.stoppedOnAudioThread_.load(); }

  private:
    friend struct EngineTestAccess;  // defined by the tests alone
    friend struct OutputTestAccess;  // likewise (test_app.cpp)
    friend struct RecordingErrorTestAccess;
    void cycle(const float* const* in, float* const* out, std::uint32_t frames) SUPPLE_RT;
    // cycle() after its bookkeeping: count-in, then the transport's work.
    void cycleTransport(const float* const* in, float* const* out, std::uint32_t frames) SUPPLE_RT;
    // External sync (ADR-0071): the runtime the main thread published, the
    // one the callback adopted, every one the main thread still owns.
    void runSync(const float* const* in, float* const* out, std::uint32_t frames,
                 double timelineBefore, std::uint64_t epochBefore, bool playingBefore) SUPPLE_RT;
    void publishSyncStatus(const SyncStatus& status) SUPPLE_RT;
    Status startSync();            // main thread: a runtime for the running device
    void sayFarewell() SUPPLE_RT;  // audio thread: the current runtime's
    static constexpr std::size_t kSyncWords = (sizeof(SyncStatus) + 7) / 8;
    // One part of a device cycle (a count-in splits a cycle where it ends):
    // `midiBase` is where the part starts in the cycle's device MIDI.
    void cycleBody(const float* const* in, float* const* out, std::uint32_t frames,
                   std::uint32_t midiBase) SUPPLE_RT;
    // Anticipative: the callback's work — the master ring, or the live nodes.
    void anticipativeCycle(const float* const* in, float* const* out, std::uint32_t frames,
                           std::uint32_t midiBase) SUPPLE_RT;
    // Returns the frames rendered (fewer than asked at a loop wrap).
    // `offset`: where this part starts in the cycle (for the device MIDI).
    // Mixes the metronome into device output: `k` frames at `out[c] + offset`
    // that play timeline frames from `pos`. Audio thread.
    void addClicks(const detail::Plan& p, float* const* out, std::uint32_t offset, std::int64_t pos,
                   std::uint32_t k) SUPPLE_RT;
    // File audition (ADR-0094): requests the main thread publishes, each an
    // immutable voice (or a stop) with a serial; it frees those below the
    // smallest serial the callback still reads (auditionKeep_).
    struct AuditionRequest {
        std::shared_ptr<const AuditionVoice> voice;  // null: a stop
        std::uint64_t serial = 0;
    };
    struct AuditionPlay {
        const AuditionVoice* voice = nullptr;
        std::size_t position = 0;
        std::uint64_t serial = 0;
    };
    static constexpr double kAuditionFadeSeconds = 0.005;
    void mixAudition(float* const* out, std::uint32_t frames) SUPPLE_RT;
    void reclaimAuditions();  // main thread
    void resetAuditions();    // main thread, no callback running
    void startClick(bool accent, double rate) SUPPLE_RT;
    float clickSample() SUPPLE_RT;  // the sounding click's next sample (0 when none)
    void countClicks(float* const* out, std::uint32_t k) SUPPLE_RT;
    // The device outputs from `offset` (ADR-0056): silence, or the plan's
    // output masters.
    void silence(float* const* out, std::uint32_t offset, std::uint32_t k) const SUPPLE_RT;
    void writeDevice(const detail::Plan& p, float* const* out, std::uint32_t offset,
                     std::uint32_t k) const SUPPLE_RT;
    // The transport de-click (EngineOptions::smoothTransport,
    // device_smoothing.h), on the device outputs an executor has just
    // written, before the clicks, LTC, the count-in and audition: `k` frames
    // from `offset`, of which the first `valid` are program audio the
    // transport plays; `p`'s monitored channels are left alone. A new epoch
    // cuts (smoothCut); a device silenced outright drops (smoothDrop).
    void smoothDevice(const detail::Plan* p, float* const* out, std::uint32_t offset,
                      std::uint32_t k, std::uint32_t valid) SUPPLE_RT;
    void smoothCut() SUPPLE_RT;
    void smoothDrop() SUPPLE_RT;
    // `out` advanced by `by` frames, every device channel.
    std::array<float*, 64> advanced(float* const* out, std::uint32_t by) const SUPPLE_RT;
    bool wantNow() const SUPPLE_RT { return callback().xport_.want && !callback().countHold_; }
    std::uint32_t liveRender(const float* const* in, float* const* out, std::uint32_t frames,
                             std::uint32_t offset) SUPPLE_RT;
    // What a pull played: the timeline sample of its first frame (or
    // kNothingPlayed) and how many frames, from the start of the buffer, came
    // from rendered chunks (the rest is silence: the renderer fell behind).
    struct Pulled {
        std::int64_t first;
        std::uint32_t frames;
        std::int64_t stream;  // the stream position of the first frame played
        bool wrapped;         // stopped at a loop wrap (the rest is for the next pull)
    };
    Pulled pullAhead(float* const* out, std::uint32_t frames) SUPPLE_RT;
    static constexpr std::int64_t kNothingPlayed = INT64_MIN;
    // Pre-roll (ADR-0012): whether the callback may start hearing `epoch`, a
    // cycle of `frames` at its start. The renderer must have rendered a whole
    // render block of it, the whole cycle and the device's period (at most
    // the render-ahead span; prerollFrames): a first chunk cut short (a
    // launch's switch frame on a compensated track, a loop wrap) is not
    // enough, nor one block of a period a backend runs back to back (JACK).
    bool primeReady(std::uint64_t epoch, std::uint32_t frames) const SUPPLE_RT;
    std::int64_t prerollFrames(std::uint32_t frames) const SUPPLE_RT;
    // Device timing (main thread): the backend's period and latencies as
    // start(), load(), service() and startRecording() read them. The
    // render-ahead covers the period (setHorizon); sync and LTC take the
    // latencies at once; a plan that placed audio or MIDI by an older output
    // latency is compiled again by service() (deviceLatencyMoved), never
    // changed in place. `starting`: sets the horizon whatever the period.
    void takeDevice(const BackendStatus& device, bool starting = false);
    bool deviceLatencyMoved();
    // Anticipative, main thread: the horizon for a device `period`
    // (horizonFor: two render blocks, the period and a block, the
    // render-ahead time), capped at the rings' room with a warning, for the
    // renderer and the callback (primeAhead_); a raise wakes the renderer.
    void setHorizon(std::uint32_t period);
    std::int64_t horizonFor(std::uint32_t period) const;
    // The chunks a ring of `quantum`-frame chunks takes to hold roomFrames_.
    std::size_t ringChunks(std::uint32_t quantum) const;
    // The device period every ring has room for from start (with the
    // requested block's, if larger): a later, larger period is warned of.
    static constexpr std::uint32_t kPeriodRoom = 8192;
    // Bounded transport reads. The audio thread gives up quickly (the writer's
    // window is a handful of atomic stores) and keeps what it has; the
    // renderer — its plugins' audio thread — uses the same bound rather than
    // waiting on the main thread, and relocates on a later pass.
    static constexpr int kAudioTransportTries = 4;
    static constexpr int kRendererTransportTries = 64;
    void rendererLoop(std::uint64_t firstEpoch);
    void scheduleBackground();  // main thread, start(): renderer and pool policy
    void publishLiveWorkers(Backend& backend);
    // The background policy start() asks for under the callback's (ADR-0026),
    // or why none: for the renderer and `helpers` pool threads.
    struct BackgroundRequest {
        ThreadPolicy want{ThreadPolicy::Kind::Normal, 0};
        std::string refused;
    };
    BackgroundRequest backgroundRequest(unsigned helpers) const;
    std::int64_t playedPosition(std::uint64_t epoch, std::int64_t epochStart) const;
    // The anticipative executors' position in `epoch`, also before the
    // renderer has relocated for it: then what relocate() will take.
    std::int64_t anticipativePosition(std::uint64_t epoch) const;
    // The callback's executor's, also before its next cycle has taken it.
    std::int64_t callbackPosition(std::uint64_t epoch) const;
    // Frames the callback has played in `epoch` (0 before its first).
    // A pause changes the epoch and stops playback in one publication. Play
    // and count-in publish in the same epoch. A failed read leaves the last
    // whole snapshot intact so that no audio thread waits on the writer.
    struct TransportSnapshot {
        std::uint64_t sequence = 0;
        std::uint64_t epoch = 0;
        std::uint64_t seekSeq = 0;
        std::int64_t seekSample = 0;
        LoopRange loop;
        bool want = false;  // wantPlaying_
        // The count-in request (Shared::CountIn, playCountIn).
        std::uint64_t countSeq = 0;
        std::int64_t countFrames = 0, countBeat = 1;
        int countBar = 4;
    };
    // Returns the epoch entered and updates the snapshot on a successful read.
    std::uint64_t relocate(std::uint64_t previous, TransportSnapshot& taken);
    bool readTransport(TransportSnapshot& out, int tries) const SUPPLE_RT;
    TransportSnapshot transportSnapshot() const;
    LoopRange readLoop() const { return transportSnapshot().loop; }
    // Main thread: `change` under xportSeq_ alone (a play request: no new
    // epoch, so nothing relocates and no capture ends), or with a new epoch
    // (writeTransport: seek, pause, setLoop).
    template <class F>
    void publishTransport(F&& change);
    template <class F>
    void writeTransport(F&& change);
    // The count-in a play request starts with (playCountIn).
    struct CountRequest {
        std::int64_t frames = 0, beat = 1;
        int bar = 4;
    };
    // play() and playCountIn() (with `count`).
    void startPlay(const CountRequest* count);
    // One executor's share of a plan: stops what it owns that `next` lacks,
    // then starts what `next` has once the other executor has let go.
    // `handed`: instances moving to the other executor with their state (no reset).
    void adoptShare(std::vector<host::Instance*>& owned, const std::vector<host::Instance*>* next,
                    const void* self,
                    const std::vector<host::Instance*>* handed = nullptr) SUPPLE_RT;
    void startFree(std::vector<host::Instance*>& owned, const std::vector<host::Instance*>* next,
                   const void* self) SUPPLE_RT;
    // Frees the plans no executor can still use; returns the oldest
    // generation an executor may use, as read for that decision.
    std::uint64_t collectPlans();
    Status loadNow(const model::Session& session, const std::filesystem::path& projectDir);
    // The oldest plan generation an executor may still be using.
    std::uint64_t oldestInUse() const;
    // Route E stage 1: the rings of plans older than `oldest` (one reading
    // of oldestInUse()) go to the pool, from which load() takes a ring of
    // the shape it needs.
    void recycleRings(std::uint64_t oldest);
    std::unique_ptr<detail::ChunkRing> takeRing(std::size_t capacity, std::uint32_t frames);
    // `patchSequence`: read before the block was processed.
    void publishPluginOutputs(detail::Plan& plan, bool renderer, std::uint64_t epoch,
                              std::int64_t pos, std::int64_t stream,
                              std::uint64_t patchSequence) SUPPLE_RT;

    void pushControlMidi() SUPPLE_RT;
    using OutputQueue = SpscRing<PluginOutput, 4096>;
    // FX whose plug-in outputs were dropped, written on the audio thread:
    // slots hold (kind + 1) << 32 | n; more than fit set droppedFxAll_.
    static constexpr std::size_t kDroppedFx = 512;
    void noteDroppedFx(model::Id fx) SUPPLE_RT;
    void notifyMain() SUPPLE_RT {
        if (start_.mainWake_) start_.mainWake_->notify();
    }
    void wakeOutputConsumed() SUPPLE_RT;
    // The clip launcher's queue (launch_runtime.cpp): one slot per track.
    // `state` is generation << 3 | status, so an executor's compare-and-swap
    // fails if the main thread rewrote the slot meanwhile (a seqlock); the
    // fields are relaxed atomics for the same reason.
    //
    // A launch has several targets (ADR-0097, dated revision 2026-11-20):
    // its track's channel and every rack Notes feed whose source is that
    // track, each switched at the target stream plus its own node's timeline
    // shift, by whichever executor runs that node. Whether it is taken is
    // decided once for all of them:
    // - kPending: published, undecided. An executor that reaches one of its
    //   frames (or is past one) marks it kMissed; the main thread places it
    //   again.
    // - kCommitted: the main thread found, after publishing, every executor's
    //   horizon at or before the target (launchHorizon_), so each will read
    //   the slot before it passes its frames.
    // - kApplied: the first target switched (compare-and-swap from
    //   kCommitted, against kVoided). Every other target follows at its
    //   frame, or, if its executor relocated first, at its next block.
    //   `done` gathers the executor classes finished with it (bit 0 the
    //   renderer, bit 1 the callback); the slot is free once `done` covers
    //   `required`.
    // - kVoided: committed, but its epoch ended before any target switched;
    //   placed again, as kMissed.
    struct LaunchSlot {
        enum : std::uint64_t {
            kFree = 0,
            kPending = 1,
            kApplied = 2,
            kMissed = 3,
            kCommitted = 4,
            kVoided = 5
        };
        std::atomic<std::uint64_t> state{0};
        std::atomic<std::uint64_t> track{0}, clip{0}, epoch{0};
        std::atomic<std::uint64_t> scene{0};  // a scene launch's scene id number; 0: none
        std::atomic<std::uint8_t> action{0};
        AtomicExecutorMask done, required;
        std::atomic<std::int64_t> target{0}, anchorSample{0}, songFrame{0};
        // Its switch frame as heard (target plus the channel's shift), set
        // once by the first executor to apply it (INT64_MIN until then):
        // the one key every executor records and the main thread judges
        // (review round 201 F2).
        std::atomic<std::int64_t> key{INT64_MIN};
        // The key as of the switch itself (round 203 F3): an early half
        // sets `key` from its plan's shift; the first switch sets it again
        // from the shift it switches with, and a later switch of the other
        // executor that finds another shift marks the capture.
        std::atomic<bool> keyAtSwitch{false};
        // Its verdict, written once by the callback as it leaves the slot's
        // epoch (an epoch it skipped: unheard): 0 none yet, 1 heard, 2 not
        // (round 203 F1). The executors' take-backs read it.
        std::atomic<std::uint8_t> verdict{0};
        // The executors that have left its epoch and taken back by its
        // verdict (as `done`'s bits): it is voided and placed again only
        // after all of them.
        AtomicExecutorMask left;
        // Placed while stopped, for the play start (round 209): never missed
        // there; a path that misses it anyway is counted and marks the
        // capture (launchPlayStartMissed_).
        std::atomic<bool> playStart{false};
        std::atomic<double> anchorBeat{0};
        // Applied in an epoch a relocation ended, before it was known heard:
        // where it is placed again in the epoch that relocation began
        // (againEpoch; UINT64_MAX: none), worked out by the main thread as
        // it relocated, with the clock of that epoch's start (the frame the
        // callback's executor lands it on). The renderer holds before it
        // until the launch is placed again there (round 227).
        std::atomic<std::uint64_t> againEpoch{UINT64_MAX};
        std::atomic<std::int64_t> againAt{0};
        // Main thread only: what to re-place after a miss or a new epoch.
        LaunchRequest request;
        // Main thread only: the placement againAt is the stream of.
        LaunchPlaced again;
        // Main thread only: taken back at a relocation that keeps the song
        // going (a seek while playing, a loop change, a recovery seek) while
        // applied ahead and not heard: whether a frame was worked out for it
        // (kAgainFrame) or not (kAgainNoFrame), and the boundary it was
        // queued for; -1 otherwise (launchPlacedLater_).
        int againWhy = -1;
        std::int64_t queuedAnchor = 0;
        model::LaunchQuantize quantize = model::LaunchQuantize::Bar;
        // Main thread: the order its launch was made in (placed again, it
        // keeps it), against the track's newest (launchNewest_).
        std::uint64_t order = 0;
    };
    struct LaunchAck {
        std::uint64_t track = 0, clip = 0, epoch = 0, scene = 0;
        std::uint8_t action = 0;
        std::int64_t stream = 0, anchorSample = 0, songFrame = 0;
        std::int64_t key = 0;  // its switch frame as heard (LaunchSlot::key)
        int slot = -1;         // the slot it applied (none: a return)
        std::uint64_t slotGeneration = 0;
        double anchorBeat = 0;
        // A return to the arrangement carryLaunch made at the adoption of
        // plan `generation`, at `stream` (no slot, clip or song frame: the
        // main thread works it out, logReturn).
        bool returned = false;
        std::uint64_t generation = 0;
    };
    // The executor adopting `next`: one ack per node of `cls`
    // that carryLaunch returned to the arrangement, at `stream` of `epoch`.
    // The callback adopting `next` from `old`, its own previous plan (the
    // anticipative executor's handoff): a node that changed class without a
    // carry (while stopped, or a late handoff) restarts on the arrangement;
    // one whose state before was not the arrangement is acked as a return
    // (round 176 F1). Keyed on the node's class in `old` (round 180 F1): a
    // node live there is the callback's own, which its adoption (adopt()) carries on, so
    // only `next` rendering it is a move. A node rendered there is the
    // renderer's, judged in its chain: `skipped` is the last handoff skipped
    // since (null: none; then the chain's last plan is `old`); a node live
    // in a skipped one was acked at that skip, else a join is a move unless
    // the renderer carried it (`carried`, Plan::liveCarried: round 178 F1).
    void ackClassMoves(const detail::Plan& old, const detail::Plan* skipped,
                       const detail::Plan& next, bool carried, std::uint64_t epoch,
                       std::int64_t stream) SUPPLE_RT;
    // The callback skipping `skipped` (an old-epoch rate plan, never
    // adopted): a node rendered in the live region's plan (exec(Live)) that
    // it runs live, for the first time since the adoption, is acked there
    // whatever the renderer carried (nobody plays a skipped plan's live
    // region), and marked (Node::skipLive) so that nothing more is acked for
    // it.
    void ackSkipped(detail::Plan& skipped) SUPPLE_RT;
    void ackReturns(detail::Plan& next, NodeClass cls, Side side, std::uint64_t epoch,
                    std::int64_t stream) SUPPLE_RT;
    // Each side's horizon (Side::Renderer, Side::Callback): the
    // epoch and the stream its current block may reach, stored before it
    // reads the queue (sequentially consistent, against the main thread's
    // publish then read). Written by that executor only.
    struct LaunchHorizon {
        std::atomic<std::uint64_t> epoch{0};
        std::atomic<std::int64_t> end{0};
    };
    // Where each epoch's hearing ended (ADR-0097, dated 2026-11-26): the
    // frames of it the device callback was handed, [0, end). A launch whose
    // switch frame (its slot's target plus its channel's shift) is at or
    // past it was not heard: what an executor applied for it is taken back,
    // its log entry goes, and it is placed again. Written by the callback
    // as it leaves an epoch (an epoch it skipped: 0), by epoch number
    // modulo the size; read by the main thread and the executors. An entry
    // reused before it was read (64 epochs on) is not guessed heard: what it
    // held counts as unheard and marks the capture (round 201 F2).
    struct HeardEnd {
        std::atomic<std::uint64_t> epoch{UINT64_MAX};
        std::atomic<std::int64_t> end{0};
    };
    void noteHeardEnd(std::uint64_t left, std::uint64_t entered, std::int64_t end) SUPPLE_RT;
    // Where `epoch`'s hearing ended; absent while the callback is still in
    // it, or once its entry was reused (64 epochs on).
    std::optional<std::int64_t> heardEnd(std::uint64_t epoch) const SUPPLE_RT;
    // The renderer's pending leave settled once the callback's end for it is
    // known: its unheard slots done, its nodes taken back. False while
    // still unknown. `epoch`: the one it renders, where `stream` is.
    bool settleLeave(detail::Plan& p, NodeClass cls, std::uint64_t epoch,
                     std::int64_t stream) SUPPLE_RT;
    // Whether the renderer holds before rendering [stream, end) of `epoch`
    // (round 209): its leave still pending and a launch of the epoch it has
    // not switched has a frame there. It waits for the callback's next
    // cycle, which records the end it needs and wakes it, instead of
    // rendering past the launch without it (a launch placed at a play start
    // was missed, and placed again a bar later).
    bool launchHeldByLeave(detail::Plan& p, std::uint64_t epoch, std::int64_t stream,
                           std::int64_t end) SUPPLE_RT;
    // A launch placed at a play start that was missed all the same, by the
    // path that missed it: publishing (a horizon past it), an executor
    // passing it undecided, an executor passing it committed, so it is
    // voided and placed again (the path the journey's launch took before
    // round 209; round 211 F1). Expected 0.
    enum class PlayStartMiss : std::uint8_t {
        Publishing = 0,
        PassedPending = 1,
        PassedCommitted = 2
    };
    void playStartMissed(PlayStartMiss path) SUPPLE_RT;
    // A launch of the renderer's epoch passed while its leave was pending,
    // by path: the renderer rendering past its frame on a target of its
    // own, or a launch the callback applied first, switched late on the
    // renderer's targets. Unreachable since round 209 (the renderer holds
    // before such a launch, and the callback plays only what it rendered);
    // a path that reaches one is counted and marks the capture (round 214).
    // Expected 0.
    enum class PassedPending : std::uint8_t { RenderedPast = 0, SwitchedLate = 1 };
    void passedPending(PassedPending path) SUPPLE_RT;
    // Executors, at their first launchesAt of a new epoch: each of this
    // class's nodes takes back what it applied in the epoch it left that
    // was not heard (detail::takeBackLaunches).
    // An executor leaving `epoch`, heard to `end`: marks each record of that
    // epoch to undo by its slot's verdict (a relocation's record by its frame
    // against `end`), then takes back (round 203 F1: at the leave, never
    // later).
    void takeBackNodes(detail::Plan& p, NodeClass cls, std::uint64_t epoch,
                       std::int64_t end) SUPPLE_RT;
    // An executor leaving epoch `left`, heard up to `end`: the slots it applied
    // there whose switch was not heard are done for it (`mine`) now, while
    // stopped too, so the main thread can take them back and place them
    // again for the play start (ADR-0097, dated 2026-11-26).
    // `judge` (the callback): writes each applied slot's verdict first, for
    // `left` by `end` and, as unheard, for the epochs up to `entered` it
    // skipped.
    void leaveLaunchEpoch(ExecutorMask mine, const detail::Plan* plan, std::uint64_t left,
                          std::int64_t end, bool judge = false,
                          std::uint64_t entered = 0) SUPPLE_RT;
    // Whether a slot is heard: its verdict once written, else its key
    // against `end`.
    bool slotHeard(const LaunchSlot& s, const detail::Plan* plan, std::int64_t end) const SUPPLE_RT;
    // After its take-back: the executor `mine` left the applied slots of the
    // epochs [left, entered) (at least `left`).
    void markLeft(ExecutorMask mine, std::uint64_t left, std::uint64_t entered) SUPPLE_RT;
    // A launch ack an executor's full ring dropped: its epoch and switch
    // frame, so that the main thread counts it as unlogged only once it
    // knows the switch was heard (a full drop ring: counted at once).
    struct AckDrop {
        std::uint64_t epoch = 0;
        std::int64_t frame = 0;
    };
    // Main thread: judges the dropped acks it can (heard: the log misses a
    // launch, launchAcksLost_), keeping those it cannot yet.
    void judgeAckDrops();
    // Main thread: what was applied in an ended epoch but not heard: its log
    // entries go (a return moves to the epoch the transport went on in) and
    // its slots are voided, to be placed again (placeLaunchesAgain).
    void takeBackUnheard();
    // Main thread: an applied slot of an ended epoch still to be taken back
    // (unheard, or that epoch's end not known yet): never reused meanwhile.
    bool unheardApplied(const LaunchSlot& s) const;
    // The switch frame of `track`'s launches in `plan` (its target plus the
    // channel's shift, as launch.state and the take-back compare).
    static std::int64_t launchShift(const detail::Plan* plan, model::Id track);
    // A slot's key (LaunchSlot::key), or, before any executor set it, its
    // target plus the channel's shift in `plan`.
    static std::int64_t slotKey(const LaunchSlot& s, const detail::Plan* plan) SUPPLE_RT;
    // Whether each entry (in the log's order) is a return to the
    // arrangement an executor acked as it adopted a plan without the
    // track's clip (carryLaunch): at a frame it shares with a launch it
    // sorts first, since a launch there was applied after the adoption.
    // Beside each entry, in the log's order: whether it is a return; its
    // switch frame as heard (its ack's key; a return the main thread logs:
    // its frame plus the channel's shift); whether it was judged heard (then
    // never judged again: round 203 F1); and the slot and generation it
    // applied (none: a return), whose verdict judges it.
    struct LogMeta {
        bool isReturn = false;
        std::int64_t key = 0;
        bool settled = false;
        int slot = -1;
        std::uint64_t generation = 0;
    };
    // Whether entry `i` was heard: nullopt while its verdict is not in.
    std::optional<bool> entryHeard(std::size_t i) const;
    // Drain the executors' acknowledgements into the ordered log.
    void readLaunchAcks();
    void serviceLaunchesRest();
    bool slotReusable(const LaunchSlot& s, std::uint64_t st, std::uint64_t current,
                      const detail::Plan* plan) const;
    void readHeardEnds() const;
    // `epoch`'s judged end: nullopt while not judged yet; an inner nullopt
    // when it was lost (unheard).
    std::optional<std::optional<std::int64_t>> judgedEnd(std::uint64_t epoch) const;
    // Main thread: the returns logged, by track, epoch and plan generation:
    // one acked twice is logged once.
    struct ReturnKey {
        model::Id track;
        std::uint64_t epoch = 0, generation = 0;
        bool operator==(const ReturnKey&) const = default;
    };
    // Main thread: under a playrate, a published plan without a track's
    // clip, which its executor adopts at `stream` (its handAt) of `epoch`:
    // the song frame of its return, placed when it is published, before
    // the song passes it, on the launches' convention (the next whole song
    // sample, placeRateLaunch with quantize none). The ack takes it only on
    // the same epoch and stream (round 174, return-ack risk 2).
    struct ReturnPlace {
        model::Id track;
        std::uint64_t generation = 0, epoch = 0;
        std::int64_t stream = 0;
        LaunchPlaced placed;
    };
    void noteReturnGuess(std::uint64_t epoch, std::int64_t song);
    void logReturn(const LaunchAck& ack);
    bool pluginFailedNow() const;  // a failed or refused instance of the version's fx
    void sortLaunchLog(std::size_t sorted);
    // Each track whose newest entry the latest plan cannot play any more
    // (its clip, or all its players, gone), in track order.
    std::vector<model::Id> tracksLosingLaunch(const detail::Plan* plan) const;
    // The rate controls of the plan last checked (serviceLaunches): a
    // change voids the launches placed on the old trajectory.
    struct LaunchRateControls {
        bool enabled = false, sync = false;
        double scalar = 1;
        std::vector<double> points;  // sample, value pairs
        bool operator==(const LaunchRateControls&) const = default;
    };
    // Executors: applies the launches due at `stream` to this class's nodes
    // of `p`, marks those already past as missed, and returns the frames
    // until the next one (at most `k`).
    std::uint32_t launchesAt(detail::Plan& p, NodeClass cls, std::uint64_t epoch,
                             std::int64_t stream, std::uint32_t k, Side side) SUPPLE_RT;
    // Executors: `mine` (classes) are finished with an applied slot.
    void launchDone(LaunchSlot& slot, ExecutorMask mine) SUPPLE_RT;
    // Main thread: whether every executor running one of `track`'s launch
    // targets in `plan` has a horizon at or before `target` in `epoch`
    // (read after the slot is published).
    // A request's refusal against `plan` (launch(), launchRefusal()).
    std::optional<Error> launchRefused(const detail::Plan& plan, const LaunchRequest& r) const;
    bool launchHorizonsAllow(const detail::Plan& plan, const LaunchRequest& r, std::uint64_t epoch,
                             std::int64_t target) const;
    // Main thread (service): collects acks, re-places missed launches and
    // those of an old epoch.
    void serviceLaunches();
    // Main thread: places again the missed launches and those of an ended
    // epoch (from serviceLaunches, and from play()).
    void placeLaunchesAgain();
    void placeForRelocation(std::uint64_t epoch, std::int64_t pos);
    // Renderer: whether a launch waiting to be placed again in `epoch` at
    // againAt has its first frame on the renderer's targets before `end`;
    // with `giveUp`, such launches are given up instead (placed later by the
    // usual rule), counted and marking the capture.
    bool launchHeldForAgain(detail::Plan& p, std::uint64_t epoch, std::int64_t end,
                            bool giveUp) SUPPLE_RT;
    // Main thread: launches taken back and placed again later than queued,
    // by cause: the renderer gave its hold up (launchAgainOutlasted_), the
    // frame worked out was no longer allowed when placed (an executor's
    // horizon had passed it), or no frame could be worked out (a loop change
    // on a plain plan: where its epoch begins is the callback's, unknown to
    // the main thread; round 227).
    enum { kLaterGivenUp, kLaterPassed, kLaterNoFrame };
    static constexpr int kAgainFrame = 0, kAgainNoFrame = 1;
    void markNoFrame();
    // Main thread, from play() and playCountIn(): under rate scheduling,
    // the seek to the play position, unless transport.stop prepared it and
    // it is not stale, then the stopped launches placed again (D1). False:
    // the seek failed (a warning says why).
    bool seekToPlayStart();
    struct LaunchClock;
    bool launchClock(LaunchClock& out) const;
    // Main thread: the capture (captureLaunches). `pending`: its start is
    // not placed yet (relocating, or a relocation before it ran).
    struct CaptureState {
        bool on = false, any = false, pending = false;
        // An end it ends at once heard there (service): its own quantized
        // end (captureLaunches). settleCaptureEnd() sets these three.
        bool ending = false;
        double endBeat = 0;
        bool userEnding = false;
        std::int64_t userEndSong = 0;
        double userEndBeat = 0;
        std::uint64_t epoch = 0;
        // Its start and end on the song's running count (heardSong), and the
        // song sample it began at.
        std::int64_t startSong = 0, endSong = 0, startSample = 0;
        std::int64_t startStream = 0;  // its epoch's stream frame where it began
        LoopRange loop;
        bool placed = false;  // LaunchCapture's
        std::uint64_t version = 0, committedIn = 0;
        // As heard (CaptureFacts): the counters as it began, and the facts,
        // fixed once it ended (`closed`).
        CaptureFacts facts;
        std::uint64_t misses = 0, bridgeLate = 0, xruns = 0, errors = 0;
        bool closed = false;
        bool inNoteJudged = false;  // began_in_note decided (judgeCaptureInNote)
    };
    CaptureFacts captureFacts() const;  // the running capture's so far, or the ended one's
    // began_in_note, judged once with the plan playing then: as it is placed,
    // or once every launch due before its start is in the log (`now`: at
    // its end, with what is known).
    void judgeCaptureInNote(bool now);
    bool captureBeganInNote() const;
    void closeCapture();  // it ended: fixes its facts
    // A load while a capture runs: what the edit changed (Engine::load).
    void captureEdit(const model::Session& before, const model::Session& after);
    void placeCapture();       // a pending start, once the clock reads
    void settleCaptureEnd();   // ending/endSong/endBeat from the quantized end
    void captureRelocating();  // writeTransport: a relocation is coming
    // A quantized end heard: it ends there. Service runs it, and so do
    // captureRelocating and captureLaunches first.
    void captureEnding();
    std::int64_t captureHeard() const;  // the capture epoch's song count heard
    Result<LaunchPlaced> placeLaunch(std::span<const LaunchRequest> requests,
                                     model::LaunchQuantize quantize,
                                     const LaunchClock* batch = nullptr) const;
    // A retried launch keeps its slot and order. One service pass works from
    // one clock, even when publishing a slot lets the renderer advance.
    Result<LaunchPlaced> queueLaunches(std::span<const LaunchRequest> requests,
                                       model::LaunchQuantize quantize, LaunchSlot* into,
                                       const LaunchClock* batch);
    // False when every published slot missed its frame.
    Result<bool> publishLaunch(std::span<const LaunchRequest> requests,
                               model::LaunchQuantize quantize, const LaunchPlaced& placed,
                               LaunchSlot* into);
    // A waiting slot whose launch a newer one on its track replaced: freed.
    void freeLaunchSlot(LaunchSlot& s, std::uint64_t st);
    bool replaced(const LaunchSlot& s) const;
    // placeLaunch on a playrate plan while playing (S3): the first stream
    // frame at or after `floor` whose song position, on a copy of the
    // running rate timeline, reaches the quantize boundary.
    Result<LaunchPlaced> placeRateLaunch(const detail::Plan& plan, std::uint64_t epoch,
                                         std::int64_t floor, model::LaunchQuantize quantize) const;
    // Main thread: voids the pending launches of the current epoch whose
    // target lies at or past device frame `device` of the running rate
    // timeline (a control edit from there), for service to place again.
    void voidRateLaunches(std::int64_t device);
    // Main thread: the song's running count as the executors last published
    // it in `epoch` (LaunchLogEntry::songFrame's unit), with the stream it
    // was heard at and the loop it wraps by; none before the epoch played.
    struct HeardSong {
        double song = 0;
        std::int64_t stream = 0, loopStart = 0, loopEnd = 0;
        bool looping = false;
    };
    std::optional<HeardSong> heardSong(std::uint64_t epoch) const;
    // Main thread, on a unity plan: the song count at stream 0 of `clock`'s
    // epoch (it moves with the stream there).
    std::int64_t unitySongBase(const LaunchClock& clock) const;

    // The capacity the executors' instance lists are preallocated with
    // (ExecutorState::processing_): they never grow on the audio path.
    static constexpr std::size_t kMaxInstances = 4096;
    void wakeRenderer() SUPPLE_RT;
    void wakeRendererConsumed() SUPPLE_RT;
    std::int64_t rendererSpaceTarget(std::uint64_t epoch) const;
    bool rendererHasRoom(std::uint64_t epoch) const;
    std::chrono::steady_clock::duration rendererSafetyTimeout() const;
    static std::chrono::steady_clock::time_point stoppedRenderDeadline(
        std::chrono::steady_clock::time_point next, std::chrono::steady_clock::time_point last,
        bool requested);
    static std::chrono::steady_clock::time_point rendererDeadline(
        std::chrono::steady_clock::time_point now, std::chrono::steady_clock::time_point idleNext,
        bool idleWork, std::chrono::steady_clock::duration safetyTimeout);
    void publishRateClock(detail::Plan& plan, std::int64_t device, std::int64_t stream,
                          std::uint64_t epoch, bool live) SUPPLE_RT;
    detail::PlayedRateClock readRateClock() const;
    Status prepareRatePlan(detail::Plan& plan);
    // Classify a live edit once, before publishing any part of it.
    bool tryLiveEdit(const model::Session& session, const std::filesystem::path& projectDir);
    bool applyScalarRate(detail::Plan& plan, double saved);
    bool applyMixValues(detail::Plan& plan, const model::Session& session);
    bool applyPatches(const model::Session& session, const std::vector<model::Id>& changed);
    bool releasesStaleCurve() const;  // a load must compile
    void applyPendingHolds();         // after a shortcut that publishes no plan

    // --- State, by owner (ADR-0107) ---
    // Every data member sits with the thread that may touch it, or in Shared
    // under the protocol by which two threads do. Declared so that the start
    // constants (the helper pools and the ring) are destroyed first; stop(),
    // which ~Engine() runs, has joined every thread before then.

    // Set by the constructor for the engine's life.
    InstancePool& plugins_;
    MediaCache& media_;

    // The main thread's (the control thread: commands, load(), service(),
    // start() and stop()). The test hooks are set on it by the tests; two of
    // them are atomics the renderer reads.
    struct ControlState {
        SyncConfig syncConfig_;
        double syncScale_ = 1.0;
        std::vector<std::unique_ptr<detail::SyncRuntime>> syncRuntimes_;
        std::uint32_t syncRuntimeIds_ = 0;                            // main thread
        std::deque<std::unique_ptr<AuditionRequest>> auditionOwned_;  // main thread
        std::uint64_t auditionSerial_ = 0;                            // main thread
        std::vector<PluginOutput> idleOutputs_;                       // bounded main-thread queue
        std::uint64_t modDeferredWarned_ = 0;  // main thread: what service() has reported
        std::uint64_t idleOutputDrops_ = 0;
        bool notificationReload_ = false;
        // A reload service() wanted while an edit was deferred: the next
        // published compile carries it; a failed deferred one leaves it to
        // one reload of the session that plays.
        bool reloadOwed_ = false;
        MidiPortPreferences midiInputsPreferences_, midiOutputsPreferences_;
        bool midiSettingsDirty_ = false;
        Backend* backend_ = nullptr;
        // Plans: published by the main thread, freed once no executor can use
        // them (both acknowledged a newer generation).
        std::vector<std::unique_ptr<detail::Plan>> plans_;
        std::vector<std::unique_ptr<detail::ChunkRing>> ringPool_;  // main thread (recycleRings)
        std::unique_ptr<detail::BufferPool> bufferPool_;  // main thread (collectPlans, prepare)
        // Plans carry a generation; the audio thread stores it here after adopt()
        // has stopped the instances the plan dropped. service() prunes only then.
        std::uint64_t publishedGen_ = 0;
        // Tests only (EngineTestAccess): runs inside service() right after the
        // old plans are collected, where an executor may adopt a newer plan.
        void (*afterCollectForTests_)(void*) = nullptr;
        void* afterCollectContext_ = nullptr;
        // Tests only (EngineTestAccess): changes the verifier's second compile
        // (EngineOptions::verifyPlans) before the two are compared.
        void (*secondCompileForTests_)(detail::Plan&) = nullptr;
        // Tests only (EngineTestAccess): runs between the verifier's two
        // compiles, where a plug-in may ask for a restart.
        void (*betweenCompilesForTests_)(void*) = nullptr;
        void* betweenCompilesContext_ = nullptr;
        // Tests only (EngineTestAccess): runs in launch() between publishing
        // the slots and deciding them, as a main thread preempted there.
        void (*launchCommitForTests_)(void*) = nullptr;
        void* launchCommitContext_ = nullptr;
        // Tests only (EngineTestAccess): runs in publishLaunch with each slot
        // written and not yet pending (free, its new generation), as a main
        // thread preempted there.
        void (*launchWrittenForTests_)(void*) = nullptr;
        void* launchWrittenContext_ = nullptr;
        // Tests only (EngineTestAccess): this many of the next prepareRatePlan
        // attempts are late, as if the renderer had passed their hand, so they
        // prepare again (the third fails, and a recovery seek follows).
        int lateAttemptsForTests_ = 0;
        bool bridgedLive_ = false;  // main thread (bridgedLive())
        // The session the engine plays: the newest published plan's, or a mix or
        // scalar edit of it. A playrate-deferred edit sets it before any plan
        // exists; rateDeferredFrom_ then holds the one it replaced, which load()
        // puts back if the deferred edit fails to compile (review 37 F1).
        std::shared_ptr<const model::Session> latest_;
        std::uint64_t launchAcksDropSeen_ = 0;
        // Sticky: a launch ack was lost, so the log may miss a launch any later
        // capture's frame 0 depends on, for the engine's life.
        bool launchAcksLost_ = false;
        std::uint64_t launchUnsettledSeen_ = 0;
        std::uint64_t launchTakeBackUnknownSeen_ = 0, launchUndoLostSeen_ = 0;
        std::uint64_t launchAckDropsUnknownSeen_ = 0;
        std::vector<AckDrop> launchAckDropsWaiting_;  // main thread: not yet judged
        std::vector<LaunchLogEntry> launchLog_;
        std::vector<LogMeta> launchMeta_;
        bool launchAcksAdded_ = false;  // acks came since the last service
        // Main thread: each ended epoch's hearing end, copied from the ring the
        // first time a service reads it (absent: the ring entry was reused
        // before any service read it, taken as unheard); epochs from
        // `judgedUpTo_` on are not judged yet.
        mutable std::map<std::uint64_t, std::optional<std::int64_t>> judgedEnds_;
        mutable std::uint64_t judgedUpTo_ = 0;
        std::vector<ReturnKey> returnKeys_;
        std::uint64_t returnAcksDuplicated_ = 0;  // the guard fired: carries overlapped (risk 6)
        std::vector<ReturnPlace> returnPlaces_;
        std::uint64_t returnAcksDropSeen_ = 0;  // returnAcksDropped_ as last handled
        // The latest song frame a return was guessed at (a lost ack's fallback,
        // or an ack whose frame could not be placed), in its epoch: a capture
        // placed before it is not as heard either (round 176 F4).
        std::uint64_t returnGuessEpoch_ = UINT64_MAX;
        std::int64_t returnGuessSong_ = INT64_MIN;
        std::uint64_t launchCheckedGen_ = UINT64_MAX;  // the plan generation last checked
        LaunchRateControls launchRateControls_;
        // Main thread, inside play() only: the epoch its seek to the play
        // position begins, and that position. While set, a stopped launch
        // clock reads the start of that epoch, so a launch placed while
        // stopped still starts at the play start (the builder's song journey
        // 2, D1).
        std::optional<std::pair<std::uint64_t, std::int64_t>> playStart_;
        // Main thread: a seek while playing is beginning epoch `first` at song
        // sample `second`: launches are placed in it before it is published
        // (placeForRelocation; round 227).
        std::optional<std::pair<std::uint64_t, std::int64_t>> relocating_;
        std::array<std::uint64_t, 3> launchPlacedLater_{};
        // Main thread: a scalar playrate edit while stopped made the seek
        // transport.stop prepared stale (it holds the old rate: D2).
        bool preparedSeekStale_ = false;
        CaptureState capture_;
        // Main thread: each track's newest launch, by the order launches were
        // made in; one taken back that a newer launch on its track replaced is
        // dropped, not placed again (round 207 F1).
        std::uint64_t launchOrderNext_ = 0;
        std::map<std::uint32_t, std::uint64_t> launchNewest_;
        std::optional<std::shared_ptr<const model::Session>> rateDeferredFrom_;
        // Whether a refused playrate move was pending when the deferral began:
        // the restore puts it back with rateDeferredFrom_ (review 37c F1).
        bool rateDeferredScalarPending_ = false;
        std::optional<Error> unplayedEdit_;  // takeUnplayedEdit()
        // The session the newest published plan was compiled from: what the
        // prune keeps, whatever latest_ names.
        std::shared_ptr<const model::Session> compiled_;
        bool prunePending_ = false;
        std::uint32_t outputLatency_ = 0;
        // The device's period and latencies as last read (takeDevice), the
        // render-ahead warning standing for them (also in startWarnings_),
        // and the output latency service() last compiled a plan for. Reset
        // by start().
        struct DeviceTiming {
            std::uint32_t period = 0, outputLatency = 0, inputLatency = 0;
        };
        DeviceTiming device_;
        std::string horizonWarning_;
        std::int64_t deviceCompiledFor_ = -1;
        std::vector<std::string> warnings_;
        std::vector<model::Id> dirtyStates_;
#if defined(__APPLE__)
        // macOS without a device policy: whether the pool and the renderer set the
        // background policy on themselves as they started (start(), ADR-0026).
        Status selfApplied_;
#endif
        std::vector<std::string> startWarnings_;  // scheduling fallbacks, kept with plan warnings
        Scheduling scheduling_;
        std::thread renderer_;
        std::optional<double> rateSeekTarget_;
        std::optional<LoopRange> rateLoopTarget_;
        detail::Plan* ratePreparedTail_ = nullptr;  // control thread only
        std::uint64_t rateReseekServiced_ = 0;      // control thread only
        bool rateDeferred_ = false;
        bool scalarPending_ = false;
        // Control thread: audio played at the latest scalar playrate move.
        std::int64_t scalarHeard_ = 0;
        std::uint64_t scalarHeardEpoch_ = UINT64_MAX;
        std::filesystem::path rateDeferredDir_;
        std::vector<model::EnvTarget> writeHolds_, staleCurves_;
        std::uint64_t mixEdits_ = 0;
        std::uint64_t verifiedPlans_ = 0;
        // ADR-0093: the stream position, in this epoch, by which the renderer has
        // taken the last published edit it reads (applyMixValues).
        std::uint64_t renderedAheadEpoch_ = 0;
        std::int64_t renderedAheadUntil_ = 0;
        std::uint64_t patchEdits_ = 0;
        bool holdsPending_ = false;  // writeHolds_ not yet in the newest plan
        // Released since the last publishMix/seedMix, without duplicates.
        std::vector<model::EnvTarget> releasedHolds_;
        double ratePreparationSeconds_ = 0;
        std::unique_ptr<detail::Recorder> recorderOwned_;  // recording (Shared::Recording)
        std::vector<RecordedTake> stoppedTakes_;  // main thread; retained until stopRecording()
        std::vector<RecordingMaster> recordingMasters_;  // main thread (ADR-0057)
    };
    ControlState control_;

    // Touched by more than one thread: one struct per protocol, its writers
    // and readers named in its comment.
    struct Shared {
        // Transport (ADR-0015): the main thread writes (play, pause, seek,
        // setLoop); the executors read the epoch with its seek and loop under
        // xportSeq_ (readTransport).
        struct Transport {
            // Transport requests: coalescing atomics (the latest request wins and none
            // is ever dropped), read by the audio thread at the start of each cycle.
            // The seek target and the loop change only with the epoch, and the play
            // request with the epoch or alone (play, playCountIn), under the sequence
            // lock below; the executors read the play request only there, with the
            // epoch it belongs to, and the main thread's readers directly.
            std::atomic<bool> wantPlaying_{false};
            std::atomic<std::int64_t> seekSample_{0};
            std::atomic<std::uint64_t> seekSeq_{0};
            // main thread: the epoch the last seek opened
            std::atomic<std::uint64_t> seekEpoch_{0};
            std::atomic<std::uint64_t> epoch_{0};  // main thread: seek, pause, setLoop
            // Epoch bumps (seek, pause, setLoop) with the seek target and the loop,
            // and play requests with a count-in's, written by the main thread alone
            // under one sequence lock (odd while writing), so an executor starting
            // an epoch gets exactly its seek, loop and play request (ADR-0015).
            std::atomic<std::uint64_t> xportSeq_{0};
            std::atomic<std::int64_t> loopStart_{0}, loopEnd_{0};
            std::atomic<bool> loopOn_{false};
        };
        Transport xport;

        // Plans and edits handed between threads: the main thread publishes plans
        // (latestPlan_), rate plans (ratePlanRequests_, to the renderer), patch
        // sequences and the live helpers; the renderer hands plans to the
        // callback (handPlan_, planHandoffs_); the executors publish the
        // generations they adopted (stoppedGen_, callbackGen_), which the main
        // thread's collection reads.
        struct Handoff {
            std::atomic<detail::Plan*> latestPlan_{nullptr};
            std::atomic<detail::Plan*> handPlan_{nullptr};  // renderer -> callback (ADR-0014)
            std::atomic<std::uint64_t> callbackGen_{0};     // the callback's plan generation
            std::atomic<std::uint64_t> stoppedGen_{0};
            // Rendered plans cannot be coalesced: callback-owned sources must consume
            // every clock trajectory already represented in frontier/master audio.
            SpscRing<detail::Plan*, 1024> planHandoffs_;
            // Control producer -> renderer consumer. Converter preparation is complete
            // before publication; the renderer preserves these scheduled trajectories.
            SpscRing<detail::Plan*, 1024> ratePlanRequests_;
            std::atomic<detail::LiveWorkers*> liveWorkersReady_{nullptr};
            // Moved before and after applyPatches applies patches (odd in between);
            // executors read it before each block they process and stamp that
            // block's plug-in outputs with it. The app drops any other stamp.
            std::atomic<std::uint64_t> patchSeq_{0};
            static_assert(
                std::atomic<std::uint64_t>::is_always_lock_free);  // read on the audio path
        };
        Handoff handoff;

        // The renderer's progress, holds and wakes: the renderer writes where it is
        // (epochDone_, epochStart_, renderedStream_) and why it holds; the
        // callback and the main thread read them and wake it (rendererEvent_,
        // rendererWakeAt_). The main thread sets the horizon (primeAhead_) and
        // the test holds.
        // holding so (awaitRendered: as full)
        struct Rendered {
            std::atomic<bool> rendererLaunchHeld_{false};
            // The callback's newest epoch entry (heardEndsEntered_) as the renderer
            // decided that hold: an entry since records the end the hold waits for,
            // so the hold is no longer known until the renderer looks again (round
            // 219 F3).
            std::atomic<std::uint64_t> rendererHeldEntered_{0};
            // Holding so (awaitRendered: as full), and the holds given up because
            // the callback had played all it had rendered (round 227).
            std::atomic<bool> rendererAgainHeld_{false};
            // Event word when the renderer decided to wait for space or for
            // a launch placed again. A wake can invalidate either decision
            // before the renderer has had time to disarm its callback wake.
            std::atomic<std::uint32_t> rendererHeldAtEvent_{0};
            std::atomic<std::uint32_t> rendererEvent_{0};
            // One-shot stream threshold, or INT64_MAX while not waiting for space.
            std::atomic<std::int64_t> rendererWakeAt_{INT64_MAX};
            std::atomic<bool> hold_{false};
            std::atomic<bool> holdSeen_{false};
            // Tests: holdRendererFrom().
            std::atomic<std::int64_t> holdFrom_{INT64_MAX};
            // The render-ahead horizon (ADR-0012): how far the renderer
            // renders ahead of what the callback played, and the most the
            // callback's pre-roll waits for. The main thread sets it as the
            // device starts and whenever its period moves (setHorizon;
            // StartConstants::aheadFrames_ is its own copy); INT64_MAX before.
            // With it the device's period, for the pre-roll (prerollFrames).
            std::atomic<std::int64_t> primeAhead_{INT64_MAX};
            std::atomic<std::int64_t> primePeriod_{0};
            std::atomic<std::uint64_t> epochDone_{0};  // renderer: the epoch it has relocated for
            std::atomic<std::int64_t> epochStart_{0};  // ... and where that epoch starts
            std::atomic<std::int64_t> renderedStream_{0};  // renderer: frames rendered in the epoch
        };
        Rendered rendered;

        // The callback's progress: the device callback writes what it has played
        // (stream, position and epoch, the timeline and rate clock, where each
        // epoch's hearing ended, cycles, its thread); the main thread and the
        // renderer read it.
        struct Played {
            std::array<HeardEnd, 64> heardEnds_{};
            // the newest epoch the callback entered
            std::atomic<std::uint64_t> heardEndsEntered_{0};
            std::atomic<std::int64_t> reportedPos_{0};
            std::atomic<bool> reportedPlaying_{false};
            std::atomic<std::uint64_t> cycles_{0};
            std::atomic<std::uint64_t> rtEpochSeen_{0};
            std::atomic<std::int64_t> rtPos_{0};        // after the last frame played...
            std::atomic<double> effectivePlayrate_{1};  // consumed output, never render lookahead
            std::atomic<double> rtTimeline_{0};
            std::atomic<std::uint64_t> timelineEpoch_{0};
            // detail::PlayedRateClock::Words, behind rateClockSequence_
            std::array<std::atomic<std::uint64_t>, 13> rateClockWords_{};
            std::atomic<std::uint64_t> rateClockSequence_{0};
            std::atomic<std::int64_t> rtStream_{0};     // (frames played in the epoch)
            std::atomic<std::uint64_t> rtPosEpoch_{0};  // ...in this epoch
            // Linux only, for start-time CPU placement and deadlineThreads().
            std::atomic<std::thread::native_handle_type> callbackThread_{};
        };
        Played played;

        // The clip launcher's exchange (launch_runtime.cpp, ADR-0097): the main
        // thread publishes slots; the executors decide them, ack through the
        // rings, store their horizons and count; the main thread reads. The
        // PerSide arrays not named for the exchange are executor-private:
        // element [s] is touched by side s alone.
        struct Launch {
            // a full ring: the main thread falls back
            std::atomic<std::uint64_t> returnAcksDropped_{0};
            // A launch ack a full ring dropped (the executor counts it, nothing
            // else); the main thread warns and marks captures (serviceLaunches).
            std::atomic<std::uint64_t> launchAcksDropped_{0};
            std::unique_ptr<std::array<LaunchSlot, kLaunchSlots>> launchSlots_ =
                std::make_unique<std::array<LaunchSlot, kLaunchSlots>>();
            // Slots the executors still act on (pending, committed, or applied and
            // not yet done): they skip the queue at 0.
            std::atomic<std::uint32_t> launchesQueued_{0};
            PerSide<LaunchHorizon> launchHorizon_{};
            // Executor-private, by class: the epoch and stream of its last
            // launchesAt, so that a relocated executor knows which of its targets
            // of an applied launch it switched before leaving the epoch.
            PerSide<std::uint64_t> launchLastEpoch_{};
            PerSide<std::int64_t> launchLastStream_{};
            PerSide<bool> launchLastValid_{};
            // Executor-private, by class: the epoch it last left and where its
            // hearing ended, as that executor took it (the callback as it leaves
            // the epoch, the renderer in relocate once the callback has left it).
            PerSide<std::uint64_t> launchLeftEpoch_{{UINT64_MAX, UINT64_MAX}};
            PerSide<std::int64_t> launchLeftEnd_{};
            std::array<std::atomic<std::uint64_t>, 3> launchPlayStartMissed_{};
            std::array<std::atomic<std::uint64_t>, 2> launchPassedPending_{};
            // Counted where a verdict came late or had to be taken as unheard (a
            // renderer that went on before the callback left the epoch, an end
            // reused before it was read): a capture over it is not as heard
            // (launch_unsettled).
            mutable std::atomic<std::uint64_t> launchUnsettled_{0};
            // Counted by the executors, warned once each by service: a take-back
            // over an epoch whose hearing end was unknown (heard was assumed), and
            // one that needed a record a full ring had dropped (not exact).
            std::atomic<std::uint64_t> launchTakeBackUnknown_{0}, launchUndoLost_{0};
            PerSide<std::unique_ptr<SpscRing<AckDrop, 64>>> launchAckDrops_{
                {std::make_unique<SpscRing<AckDrop, 64>>(),
                 std::make_unique<SpscRing<AckDrop, 64>>()}};
            std::atomic<std::uint64_t> launchAckDropsUnknown_{0};
            std::unique_ptr<SpscRing<LaunchAck, 1024>> rendererLaunchAcks_ =
                std::make_unique<SpscRing<LaunchAck, 1024>>();
            std::unique_ptr<SpscRing<LaunchAck, 1024>> callbackLaunchAcks_ =
                std::make_unique<SpscRing<LaunchAck, 1024>>();
            // The renderer's span after a late leave, until its settle (round 203
            // F2): the epoch it went on in and the stream where it settled
            // (INT64_MAX until then, and for good when that epoch ended first; a
            // settle in a later epoch is not its end: round 225); a capture begun
            // over it is not as heard, fixed as the capture is placed.
            std::atomic<std::uint64_t> launchLateEpoch_{UINT64_MAX};
            std::atomic<std::int64_t> launchLateEnd_{INT64_MAX};
            std::atomic<std::uint64_t> launchAgainOutlasted_{0};
        };
        Launch launch;

        // Outputs and meters: the executors push plug-in outputs, control MIDI and
        // meter entries and count what they drop; the main thread drains them
        // and arms the output wake. meters_ is set by start() before the
        // backend runs.
        struct Outputs {
            std::unique_ptr<SpscRing<ControlMidiEvent, kControlRing>> controlMidi_ =
                std::make_unique<SpscRing<ControlMidiEvent, kControlRing>>();
            std::atomic<std::uint64_t> controlDrops_{0};
            std::unique_ptr<OutputQueue> rendererOutputs_, callbackOutputs_;
            std::atomic<std::uint64_t> outputDrops_{0}, voiceDrops_{0};
            std::atomic<std::uint64_t> modDeferred_{0};
            std::array<std::atomic<std::uint64_t>, kDroppedFx> droppedFx_{};
            std::atomic<std::uint32_t> droppedFxCount_{0};
            std::atomic<bool> droppedFxAll_{false};
            std::atomic<std::uint64_t> outputWakeSerial_{0}, outputWakeEpoch_{0};
            std::atomic<std::int64_t> outputWakeAt_{INT64_MAX};
            // The meter bank (P5.3c): created by start(), kept across plan swaps, and
            // written by the renderer and the callback.
            std::shared_ptr<MeterBank> meters_;
        };
        Outputs outputs;

        // Counters: the executors and the callback count, the main thread reads.
        struct Counters {
            std::atomic<std::uint64_t> processErrors_{0};
            std::atomic<std::uint64_t> misses_{0};
            std::atomic<std::uint64_t> bridgeLate_{0};
            std::atomic<std::uint64_t> overrunLateWait_{0}, overrunSlowBridge_{0},
                overrunNotWaiting_{0};
            std::atomic<std::int64_t> longestBridgedCycle_{0};
            std::unique_ptr<detail::DeadlineStats> deadlines_;  // set by the constructor
        };
        Counters counters;

        // External sync (ADR-0071, ADR-0073): the main thread publishes runtimes
        // and asks for the farewell; the callback adopts them and publishes its
        // status words, latencies and output counts.
        struct Sync {
            std::atomic<detail::SyncRuntime*> syncNext_{nullptr}, syncAdopted_{nullptr};
            std::atomic<std::int64_t> syncOutputLatency_{0}, syncInputLatency_{0},
                syncPlanLatency_{0}, syncAudioLead_{0};
            std::array<std::atomic<std::uint64_t>, kMaxSyncOutputs> syncOutSent_{},
                syncOutDropped_{};
            // Engine stop: the main thread asks the callback for the runtime's
            // farewell (Stop to running slaves) and waits for it (ADR-0073 §9).
            std::atomic<bool> syncFarewell_{false}, syncTransportRunning_{false};
            std::atomic<std::uint32_t> syncFarewells_{0};
            std::array<std::atomic<std::uint64_t>, kSyncWords> syncWords_{};
            std::atomic<std::uint64_t> syncSeq_{0};
        };
        Sync sync;

        // File audition (ADR-0094): the main thread publishes requests; the
        // callback reports what it plays and what it took.
        struct Audition {
            std::atomic<const AuditionRequest*> auditionNext_{nullptr};
            std::atomic<std::uint64_t> auditionKeep_{0}, auditionPlaying_{0}, auditionTaken_{0};
            std::atomic<std::int64_t> auditionPosition_{0};
        };
        Audition audition;

        // Metronome and count-in: the main thread sets them; the callback takes
        // them at the start of a cycle.
        struct CountIn {
            std::atomic<bool> metroOn_{false};
            std::atomic<float> metroGain_{0.5f};
            // Count-in (playCountIn): requested by the main thread with its play
            // request under Transport::xportSeq_ (countSeq_ changes on a
            // count-in or a pause, which cancels it), taken
            // by the audio thread at the start of a cycle.
            std::atomic<std::int64_t> countFrames_{0}, countBeat_{1};
            std::atomic<int> countBar_{4};
            std::atomic<std::uint64_t> countSeq_{0};
            std::atomic<bool> counting_{false};
        };
        CountIn count;

        // Playrate scheduling: the main thread writes rateScheduling_ (the renderer
        // reads it) and the safe stream (the executors' publishRateClock reads
        // it, and raises rateDeferredWake_ for the main thread); the renderer
        // asks the main thread for a fresh seek (rateReseekGeneration_).
        struct Rate {
            std::atomic<bool> rateScheduling_{false};
            std::atomic<std::int64_t> rateSafeStream_{0};
            std::atomic<std::uint64_t> rateSafeEpoch_{0};
            // Renderer asks the control thread to prepare a fresh seek for an edit it
            // cannot adopt continuously. Keep playing the old plan; never spin/retry.
            std::atomic<std::uint64_t> rateReseekGeneration_{0};
            std::atomic<bool> rateDeferredWake_{false};
        };
        Rate rate;

        // Recording: the main thread sets recorder_; the callback captures while it
        // is set. cycleSeq_ is odd while a callback runs (seq_cst with
        // recorder_, so stopRecording knows when no callback can still hold the
        // recorder).
        struct Recording {
            std::atomic<detail::Recorder*> recorder_{nullptr};
            std::atomic<std::uint64_t> cycleSeq_{0};
        };
        Recording recording;

        // Shutdown: the main thread asks (shutdownRequested_, rendererQuit_); the
        // audio thread acknowledges (shutDown_). The main thread records the
        // outcome (stoppedOnAudioThread_) once the executors have joined.
        struct Shutdown {
            std::atomic<bool> shutdownRequested_{false};
            std::atomic<bool> shutDown_{false};
            std::atomic<bool> stoppedOnAudioThread_{false};
            std::atomic<bool> rendererQuit_{false};
        };
        Shutdown shutdown;

        // Test hooks the executors read (EngineTestAccess), set by the tests'
        // thread: the atomics at any time, the hook and its context between
        // a manual backend's cycles.
        struct TestHooks {
            // Runs in the in-callback executor's cycle right after it takes a
            // new epoch, as a main thread acting during that cycle (the hook
            // disables RealtimeSanitizer itself).
            void (*epochTakenForTests_)(void*) = nullptr;
            void* epochTakenContext_ = nullptr;
            // The renderer's launch acks are dropped as by a full ring.
            std::atomic<bool> dropRendererAcksForTests_{false};
            // The renderer's leave of an epoch acts as when its wait for the
            // callback timed out (round 201 F2), without a clock.
            std::atomic<bool> rendererLeaveLateForTests_{false};
            // The test driver still runs while the renderer settles a late
            // leave. Publish this transition without exposing RendererState.
            std::atomic<bool> rendererLeavePendingForTests_{false};
            // relocate()'s waits for the callback to enter an epoch end only
            // at a wake or the renderer's quit, never at their timeout, and
            // awaitRendered() does not wake a renderer still relocating
            // (ADR-0107 F3): a missed wake hangs the test.
            std::atomic<bool> patientRelocateForTests_{false};
        };
        TestHooks testHooks;
    };
    Shared shared_;

    // The device callback's (the audio thread), beyond its executors' own.
    struct CallbackState {
        detail::SyncRuntime* syncRt_ = nullptr;  // audio thread
        std::int64_t syncDevice_ = 0;            // audio thread: device frames since start
        bool syncPlayed_ = false;                // audio thread: the previous cycle played
        // Audio thread: the request last taken, the voice playing and the one
        // fading out (a newer request cuts an older fade).
        const AuditionRequest* auditionSeen_ = nullptr;
        AuditionPlay auditionPlay_, auditionFade_;
        std::uint32_t auditionFadeLeft_ = 0, auditionFadeFrames_ = 0;
        // The click sounding now (audio thread only).
        std::int64_t clickAge_ = -1, clickLength_ = 0;
        double clickPhase_ = 0, clickStep_ = 0;
        float clickAmp_ = 0, clickEnv_ = 0, clickDecay_ = 0;
        // One snapshot for the entire callback, including a cycle split by
        // the end of a count-in or a plan handoff.
        TransportSnapshot xport_;
        std::uint64_t countSeen_ = 0;
        std::int64_t countLeft_ = 0, countPos_ = 0;
        bool countHold_ = false;
        std::span<const MidiInputEvent> deviceMidi_;
        std::uint64_t outputWakeSeen_ = 0;  // callback only
        // The callback: the last handoff it skipped since its adoption; kept
        // alive while the callback's own plan is (oldestInUse), reset at the
        // adoption and by start() and stop() (round 180 F2).
        detail::Plan* classBase_ = nullptr;
        std::uint64_t rtEpoch_ = 0;   // audio thread
        std::uint32_t rtOffset_ = 0;  // audio thread: into the front chunk
        bool rtPrimed_ = false;       // audio thread: played a chunk of rtEpoch_
        // Audio thread, non-split (pullAhead): after a miss, the device frames
        // it may still hold silent while the renderer renders a pre-roll's
        // worth again (bounded: the renderer may wait for what it has to be
        // played); 0: not re-priming. A new epoch and start() clear it.
        std::int64_t rtReprime_ = 0;
        // The transport de-click's state (device_smoothing.h): made with the
        // engine, reset by start() before the backend runs.
        std::unique_ptr<detail::DeviceSmoother> smoother_;
        std::uint64_t clickSeekSeen_ = 0;
        double rateEpochStart_ = 0;  // callback-only, unity trajectory before activation
        LoopRange loopC_;            // audio thread: the loop it plays
    };
    CallbackState callback_;

    // The renderer thread's, beyond its executor's own.
    struct RendererState {
        // Renderer-private: an epoch it left before the callback had (its wait
        // timed out), whose hearing end it waits for before it applies or takes
        // back anything (round 201 F2); UINT64_MAX: none.
        std::uint64_t launchLeavePending_ = UINT64_MAX;
        // Renderer-private: the pending leave left switch records behind, so
        // what it renders before settling is marked (round 209).
        bool launchLeaveUndos_ = false;
        std::uint64_t launchPassedEpoch_ = UINT64_MAX;  // renderer-private: counted once an epoch
    };
    RendererState render_;

    // The executors' own (ADR-0107): one ExecutorState per executor, each
    // touched by one thread while the engine runs. exec(Executor::Callback)
    // and exec(Executor::Live) are the device callback's, exec(Renderer) the
    // renderer's. The mode is fixed at construction, so an engine uses
    // Callback alone (in-callback) or Renderer and Live (anticipative); the
    // others stay empty. Before start() and once stop() has stopped the
    // threads, the main thread sets them up and clears them.
    struct ExecutorState {
        // The plan it runs. The previous plan is handed back to the main
        // thread the moment a new one is acquired, so the executor keeps its
        // own list of the instances it processes (preallocated,
        // kMaxInstances). The list's address is the executor's owner tag on
        // instances and rack modules.
        detail::Plan* plan_ = nullptr;
        std::vector<host::Instance*> processing_;
        std::int64_t pos_ = 0;  // where it plays (the renderer: where it renders)
        bool playing_ = false;  // Callback, Renderer: the transport it acts on
        // Callback, Renderer: the seek sequence acted on (the in-callback
        // transport path, and the renderer's relocate()).
        std::uint64_t seekSeen_ = 0;
        // Renderer: frames rendered in its epoch; Live: frames the live nodes
        // played in the callback's epoch (CallbackState::rtEpoch_).
        std::int64_t stream_ = 0;
        std::int64_t epochStart_ = 0;  // Renderer: its epoch's start
        LoopRange loop_;               // Renderer: the loop of its epoch
        bool ready_ = false;           // Live: pos_ is valid for rtEpoch_
        bool entered_ = false;         // Live: the next placement continues the renderer's nodes
        // processErrors_ as releaseQuarantined() last read it: a changed
        // count is the only reason it looks through processing_.
        std::uint64_t errorsSeen_ = 0;
    };
    std::array<ExecutorState, 3> exec_;  // by Executor; through exec()

    // Debug owner-thread checks (ADR-0107). Engine code reaches the
    // thread-owned groups through control(), callback(), render() and exec(),
    // which check the calling thread when SUPPLE_ENGINE_OWNER_CHECKS is set
    // and are plain member reads otherwise:
    // - ControlState: any thread but an executor's (one inside cycle(), the
    //   renderer).
    // - CallbackState, exec(Callback), exec(Live): the thread inside cycle()
    //   (a manual backend's is the test's), or any thread while no backend may
    //   call it (before start() starts the backend, once stop() stopped it).
    // - RendererState, exec(Renderer): the renderer thread, or any thread
    //   while it does not run (before start() creates it, once stop() joined).
    // owners_ is what they check against, written only by checking builds and
    // present in all, so that Engine's layout does not depend on NDEBUG. Its
    // accesses are relaxed: they order nothing, so ThreadSanitizer still sees
    // every unsynchronized access. EngineTestAccess reads members directly,
    // unchecked.
    enum class Owner : std::uint8_t { Control, Callback, Renderer };
    struct OwnerThreads {
        std::atomic<std::thread::id> cycle{};     // the thread inside cycle(), if any
        std::atomic<std::thread::id> renderer{};  // the renderer, created to joined
        std::atomic<bool> callbackLive{false};    // the backend may call cycle()
    };
    OwnerThreads owners_;
#if SUPPLE_ENGINE_OWNER_CHECKS
    void checkOwner(Owner owner) const noexcept;  // aborts, naming the group
    // cycle()'s: the calling thread is the callback's for its duration.
    struct CycleOwner {
        explicit CycleOwner(OwnerThreads& owners) noexcept;
        ~CycleOwner();
        CycleOwner(const CycleOwner&) = delete;
        CycleOwner& operator=(const CycleOwner&) = delete;
        OwnerThreads& owners;
        std::thread::id previous;
    };
#else
    static void checkOwner(Owner) noexcept {}
#endif
    static constexpr Owner ownerOf(Executor x) noexcept {
        return x == Executor::Renderer ? Owner::Renderer : Owner::Callback;
    }
    ExecutorState& exec(Executor x) noexcept {
        checkOwner(ownerOf(x));
        return exec_[static_cast<std::size_t>(x)];
    }
    const ExecutorState& exec(Executor x) const noexcept {
        checkOwner(ownerOf(x));
        return exec_[static_cast<std::size_t>(x)];
    }
    ControlState& control() noexcept {
        checkOwner(Owner::Control);
        return control_;
    }
    const ControlState& control() const noexcept {
        checkOwner(Owner::Control);
        return control_;
    }
    CallbackState& callback() noexcept {
        checkOwner(Owner::Callback);
        return callback_;
    }
    const CallbackState& callback() const noexcept {
        checkOwner(Owner::Callback);
        return callback_;
    }
    RendererState& render() noexcept {
        checkOwner(Owner::Renderer);
        return render_;
    }
    const RendererState& render() const noexcept {
        checkOwner(Owner::Renderer);
        return render_;
    }

    // Plan adoption (ADR-0107 §Decision 3): one routine for every executor, in
    // one order. (a) Carry from the old plan for the executor's NodeClass:
    // live notes where it hears the device, rate sources, the mix; the
    // renderer's continuable carry into the live share. (b) Its rack modules,
    // then its share of the plan's instances (adoptShare, handing the live
    // share over unreset when continuable). (c) The swap and the rate hand
    // position. (d) Locate its nodes at the continuation (restartConsole
    // false), or leave that to the live region's first block (liveRender);
    // the renderer then sets the plan's hand position. (e) Its
    // acknowledgements: the live region's class moves (ackClassMoves), then
    // its returns (ackReturns). (f) Publish its generation: stoppedGen_ (the
    // in-callback executor; the renderer, with its handoff to the callback)
    // or callbackGen_ (the live region). What differs by executor is named in
    // AdoptArgs.
    struct AdoptArgs {
        Executor executor = Executor::Live;
        // Where it adopts: its acknowledgements' epoch, and (Callback, Live)
        // their stream frame. The renderer's epoch is the one it relocated for
        // (updated between the halves); it acknowledges at its own stream.
        std::uint64_t epoch = 0;
        std::int64_t stream = 0;
        // Live: the plan its class moves are judged along besides its own
        // previous one (CallbackState::classBase_: a skipped handoff), or null.
        const detail::Plan* skipped = nullptr;
        // Live: adopted exactly at its handoff while playing, in its epoch,
        // after the renderer carried the nodes it moves into the live region
        // (Plan::handContinuable). Otherwise nodes joining a running live
        // region start afresh (restartJoined).
        bool continuous = false;
        // Renderer: `next` is the head of ratePlanRequests_, consumed as it
        // is published.
        bool queuedRate = false;

        // What follows from the executor:
        // (a) Only the live region adopts split plans alone (it runs nothing
        // else).
        constexpr bool splitOnly() const noexcept { return executor == Executor::Live; }
        // (a) It hears the device's notes (carryLiveNotes), and on which nodes.
        constexpr bool hearsDevice() const noexcept { return executor != Executor::Renderer; }
        // (a), (b), (d), (f) The renderer hands the plan to the callback: the
        // live share it carried, the plan's hand position, the handoff.
        constexpr bool handsOff() const noexcept { return executor == Executor::Renderer; }
        // (c) It plays a rate plan from its hand position (the live region
        // takes its position in liveRender).
        constexpr bool takesRateHand() const noexcept { return executor != Executor::Live; }
        // (e) The returns it acknowledges: the renderer's are every node's,
        // the live ones it carried included, before the callback sees them.
        constexpr NodeClass returnsOf() const noexcept {
            return handsOff() ? NodeClass::All : nodeClass(executor);
        }
    };
    // `x` is exec(args.executor). adopt() runs both halves; the renderer runs
    // them itself, with the relocation it may need between (c) and (d)
    // (relocate(): it may wait for the callback, which no real-time function
    // may). adoptSwap returns the plan it replaced, for adoptSettle.
    void adopt(ExecutorState& x, detail::Plan* next, const AdoptArgs& args) SUPPLE_RT;
    detail::Plan* adoptSwap(ExecutorState& x, detail::Plan* next,
                            const AdoptArgs& args) SUPPLE_RT;  // (a) to (c)
    void adoptSettle(ExecutorState& x, detail::Plan& next, detail::Plan* previous,
                     const AdoptArgs& args) SUPPLE_RT;  // (d) to (f)
    // After the executor's processing tasks have all returned: stops and lets
    // go of what it owns that a stage quarantined (sticky; startFree never
    // claims it again), so the main thread's next service() can deactivate it
    // without waiting for a plan. Nothing to look at unless processErrors_
    // moved since its last call. In the callback, called inside cycle()'s
    // bridge deadline.
    void releaseQuarantined(ExecutorState& x) SUPPLE_RT;
    // Reset owned processors, voices and held notes on this class's nodes.
    // The device callback can share in-process resets with its live pool.
    void resetOwned(ExecutorState& x, NodeClass cls = NodeClass::All) SUPPLE_RT;

    // Epoch leave (ADR-0107 §Decision 4): one routine for every executor, in
    // one order. (a) The heard end of the epoch it leaves, the caller's: the
    // callback's own stream; the renderer's, after its bounded wait for the
    // callback (relocate(): no real-time function may wait), or not known
    // yet. (b) The leave bookkeeping: the launch slots it leaves
    // (leaveLaunchEpoch, with a verdict only on the callback, which also
    // publishes the end, noteHeardEnd), its Side's launchLeft*, what it
    // applied there unheard taken back (takeBackNodes, its NodeClass), the
    // slots marked left (markLeft, its ExecutorMask); the renderer's waits
    // for the callback's end when that is not known (settleLeave). (c)
    // Relocate: to the seek's sample, or the heard position, its nodes
    // located afresh (restartConsole) and what it owns reset (resetOwned);
    // the live region's waits for the renderer to place the epoch
    // (liveRender). (d) Publish the epoch it entered: the renderer's
    // epochDone_ and epochStart_; the callback's rtEpoch_ and rtEpochSeen_.
    // What differs by executor is named in LeaveArgs.
    struct LeaveArgs {
        Executor executor = Executor::Renderer;
        std::uint64_t left = 0;  // the epoch it leaves
        // (a) Where hearing ended there: the frames [0, heard) reached the
        // device. Not known yet (the renderer's wait ended first, or the
        // test hook): its leave settles once the callback's end is known.
        std::optional<std::int64_t> heard;
        // (c) Without a seek (a pause, a loop change), where it goes on:
        // where the listener is (the renderer reads it once the callback
        // has entered the new epoch; the in-callback executor stays where
        // it is). A seek goes to its sample.
        std::int64_t heardAt = 0;
        // (b) Renderer: it rendered applied launches of its own in the epoch
        // it leaves (a capture over what it renders before a pending leave
        // settles is not as heard).
        bool undos = false;

        // What follows from the executor:
        // (b) The slots it marks: its own class's bit, the in-callback
        // executor's both.
        constexpr ExecutorMask mask() const noexcept {
            return executor == Executor::Renderer ? kRendererBit
                   : executor == Executor::Live   ? kLiveBit
                                                  : kBothBits;
        }
        constexpr Side side() const noexcept {
            return executor == Executor::Renderer ? Side::Renderer : Side::Callback;
        }
        // (b) It plays the frames, so it judges what was heard: the slots'
        // verdicts and the published end (noteHeardEnd).
        constexpr bool judges() const noexcept { return executor != Executor::Renderer; }
        // (c) The live region relocates once the renderer has placed the
        // epoch (liveRender), at the position it took there.
        constexpr bool defersRelocation() const noexcept { return executor == Executor::Live; }
    };
    // `x` is exec(args.executor); `t` the transport of the epoch it enters
    // (the live region: the epoch it publishes as the callback's, rtEpoch_).
    void leaveEpoch(ExecutorState& x, const TransportSnapshot& t, const LeaveArgs& args) SUPPLE_RT;
    // A pause resets in leaveEpoch. A start resets only the non-live
    // nodes so monitoring continues (ADR-0107).
    void transition(ExecutorState& x, bool want) SUPPLE_RT;

    // Written by start() before the backend runs (and cleared by stop() once it
    // has stopped), read only in between; config_ and deviceRate_ as noted.
    struct StartConstants {
        std::unique_ptr<detail::HardwareMidiRuntime> hardwareMidi_;
        MainThreadWake* mainWake_ = nullptr;
        EngineOptions options_;
        // What the device granted, set once start() has returned: the main
        // thread's. The audio path reads deviceRate_ instead.
        BackendConfig config_;
        // Anticipation (ADR-0012): the renderer's chunks for the callback (null:
        // in-callback). Seek and pause bump epoch_; the callback drops chunks of
        // older epochs.
        std::unique_ptr<detail::ChunkRing> ring_;
        std::unique_ptr<detail::Workers> workers_;
        std::unique_ptr<detail::LiveWorkers> liveWorkers_;
        // The render-ahead horizon, the main thread's copy (setHorizon): the
        // renderer and the callback read Shared::Rendered::primeAhead_.
        std::int64_t aheadFrames_ = 0;
        // Anticipative: the render-ahead every ring holds in whole chunks
        // (ringChunks), fixed by start() before the device runs.
        std::int64_t roomFrames_ = 0;
        std::uint32_t deviceInputs_ = 0;   // written before the backend starts
        std::uint32_t deviceOutputs_ = 2;  // the callback's out channels (at most 64), likewise
        // The device's rate for the audio path. Atomic, unlike the copies above:
        // the requested rate is stored before the backend starts, and the granted
        // one only once start() returns, while callbacks may already run. Nothing
        // that depends on the rate (a plan, a sync runtime, a count-in) runs
        // before the granted rate is stored.
        std::atomic<double> deviceRate_{48000.0};
        // The backend, for the executors (the callback's MIDI, the renderer's
        // ownsThread()): set before it starts.
        Backend* midiSource_ = nullptr;
    };
    StartConstants start_;
};

}  // namespace supple::engine

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A plug-in instance, CLAP or VST3, in this process or in a bridge
// (docs/specs/plugin-hosting.md, ADR-0017). Shared by the sandbox and engine.
//
// Threading follows CLAP: an Instance is created, configured, activated,
// saved/loaded and destroyed on the thread that created it (its main
// thread); process() and start/stopProcessing() run on one audio thread.
// The host callbacks a plugin makes are answered according to that split;
// audio-thread callbacks never allocate or lock.
#pragma once

#include <clap/clap.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "supple/base/native_window.h"
#include "supple/base/result.h"
#include "supple/base/rt.h"
#include "supple/clap/editor_picture.h"
#include "supple/clap/plugin_status.h"
#include "supple/clap/semantic_params.h"
#include "supple/clap/trace.h"
#include "supple/host/editor_frame.h"
#include "supple/host/process.h"
#include "supple/host/scan.h"
#include "supple/json/value.h"

namespace supple {
class MainThreadWake;
}

namespace supple::host {

// Whether a plug-in is told the display scale (CLAP set_scale, VST3 content
// scale) for an editor parent of this kind. Cocoa editors use points and observe
// the backing scale themselves, so no factor is ever sent to them.
inline constexpr bool editorTakesScale(NativeWindow::Kind kind) {
    return kind == NativeWindow::Kind::X11 || kind == NativeWindow::Kind::Win32;
}

// A failure plug-ins caused, with the newest of their log lines as its details
// ("plugin.log"): why one refused is often only said there.
Error withPluginLog(Error error, std::span<const std::string> log);

struct HostIdentity {
    std::string name = "supple-host";  // callers pass the product name
    std::string vendor = "Supple Audio";
    std::string url;
    std::string version = "0.1.0";
};

// A key's name as a CLAP plugin reports it (CLAP_EXT_NOTE_NAME): e.g. a drum
// kit's articulation on each MIDI note. -1 for port/channel/key means any.
struct NoteNameInfo {
    std::string name;
    std::int16_t port = -1, channel = -1, key = -1;
};

struct ParamInfo {
    std::uint32_t id;
    std::string name, module;
    double min, max, def;
    std::uint32_t flags;  // CLAP_PARAM_IS_*; VST3 flags map to the same bits
};

// The ports a plug-in has settled on. A main output wider than a strip's pair keeps the pair, and
// its other channels are auxiliary outputs like those of further ports (ADR-0020).
struct PluginPorts {
    std::uint32_t in = 0;            // channels of the main input
    std::uint32_t out = 0;           // of the main output, two at most
    std::uint32_t outPastPair = 0;   // of the main output past those: the first of `aux`
    std::uint32_t key = 0;           // of the sidechain input; 0: it has none
    std::vector<AudioPortInfo> aux;  // the outputs past the main pair, in order
    bool acceptsNotes = false, outputsNotes = false;

    std::uint32_t auxChannels() const {
        std::uint32_t n = 0;
        for (const auto& port : aux) n += port.channels;
        return n;
    }
    // Whether the same buffers serve both.
    bool sameAudio(const PluginPorts& other) const {
        return in == other.in && out == other.out && outPastPair == other.outPastPair &&
               key == other.key && auxChannels() == other.auxChannels();
    }
};

class Backend;        // what runs the plug-in: CLAP, VST3 or a bridge
class BridgeProcess;  // a bridge process and its control socket
// What a plug-in is told about the pace it is played at: a device waits for each block, or a file
// takes what it gets. Some have a better quality for files (CLAP's render extension, VST3's
// process mode).
enum class RenderMode : std::uint8_t { Realtime, Offline };

struct NativePreset;   // presets.h
class PluginLog;       // the plug-in's messages, bounded
class RemoteInstance;  // the backend of a plug-in in a bridge process
class Signals;         // what wakes the host for a plug-in

class Instance {
  public:
    // `isolated`: the plugin runs in a bridge process. Pass `bridge` to share
    // one process with other isolated instances; otherwise one is spawned.
    static Result<std::unique_ptr<Instance>> create(const PluginInfo& info,
                                                    const HostIdentity& host, bool isolated = false,
                                                    std::shared_ptr<BridgeProcess> bridge = {});
    ~Instance();
    Instance(const Instance&) = delete;
    Instance& operator=(const Instance&) = delete;

    const PluginInfo& info() const { return info_; }

    // --- lifecycle (main thread) ---
    // Deactivation (and destruction) require processing to have stopped on the
    // audio thread first; deactivate() while processing is ignored and logged.
    Status activate(double sampleRate, std::uint32_t minFrames, std::uint32_t maxFrames);
    void deactivate();
    bool active() const { return active_; }
    // For the activations that follow; Realtime unless set. Only while inactive. A plug-in that
    // can only run in real time is not told of Offline.
    Status setRenderMode(RenderMode mode);
    RenderMode renderMode() const { return renderMode_; }
    double sampleRate() const { return sampleRate_; }  // of the current/last activation
    std::uint32_t maxFrames() const { return maxFrames_; }
    std::uint32_t latency() const;
    std::uint32_t tail() const;  // UINT32_MAX = infinite; 0 when not reported
    bool reportsTail() const;
    // Sticky realtime processing fault (quarantined by the host after a
    // process() error or non-finite output). Re-create the instance to recover;
    // once set, audio-path process/reset/flush/start never call the plug-in.
    enum class ProcessFault : std::uint8_t { None, Error, NonFinite };
    ProcessFault processFault() const noexcept SUPPLE_RT;
    // First non-None reason wins and returns true once; notifies MainThreadWake
    // if installed, for any backing (CLAP, VST3 or bridge).
    bool quarantine(ProcessFault reason) noexcept SUPPLE_RT;
    // Isolated bridge failures (crashed, hung or exited) and quarantined
    // process faults. Re-create the instance to recover.
    bool failed() const;
    std::string failure() const;
    bool isolated() const { return remote_ != nullptr; }
    // The input events a bridged block carries; the bridge cuts the rest.
    static constexpr std::uint32_t kBridgeBlockEvents = 2048;
    int bridgePid() const;  // -1 for in-process
    // Bridged: this instance's failure deadline off the callback, in place
    // of bridgeDeadlineMs() (0, the default, uses that); lifecycle commands
    // get 5/2 of it plus 2 s, and so do control requests (activation,
    // parameters, patches) at least, beyond their own timeouts. An offline
    // render sets it while it runs. It is atomic: any thread may set it at any
    // time, and a wait already under way keeps the deadline it started with.
    // No effect in process; callDeadlineMs() is then 0.
    void setCallDeadlineMs(int ms);
    int callDeadlineMs() const;
    // Bridged: kills this instance's bridge now, from any thread, and fails
    // every instance in it; failure() says the host abandoned it. A call
    // waiting on it off the callback, on any thread, returns within one wait
    // step (10 ms), and a control request as its socket closes. For work
    // that no longer wants the answer and owns every instance in the bridge,
    // such as a stopped offline render with its own pool. No effect in
    // process.
    void abandonBridge();
    // Bridged: its bridge's audio thread was refused the scheduling class the
    // last audio-thread call asked for; false in process.
    bool bridgeThreadRefused() const;

    // --- ports (valid after create; a stereo configuration is selected when offered) ---
    const PluginPorts& ports() const { return ports_; }
    // The main ports' widths. A mono main port meets a stereo block in
    // process(): its input is the mean of the block's first two channels, its
    // output is copied to the block's second channel. An input channel the block
    // does not have is silent. A main output past two channels continues in the
    // auxiliary outputs (PluginPorts).
    std::uint32_t audioInputChannels() const { return ports_.in; }
    std::uint32_t audioOutputChannels() const { return ports_.out; }
    // Any thread, also during a restart: it never changes.
    bool acceptsNotes() const { return ports_.acceptsNotes; }
    // The plug-in declares note output: a CLAP output note port (note-ports,
    // is_input false) or a VST3 event output bus. Its process() then may
    // append NoteOn/NoteOff/NoteChoke/Midi output events.
    bool outputsNotes() const { return ports_.outputsNotes; }
    // The sidechain (key) input: a CLAP plug-in's first non-main input port, a
    // VST3's first auxiliary input bus; 0 when it has none.
    std::uint32_t sidechainChannels() const { return ports_.key; }
    // The output ports past the main pair (a multi-out instrument's, a surround
    // plug-in's), in order; their channels are ProcessBlock::auxOutputs.
    const std::vector<AudioPortInfo>& auxOutputPorts() const { return ports_.aux; }
    std::uint32_t auxOutputChannels() const { return ports_.auxChannels(); }
    // Whether a key is connected; set before activate(). CLAP plug-ins see an
    // unconnected key port deactivated (audio-ports-activation) and VST3s an
    // inactive auxiliary bus, so they can key from their own input; either
    // way it hears silence. CLAP plug-ins without that extension follow the
    // ProcessBlock key buffers, including routing changes while processing.
    Status setSidechainActive(bool on);
    bool sidechainActive() const { return keyActive_; }
    // Whether a change to it needs a fresh activation: a VST3, a CLAP plug-in
    // with port activation, or an isolated one (whose extensions the host
    // cannot see).
    bool followsKeyActivation() const;

    // --- standard parameters (main thread) ---
    std::vector<ParamInfo> params() const;
    Result<double> paramValue(std::uint32_t id) const;
    Result<std::string> paramText(std::uint32_t id, double hostValue) const;
    Result<double> paramFromText(std::uint32_t id, std::string_view text) const;
    // Queues a value change for the next processed block; when not processing,
    // applies it at once through params.flush.
    Status setParam(std::uint32_t id, double hostValue);

    // A VST3 has two parameter domains: the plain value it declares (min..max,
    // what ParamInfo and every command carries) and the normalized 0..1 value
    // its processor is given with its events. paramsNormalized() says which
    // domain `Event::Param` values must be in for this instance; CLAP has no
    // such split (the host value is the event value). The two conversions are
    // main-thread calls — an edit controller is not the processor, and the host
    // never calls it from the audio thread.
    bool paramsNormalized() const;
    Result<double> normalizedParam(std::uint32_t id, double plain) const;
    Result<double> plainParam(std::uint32_t id, double normalized) const;

    // --- semantic view (only when info().semantic) ---
    Result<json::Value> semanticSchema();
    Result<std::string> getPatch(bool changedOnly);
    Status setPatch(std::string_view json, std::uint32_t mode);  // CLAP_SUPPLE_SET_*
    Result<std::string> describe(bool changedOnly);
    // Current problems on the main thread; null means the plugin offers no
    // status extension. Queries never consume or clear problems. Bridged too.
    Result<json::Value> pluginStatus();
    // Canonical read-only factory patches; empty when not offered. Main thread.
    Result<json::Value> factoryPatches();
    // Active note names (CLAP_EXT_NOTE_NAME); empty when not offered. Main thread, bridged too.
    Result<std::vector<NoteNameInfo>> noteNames();

    // --- the editor without a window (com.suppleaudio.editor-picture/1, in process) ---
    struct Picture {
        int width = 0, height = 0;
        std::vector<std::uint8_t> rgba;  // rows from the top
    };
    bool drawsEditor() const;
    // While on, what plays reaches the editor's meters and displays, window or not.
    Status watchEditor(bool on);
    // The editor as it would open now, after the pointer input (its edits
    // reach the plugin's parameters as a user's would), `scale` times its
    // design size.
    Result<Picture> drawEditor(double scale,
                               std::span<const clap_supple_pointer_input_t> input = {});

    // --- what the plugin's code traces (com.suppleaudio.trace/1, in process) ---
    bool traces() const;
    // While inactive: from the first block processed next, each traced name
    // in `bins` bins of `interval` frames (bins 0 stops).
    Status startTrace(std::uint32_t interval, std::uint32_t bins);
    // While inactive: the trace as the plugin wrote it (supple.trace/1.0).
    Result<json::Value> readTrace();

    // --- state (main thread) ---
    // Inactive saves flush acknowledged main-thread edits into component state.
    // Active saves require those edits to have been delivered by the audio consumer.
    Result<std::vector<std::uint8_t>> saveState();
    // Restoring state invalidates edits queued before this call.
    Status loadState(std::span<const std::uint8_t> bytes);
    // The programs a VST3 lists (presets.h); none for others. A project never names a preset: load
    // one on an instance nobody plays, let it settle (settleEdits(); some take a preset over only
    // while they process) and keep the state it then saves.
    Result<std::vector<NativePreset>> programs();
    Status loadPreset(const NativePreset& preset);

    // --- processing (audio thread) ---
    // start_processing; false if inactive or the plugin refused (then
    // process() must not be called), or when a bridged plug-in has not
    // answered yet (startUnanswered()).
    bool startProcessing() SUPPLE_RT;
    // The last startProcessing() of a bridged instance passed its live
    // deadline unanswered: not a refusal; ask again later.
    bool startUnanswered() const SUPPLE_RT;
    void stopProcessing() SUPPLE_RT;
    bool processing() const { return processing_; }
    // Main thread. For a bridged instance whose bridge died of a signal or an exception: the id of
    // the crash report made of it (supple/diagnostics/reports.h). Asking observes the end of a
    // failed bridge (and kills one that failed by a missed deadline and is still there), so it may
    // be empty for a moment after the failure: a bridge that is still writing its core has not
    // ended. Empty for anything else, and in a process that keeps no crash reports.
    std::string bridgeIncident() const;
    // The host's executor that currently processes this instance (an opaque
    // token, null for none): a host with several audio threads uses it so
    // that exactly one of them calls the audio-thread API at a time. An
    // executor takes a free instance with claimOwner(), never by testing
    // owner() and then calling setOwner(): two executors that both find it
    // free could otherwise both start it. Only the owner calls setOwner(),
    // to hand it on, mark it, or let it go (null, after stopProcessing()).
    void setOwner(const void* owner) SUPPLE_RT;
    const void* owner() const SUPPLE_RT { return owner_.load(std::memory_order_acquire); }
    // Takes the instance for `owner` if nobody owns it (owner() is null), in
    // one compare-exchange; false if another token holds it.
    bool claimOwner(const void* owner) SUPPLE_RT;
    // The owner, before it lets go: it leaves the instance with all that it holds, `offered` to one
    // that goes on from the same frame. Whoever claims it next asks once whether to reset it, and
    // says whether it is that one.
    void letGo(bool offered) SUPPLE_RT { left_ = offered ? Left::Offered : Left::Behind; }
    bool forgetsLeft(bool goesOn) SUPPLE_RT {
        const Left left = std::exchange(left_, Left::Nothing);
        return left == Left::Behind || (left == Left::Offered && !goesOn);
    }
    // The owner of one that would not start: no executor tries it again until it adopts a plan
    // that uses it.
    static constexpr char kStartRefused = 0;
    void forgetRefusal() SUPPLE_RT;  // that executor: it may be tried again
    // Main thread: asks its executor to fade it out and let go of it, for a restart that doesn't
    // wait for another plan, and says when it may be taken again. No executor starts it meanwhile.
    void leave(bool leaves);
    bool leaving() const SUPPLE_RT { return leaving_.load(std::memory_order_acquire); }
    // Main thread: whether an executor plays it soon that hasn't taken it yet. It goes on there
    // with what it has now, so that it is busy as one that plays is, although nobody processes it.
    void setExpected(bool expected) { expected_ = expected; }
    bool expected() const { return expected_; }
    bool busy() const { return processing_ || expected_; }
    // How often it came back.
    std::uint32_t returns() const SUPPLE_RT { return returns_.load(std::memory_order_acquire); }
    // How often it was activated: it played nothing of before since the last time.
    std::uint32_t activations() const SUPPLE_RT {
        return activations_.load(std::memory_order_acquire);
    }
    // The latency it was activated with: the plan it plays in may not know it yet, and latency()
    // may already say what it will have once it has restarted.
    std::uint32_t activeLatency() const SUPPLE_RT {
        return activeLatency_.load(std::memory_order_acquire);
    }
    // Main thread: keeps executors from starting it for as long as this lives, for what a plug-in
    // allows only while nobody processes it (a state, a restart). An executor that comes meanwhile
    // tries again with its next block. False if one has it already, is just taking it, or is to
    // have it as it is (setExpected).
    class Hold {
      public:
        explicit Hold(Instance& instance);
        ~Hold();
        Hold(const Hold&) = delete;
        Hold& operator=(const Hold&) = delete;
        explicit operator bool() const { return held_; }

      private:
        Instance& instance_;
        const void* before_ = nullptr;
        bool held_ = false;
    };
    // What one processBlock() call did; it never quarantines (the caller does).
    // Ok: the plug-in processed (a VST3 kResultFalse with its audio counts).
    // Skipped: not called and outputs untouched: no frames or more than
    // maxFrames(), inactive, not processing, or quarantined (then silenced).
    // Late: bridged, and this block's output never came (a missed deadline, a
    // busy, failed or misbehaving bridge): silence, `out->lost` set, events
    // carried as OutputEvents describes. Fault: the plug-in reported an error
    // (CLAP_PROCESS_ERROR, a VST3 failure other than kResultFalse, or either
    // in a bridge).
    enum class ProcessResult : std::uint8_t { Ok, Skipped, Late, Fault };
    // Output events are appended to `out` (may be null) and sorted by time. Queued setParam()
    // changes are delivered first, at time 0, as far as the event arena has room
    // after the block's own events (the rest wait for the next block); block
    // events beyond the arena are dropped and counted (Notifications). A
    // mono main port is adapted to a stereo block (audioInputChannels()).
    ProcessResult processBlock(const ProcessBlock& block, OutputEvents* out = nullptr) SUPPLE_RT;
    // processBlock(), true on Ok or Late (a late bridged block is silent and
    // the session plays on).
    bool process(const ProcessBlock& block, OutputEvents* out = nullptr) SUPPLE_RT;
    // Delivers queued setParam() changes through params.flush while active but
    // not processing (CLAP requires the audio thread for that case).
    // Also serves a plugin's request_flush while active (see needsAudioFlush()).
    void flushParams() SUPPLE_RT;
    bool needsAudioFlush() const;  // active, a flush was requested, nothing processed since
    // Main thread, for an instance that nobody plays (otherwise it does nothing): a few
    // milliseconds of silence with a stopped transport. Many plug-ins take what was set in their
    // editor over only while they process. What they report then waits for takeIdleOutputs().
    // An instance that is not active is activated, at `sampleRate` if it never was, and stays so.
    Status settleEdits(double sampleRate);
    void reset() SUPPLE_RT;  // clap_plugin.reset: [audio-thread & active]
    // How many times reset() was called: a host that keeps per-instance state
    // (a rack's plugin module: which notes it sent) sees the plug-in forgot it.
    std::uint32_t resets() const { return resets_.load(std::memory_order_relaxed); }
    // Whether it may hold notes: a host sets it as it begins to send some, and reset() clears it.
    // One that then gives the plug-in to another of its streams resets it first.
    bool mayHoldNotes() const { return mayHoldNotes_.load(std::memory_order_relaxed); }
    void sendsNotes() SUPPLE_RT { mayHoldNotes_.store(true, std::memory_order_relaxed); }
    // How many times the plug-in may have lost or replaced its parameter
    // modulation: activate(), reset(), setPatch(), loadState() and loadPreset()
    // each count, whether or not they succeed. A host that sends only changed
    // modulation amounts resends them all once this moves.
    std::uint32_t modulationEpoch() const {
        return modulationEpoch_.load(std::memory_order_relaxed);
    }

    // --- main-thread servicing (call regularly: after renders, from the app loop) ---
    // Handles request_callback, request_restart (while active), pending flushes
    // and due timers. Returns true if anything was done.
    bool serviceMainThread();
    // Local/remote instance hook. Install on main; the
    // relay must outlive the instance and every plug-in callback thread.
    // Requests publish their flags before notifying, including from audio.
    void setMainThreadWake(MainThreadWake& wake);
    // The plug-in asked to be deactivated and reactivated (CLAP request_restart,
    // a VST3 latency change), and the restart waits for processing to stop:
    // the engine takes the instance off its executors, the next
    // serviceMainThread() restarts it, and its new latency applies.
    bool restartPending() const;
    // Flags the plugin raised since the last call (cleared on read).
    struct Notifications {
        bool stateDirty = false, paramsRescan = false, latencyChanged = false,
             semanticChanged = false, tailChanged = false;
        std::optional<Error> restartError;  // failed automatic reactivation, cleared on read
        struct ParamClear {
            std::uint32_t id = CLAP_INVALID_ID, flags = 0;
        };
        std::vector<ParamClear> paramsClear;  // CLAP params.clear is main-thread only
        std::uint32_t paramsRescanFlags = 0;
        std::uint32_t droppedEvents = 0;  // input events that did not fit a block's arena
    };
    Notifications takeNotifications();
    // CLAP request_process and queued setParam edits (local, VST3 or bridged):
    // main may inspect it to activate an inactive instance; its audio owner
    // consumes it to wake a sleeping stage.
    bool processRequested() const SUPPLE_RT;
    bool takeProcessRequest() SUPPLE_RT;
    // Of the last block, if that asked (ProcessBlock::askRest): for how many frames at its end the
    // plug-in neither heard nor played anything, where what it answered lets the host leave it out
    // from there on, else 0. A VST3 has no such answer.
    std::uint64_t restsFor() const SUPPLE_RT;
    // Main thread: subscribe an executor's futex sequence to process/flush
    // requests, queued parameter edits, and ownership release. Null detaches
    // and joins in-flight notifications before the word may be destroyed.
    void setAudioWake(std::atomic<std::uint32_t>* word);

    struct IdleOutputs {
        static constexpr std::size_t kCapacity = 1024;
        std::vector<OutputEvent> events;
        std::uint64_t dropped = 0;
    };
    // Main thread: drains what settleEdits() gave and CLAP flush outputs, including
    // active-but-stopped audio-thread flushes. FIFO, at most kCapacity events; overflow drops the
    // newest event and is counted since the previous drain. Flush times are 0.
    // Note and MIDI output in a flush has no block to belong to: it is dropped
    // and counted in `dropped`. Bridged instances drain over the control channel; bridge failure is
    // observable through failed(). VST3 has outputs of settleEdits() only.
    IdleOutputs takeIdleOutputs();

    // --- editor (main/UI thread). X11/Win32 dimensions are pixels, Cocoa
    // dimensions are points. Bridged Cocoa editors float in the child process.
    struct EditorSize {
        std::uint32_t width = 0, height = 0;
        bool resizable = false;
    };
    using EditorFrame = host::EditorFrame;  // a bridge-owned window's content frame
    bool hasEditor() const;
    // `frame` asks a bridge-owned window (Cocoa) to open there, size included
    // when the editor is resizable; other editors ignore it.
    Result<EditorSize> openEditor(NativeWindow parent, double scale,
                                  std::optional<EditorFrame> frame = {});
    // Compatibility for existing X11 callers; native callers use the typed API.
    Result<EditorSize> openEditor(unsigned long x11Parent, double scale) {
        return openEditor({NativeWindow::Kind::X11, x11Parent}, scale);
    }
    // Host-driven resize; returns the size the plugin accepted.
    Result<EditorSize> resizeEditor(std::uint32_t width, std::uint32_t height);
    // The display scale of the open editor's window changed (X11/Win32 only;
    // Cocoa editors use points and are never told). The plug-in gets the new
    // factor (CLAP set_scale, VST3 content scale). A resizable editor keeps its
    // logical size unless the plug-in resized itself. Returns the size to give
    // the window, in pixels at the new scale.
    Result<EditorSize> setEditorScale(double scale);
    void closeEditor();
    // The frame a bridge-owned window had when closeEditor() closed it.
    std::optional<EditorFrame> takeClosedEditorFrame() { return std::exchange(closedFrame_, {}); }
    bool editorOpen() const { return editorOpen_; }
    // A key pressed in the editor that did nothing there, as supple/clap/editor_keys.h has it.
    struct EditorKey {
        std::uint32_t key = 0, modifiers = 0;
        bool operator==(const EditorKey&) const = default;
    };
    // What the plugin asked for since the last call; the window owner applies show/hide.
    struct EditorRequests {
        static constexpr std::size_t kMaxKeys = 64;  // more are dropped
        bool resize = false, closed = false, show = false, hide = false;
        std::uint32_t width = 0, height = 0;
        // A bridge-owned window moved or resized, or closed (its final frame).
        std::optional<EditorFrame> frame;
        std::vector<EditorKey> keys;  // for the host's own shortcuts, in the order pressed
    };
    EditorRequests takeEditorRequests();
    // clap.posix-fd-support: descriptors to watch (fd, CLAP_POSIX_FD_* flags),
    // and the callback when one is ready.
    std::vector<std::pair<int, std::uint32_t>> watchedFds() const;
    void onFd(int fd, std::uint32_t flags);
    // Milliseconds until the next plugin timer is due (-1: none): the UI
    // loop's deadline, including timers registered without an open editor.
    int nextTimerMs() const;

    // What the plug-in logged, oldest first; only the newest lines are kept.
    // takeLog() also forgets them. Main thread.
    std::vector<std::string> log();
    std::vector<std::string> takeLog();

    const clap_plugin_t* raw() const;  // null for anything but a CLAP in this process

  private:
    // The instance's cell in the execution table (diagnostics-context): claimed in
    // create(), given back when the instance's own members are gone. The first member, so
    // the last destroyed.
    class Cell {
      public:
        Cell() = default;
        Cell(const Cell&) = delete;
        Cell& operator=(const Cell&) = delete;
        ~Cell();
        void acquire() noexcept;
        std::uint32_t id() const noexcept SUPPLE_RT { return id_; }

      private:
        std::uint32_t id_ = 0xffffffffu;  // diagctx::kNoCell
    };
    Cell cell_;

    Instance();
    Result<std::unique_ptr<Backend>> makeBackend(const HostIdentity& identity, bool isolated,
                                                 std::shared_ptr<BridgeProcess> bridge);
    // Deactivates and activates again as it was, for a plug-in that asked.
    void restart();
    // It has been activated, with this latency.
    void cameBack(std::uint32_t latency);
    PluginLog& collectedLog();
    bool faulted() const noexcept SUPPLE_RT { return processFault() != ProcessFault::None; }

    PluginInfo info_;
    std::unique_ptr<Signals> signals_;
    std::unique_ptr<PluginLog> log_;
    std::unique_ptr<Backend> backend_;
    RemoteInstance* remote_ = nullptr;  // the backend, when that is a bridge
    PluginPorts ports_;
    bool keyActive_ = false;
    RenderMode renderMode_ = RenderMode::Realtime;
    bool active_ = false;
    std::atomic<bool> processing_{false};  // written on the audio thread
    double sampleRate_ = 0.0;
    std::uint32_t minFrames_ = 0, maxFrames_ = 0;
    std::vector<float> monoIn_;  // a mono main input's downmix, sized on activation
    std::atomic<ProcessFault> processFault_{ProcessFault::None};
    std::atomic<bool> mayHoldNotes_{false};
    std::atomic<bool> editsQueued_{false};  // setParam() asks to process
    std::atomic<const void*> owner_{nullptr};
    enum class Left : std::uint8_t { Nothing, Behind, Offered };
    Left left_ = Left::Nothing;  // the owner's
    std::atomic<bool> leaving_{false};
    bool expected_ = false;
    std::atomic<std::uint32_t> returns_{0}, activations_{0}, activeLatency_{0};
    std::atomic<std::uint32_t> resets_{0}, modulationEpoch_{0};
    std::optional<Error> restartError_;
    IdleOutputs settled_;
    bool editorOpen_ = false;
    double editorScale_ = 1;  // the factor the open editor last received
    std::optional<EditorFrame> closedFrame_;
};

// A failed pluginStatus() as a problems array of one host-scoped entry, for
// reports that carry on without the plugin's document (a crashed bridge).
json::Value statusFailure(const Error& error);

}  // namespace supple::host

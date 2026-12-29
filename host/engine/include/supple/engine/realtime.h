// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The real-time engine (spec: docs/specs/realtime.md): plays a
// session through an audio backend. The main thread compiles a session
// version into a plan and passes it to the audio thread by one pointer. That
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
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "supple/base/main_thread_wake.h"
#include "supple/base/result.h"
#include "supple/base/thread.h"
#include "supple/engine/audition.h"
#include "supple/engine/backend.h"
#include "supple/engine/instance_pool.h"
#include "supple/engine/launch.h"
#include "supple/engine/media_cache.h"
#include "supple/engine/midi_ports.h"
#include "supple/engine/recording_types.h"
#include "supple/engine/sync.h"
#include "supple/engine/transport.h"

namespace supple::engine {

class MeterBank;  // meters.h: per-strip peak/RMS telemetry

struct BenchProbe;

struct EngineOptions {
    // Render ahead of the playhead on the anticipation thread and the worker
    // pool. Off: every node runs in the audio callback.
    bool anticipative = true;
    std::uint32_t renderBlock = 1024;  // frames per anticipative block (64 .. 8192)
    // How far ahead of the playhead; the engine renders at least two render
    // blocks, and the device's period and a block, ahead whatever this asks.
    double renderAheadMs = 200.0;
    int workers = -1;                  // helpers per pool; -1: every allowed CPU but three
    BenchProbe* benchProbe = nullptr;  // benchmark only; preallocated, outlives stop()
    // The floor of each callback cycle's bridge deadline: bridged calls on
    // live nodes wait until the cycle's start plus its period or this,
    // whichever is larger. Tests raise it so that a loaded machine never makes
    // a healthy bridged plug-in late.
    double liveBridgeDeadlineMs = 2.0;
    // The renderer's and background pool's scheduling (realtime.md). Auto:
    // real-time below a real-time callback, else normal. The others force it
    // for benchmarks and tests (still below a real-time callback, within the
    // same checks).
    enum class Background { Auto, Normal, Fifo };
    Background background = Background::Auto;
    int backgroundPriority = 0;  // Fifo; 0: Engine::kBackgroundPriority
    // A compile reuses the buffers of plans no executor can reach any more
    // (engine.md). Off: each allocates anew.
    bool recycleBuffers = true;
    // Tests: the pool fills every buffer it takes back with loud garbage, so
    // a reuse that fails to clear one is heard.
    bool poisonRecycledBuffers = false;
    // The callback's transport de-click (realtime.md): where a stop, a
    // pause, a seek or a gap cuts what the device's playback channels play,
    // the last sample delivered decays to silence over about 3 ms and the
    // first program audio after it rises from silence; monitored input is
    // left alone, playback in its channels fades before it joins, and the
    // strips it goes through ring on. Off: everything starts afresh there and
    // the device gets the program as is (tests comparing raw captures across
    // such cuts).
    bool smoothTransport = true;
    // Use the backend's hybrid CPU policy where available. Off keeps the
    // system's CPU placement and the usual audio thread priorities.
    bool hybridScheduling = true;
    // How long the app holds a start up for the project's media to be decoded and stretched. What
    // takes longer follows, and playback waits for it. Negative: as long as it takes, for a caller
    // who steps the backend himself.
    double mediaWaitMs = -1.0;
};

// Output values remain in the host event domain (VST3 normalized). Main-thread
// consumers convert them, honor DontRecord and never echo them back to DSP.
struct PluginOutput {
    model::Id fx;
    // The plan that produced it, and the patch sequence when its block began:
    // odd while patches are being applied.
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

// The default bound of Engine::awaitRendered(), awaitPlan() and
// awaitRendererHeld() (main thread, tests and tools): 10 s. Tests raise it as they do the
// transport's, so a starved renderer thread never fails a readiness wait: setAwaitSeconds in its
// own process (0 restores the default), or SUPPLE_TEST_TRANSPORT_PATIENT=1 in the environment of a
// process it starts (kPatientTransportSeconds). A call that passes its own bound keeps it.
inline constexpr double kAwaitSeconds = 10.0;
double awaitSeconds();
void setAwaitSeconds(double seconds);

// Prepared main-thread rack timing, without instantiating plug-ins for queries.
struct RackLatencyInfo {
    struct Align {
        std::array<std::int64_t, 4> applied{};
        std::array<std::int64_t, 4> inputArrival{};
        std::array<bool, 4> connected{};
        std::array<bool, 4> forwardConnected{};
        std::int64_t target = 0;
    };
    // Signals that set out together, from one module or with the song, and meet at `module` at
    // different times: by cable, the latency each arrives with. Only an Align module makes up
    // for that.
    struct Apart {
        model::Id module;
        std::map<model::Id, std::int64_t> arrivals;
        std::int64_t samples = 0;  // from the first to the last
        bool operator==(const Apart&) const = default;
    };
    double sampleRate = 48000.0;
    std::int64_t latency = 0;
    std::vector<Apart> apart;
    std::map<model::Id, std::int64_t> outputs;
    std::map<model::Id, std::array<std::int64_t, 16>> modOutInputs;
    std::map<model::Id, std::array<bool, 16>> modOutConnected;
    std::map<model::Id, std::int64_t> moduleLatencies;
    std::map<model::Id, std::int64_t> moduleRawLatencies;
    std::map<model::Id, std::vector<std::int64_t>> moduleOutputLatencies;
    std::map<model::Id, std::int64_t> moduleInputArrivals;
    std::map<model::Id, Align> aligns;
};

class Engine {
  public:
    struct Impl;  // src/engine_impl.h

    Engine(InstancePool& plugins, MediaCache& media, EngineOptions options = {});
    ~Engine();
    // Main thread before start; wake outlives stop().
    void setMainThreadWake(MainThreadWake& wake);
    // Main thread: one-shot callback watermark for queued anticipative outputs.
    // INT64_MAX disarms it. Rechecks after arming so consumption cannot be lost.
    void armOutputWake(std::uint64_t epoch, std::int64_t stream);
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    // Starts the backend with the engine's callback. Once: after stop() or a
    // refused start, a new engine is needed.
    Status start(Backend& backend, const BackendConfig& config);
    // Stops processing on every instance (on the audio thread), then the backend.
    void stop();
    bool running() const;

    // Compiles `session` and hands the plan to the audio thread. A session
    // that differs from the last one only in strip, send and VCA levels and
    // pans (and in the points of envelopes a write pass holds) updates the
    // running plan instead, without compiling.
    Status load(const model::Session& session, const std::filesystem::path& projectDir = {});
    // load() and setLoop() of a session whose tempo may be another. The song goes on at the beat it
    // had reached, playing or not. If that is another second, the plan, the place and the loop
    // arrive together, as a seek.
    Status loadOnBeats(const model::Session& session, const std::filesystem::path& projectDir,
                       double loopStart, double loopEnd, bool loopOn);
    // A load() that playrate scheduling deferred returned success before
    // compiling. If the edit then fails to compile (in whichever load() takes
    // it up), it never played: the engine goes back to the session it plays,
    // and this returns that failure, once. Main thread.
    std::optional<Error> takeUnplayedEdit();
    // Why audio of the newest plan that plays from the disk could not be read,
    // once: from then on it is silent. Main thread.
    std::optional<Error> takeDiskError();
    // The session the engine plays or, while an edit is deferred, will play.
    const std::shared_ptr<const model::Session>& latestSession() const;
    // Automation writing: the volume/pan targets a write pass holds at their
    // static value instead of their envelope. Returns true when releasing a
    // hold needs a load() of the current session to restore the envelope's
    // curve; otherwise `apply` publishes the holds to the running plan (false:
    // a load() follows, and takes them).
    bool setWriteHolds(std::vector<model::EnvTarget> holds, bool apply = true);
    const std::vector<model::EnvTarget>& writeHolds() const;
    // Edits load() applied to the running plan without compiling.
    std::uint64_t mixEdits() const;  // main thread
    // Buffers compiles took from retired plans, and allocated anew (with
    // recycleBuffers; main thread).
    std::uint64_t buffersReused() const;
    std::uint64_t buffersMade() const;
    // Patch-only FX edits load() applied to the instances without compiling.
    std::uint64_t patchEdits() const;  // main thread
    // Main thread: makes ready what play() needs. Under a playrate that is a
    // plan prepared at the play position, which can fail; otherwise nothing.
    // play() prepares by itself what was not, but can only warn of a failure.
    Status preparePlay();
    void play();
    // Stops the transport and resets the plug-ins, so that no note hangs. Those
    // monitored input goes through play on (realtime.md, Cuts and monitoring);
    // a pause of a transport that stands resets them too.
    void pause();
    void seek(double seconds);
    // Control thread: source preparation completes off-thread before publishing
    // the audible seek epoch. Structured failures leave the old epoch intact.
    Status prepareSeek(double seconds);
    // The transport loop: playback reaching `end` continues at `start` (a play
    // position at or past the end plays on). A change cuts nothing that plays,
    // unless an end lies between what is heard and what is rendered already:
    // then it is a seek to where the listener is.
    void setLoop(double startSeconds, double endSeconds, bool on);
    LoopRange loop() const;
    // The metronome: a click on every beat of the meter while the transport
    // plays, the bar's first accented. Live output only (renders and
    // recordings never hear it); any thread.
    void setMetronome(bool on, double gainDb);
    // play() after a count-in: `frames` of clicks (a beat every `beatFrames`,
    // a bar every `beatsPerBar` beats, the first of each accented) while the
    // transport holds its position — nothing plays or records, monitored
    // inputs are heard as when stopped — then playback starts at the frame the
    // count ends. The clicks sound with the metronome off too (at its level).
    // pause() cancels it, and no frames end one that runs. Live output only.
    void playCountIn(std::int64_t frames, std::int64_t beatFrames, int beatsPerBar);
    // File audition. Main thread: `voice` plays from its first sample at the
    // next cycle, on outputs 1/2 after the project's output, in either
    // executor, stopped or playing; what played fades out over 5 ms (a looping
    // voice keeps wrapping under the fade). Null or empty stops. Returns the
    // voice's serial (0 for a stop). A stop of the engine drops it; renders,
    // recordings and meters never contain it.
    std::uint64_t audition(std::shared_ptr<const AuditionVoice> voice);
    // Any thread: the voice playing and its frame.
    AuditionState auditionState() const;
    // Main thread (one consumer): the control messages the devices sent since
    // the last call, oldest first, appended to `out`; at most kControlRing are
    // held between calls (more are counted as dropped).
    void takeControlMidi(std::vector<ControlMidiEvent>& out);
    std::uint64_t controlMidiDrops() const;
    static constexpr std::size_t kControlRing = 1024;
    // The backend's MIDI input ports; empty when stopped.
    std::vector<std::string> midiPorts() const;
    TransportState transport() const;
    // The transport as last asked for: play() at once, before a cycle acts on it.
    bool playRequested() const;
    // Main thread: the master playrate as heard. Stopped, nothing is heard,
    // and a steady scalar is the rate the play starts at; an envelope or a
    // sync chase reads as last heard.
    double effectivePlayrate() const;

    // --- external sync ---------------------------------------------------------------
    // Main thread. The configuration the callback runs (now if running, else
    // from start()); a change of listens() or chases() recompiles the plan
    // (a sync plan has every node live, and the rate path on with pitch
    // preserved when it chases).
    Status setSync(const SyncConfig& config);
    const SyncConfig& syncConfig() const;
    // What the callback last reported; the default while stopped or off.
    SyncStatus syncStatus() const;
    // The chase scale: the live playrate is the saved rate times it, through
    // the scalar control path on a sync plan. Never saved.
    void setSyncRate(double scale);
    double syncRate() const;
    // MIDI clock and MTC output: messages written to, and refused by, each
    // BackendMidi::outputs() index since start.
    std::uint64_t syncOutputSent(std::size_t port) const;
    std::uint64_t syncOutputDropped(std::size_t port) const;
    std::vector<std::string> midiOutputPorts() const;
    std::vector<std::int64_t> midiOutputLatency() const;
    // Main thread: waits (bounded) until every transport request is acted on,
    // so transport() reports the new state: with anticipation until the
    // renderer is in the request's epoch and the callback plays or stands as
    // asked, else for two audio cycles (none for a manual backend).
    // Not acted on within the bound (a stalled device or a starved renderer):
    // `engine.transport`, and transport() may still report the old state; the
    // request stays queued and takes effect when the device runs again.
    // Bounded by transportWaitSeconds().
    Status awaitTransport();
    Status awaitTransport(double timeoutSeconds);
    // Anticipative, main thread: waits until `frames` of the current
    // transport epoch are rendered ahead of the playhead (at most the
    // render-ahead amount; before the epoch is heard, at least the whole
    // render block its pre-roll waits for), until the renderer can hold no
    // more, or the transport is paused. False on timeout.
    // Bounded by awaitSeconds() unless a bound is passed.
    bool awaitRendered(std::int64_t frames);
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
    bool awaitPlan();
    bool awaitPlan(double timeoutSeconds);
    // Audio cycles that found no rendered audio while playing (after the
    // pre-roll of a start or seek).
    std::uint64_t anticipationMisses() const;
    // Audio cycles that were silent while playing because the disk had not
    // brought the audio in time.
    std::uint64_t diskMisses() const;
    // Callback cycles in which a bridged plug-in did not answer by the
    // cycle's bridge deadline: each ran past its period.
    std::uint64_t bridgeLateCycles() const;
    // Callback cycles with bridged calls that ran past their period, by
    // cause (ADR-0081 diagnostics): a call's wait reached the deadline; the
    // bridged waits took the overrun without reaching it; or the cycle was
    // not waiting on the bridge (its own work, or its thread descheduled).
    struct BridgeOverruns {
        std::uint64_t lateWait = 0, slowBridge = 0, notWaiting = 0;
        std::int64_t longestCycleNs = 0;  // of the cycles with bridged calls
    };
    BridgeOverruns bridgeOverruns() const;
    // Main thread: the callback against its deadline since start().
    DeadlineReport deadlines() const;
    // Recording (main thread): capture starts with the first played cycle,
    // placed where the performer heard it (device and plan latency).
    // Main thread: masters recording their output, for the plans the next
    // load() builds. Their record taps stay while they are listed.
    void setRecordingMasters(std::vector<RecordingMaster> masters);
    // The next load() leaves these silent, until none are given.
    void setReplacedItems(ReplacedItems items);
    // Main thread: what the sessions of the next load()s call the tracks of a recording under way.
    // None: as when it began.
    void setRecordedTracks(std::optional<std::vector<RecordedTrack>> tracks);
    Status startRecording(std::vector<RecordTarget> targets, RecordedPunch punch = {});
    Status setRecordingPunch(RecordedPunch punch);  // model thread only, never the callback
    // Whether the recording that runs is what one started now with `targets`
    // would be, but for the names of its files. (Also yes where the loaded plan
    // cannot say.)
    bool recordsAs(std::vector<RecordTarget> targets, RecordedPunch punch);
    // One that has captured nothing yet leaves no file and no take.
    // Also retrieves takes finalized by stop(), once, after the device stopped.
    Result<std::vector<RecordedTake>> stopRecording();
    std::vector<RecordingError> takeRecordingErrors();
    // While recording: how far its MIDI has got, and that MIDI as stopRecording() would give it
    // now, but for the notes that still sound.
    RecordedMidiProgress recordedMidi() const;
    std::vector<RecordedTake> midiSoFar();
    // And where in the song it has been, as the runs of a take. None before it began.
    std::vector<RecordedSegment> recordedRuns();
    bool recording() const;
    // Tests: while held, the renderer renders nothing. Wait for its
    // acknowledgement before driving a manual backend into an underrun.
    void holdRenderer(bool hold);
    bool awaitRendererHeld();
    // Tests: the renderer renders each epoch until its stream reaches `stream`
    // and holds there (INT64_MAX: no hold). awaitRendered(stream) then says
    // it has got there, so a manual backend can play into what it left.
    void holdRendererFrom(std::int64_t stream);
    const EngineOptions& options() const;
    unsigned liveHelpers() const;  // main thread: enabled capacity, 0 when serial
    // Main thread: the threads that work to the device's deadline, the
    // callback's (once it has run, Linux only) and the live helpers'. For
    // counting their page faults (realtime.md).
    std::vector<std::thread::native_handle_type> deadlineThreads();
    // The background threads' real-time priority: below the kernel's threaded
    // interrupts (50) and the audio threads rtkit grants other applications
    // (up to 20). Any real-time level outruns normal desktop load, and 200 ms
    // of render-ahead needs no more.
    static constexpr int kBackgroundPriority = 10;
    // What each thread class runs with, recorded (and verified) at start; None
    // for a class without threads, and for all while stopped. Main thread.
    struct Scheduling {
        ThreadPolicy callback, live, renderer, background;
        CpuPlacement placement;
    };
    const Scheduling& scheduling() const;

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
    std::uint64_t planGeneration() const;  // main thread
    // Moves by two with each patch-only edit: plug-in outputs that carry
    // another value were produced before it. Main thread.
    std::uint64_t patchSequence() const;
    // Main thread: the last plan load() published has the device callback
    // process a bridged plug-in (one on a live node, or any with the
    // in-callback executor). False when stopped.
    bool bridgedLive() const;
    std::uint64_t pluginOutputDrops() const;
    // Modulation events that waited past their grid point for room (a full
    // block or a bridged block's cut): cumulative, any thread.
    std::uint64_t modulationDeferred() const;
    // Telemetry, main thread: each bound modulation route's target's last
    // offset in the newest plan (a plug-in's as a fraction of its CLAP range,
    // a mixer target's in dB or percent), and that of each rack cable into a
    // parameter its envelope carries. An inert route, or one no plan binds
    // yet, is absent.
    std::map<model::Id, double> modulationOffsets() const;

    // --- The clip launcher (launcher.md) ---
    // Main thread: queues the requests at the next `quantize` boundary at or
    // after the latest of their tracks' floors (none: the floor; stopped: the
    // play position, applied at the play start). A newer request for a track
    // replaces its pending one. launch.queue when the queue is full,
    // launch.clip when a track's node has no player for the clip, launch.later
    // while a loop change or a playrate change is on its way to the executors.
    Result<LaunchPlaced> launch(std::span<const LaunchRequest> requests,
                                model::LaunchQuantize quantize);
    // Main thread: why launch() would refuse `request` for its clip or
    // track (launch.clip), without placing anything; nullopt when its checks pass or no plan is
    // published. A function of the latest published plan; launch() runs the same checks first. The
    // caller builds the request from the session it reads (the commands', not the engine's: an edit
    // can be on its way). Transport- state refusals (launch.later, launch.queue) are not reported.
    std::optional<Error> launchRefusal(const LaunchRequest& request) const;
    // Main thread: the launches applied since the engine started, in order
    // of epoch and running frame (service() collects them), and the pending
    // ones.
    const std::vector<LaunchLogEntry>& launchLog() const;
    std::vector<LaunchPending> launchesPending() const;
    std::vector<TrackLaunch> launchState() const;
    // Main thread: what the running plan's player for `clip` on `track`
    // follows by, and whether the follow budget forced that; unset when the
    // plan has no such player.
    std::optional<ClipFollowed> clipFollowed(model::Id track, model::Id clip) const;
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
    // runs on the song's count, through rate edits, and while the pitch is
    // kept, over launched audio too.
    Status captureLaunches(bool on, std::optional<model::LaunchQuantize> quantize = std::nullopt);
    // Main thread: the running capture, else the last one; none before the
    // first. Collects the executors' acknowledgements first.
    std::optional<LaunchCapture> launchCapture();
    bool launchCapturing() const;  // main thread
    // Main thread: the versions whose ids a capture that runs or begins from here on has
    // (LaunchLogEntry::version).
    std::set<std::uint64_t> launchVersions();
    // Main thread: this engine has lost a launch ack (a full ring), so the
    // launch log, and launch.state's tracks, may miss a launch that was
    // heard; sticky for the engine's life.
    bool launchesUnlogged() const;
    // Main thread: launch.commit wrote the capture in `version`
    // (EngineApp's captureUncommitted, the stop's warning).
    void markCaptureCommitted(std::uint64_t version);
    // Main thread: a running capture waits for a quantized end's boundary
    // (launch.state's capture_ends), whoever asked for it.
    bool launchCaptureEnding() const;
    // ... and how many seconds are left until that is heard. service() ends it
    // then: what is edited later is not in it.
    std::optional<double> launchCaptureLeft() const;
    // How long to wait until the device has gone on by `seconds`, in milliseconds: at least a
    // block, as its clock counts in those and may be late, and nothing once it has.
    std::uint64_t deviceMs(double seconds) const;

    std::uint32_t outputLatency() const;
    void setMidiPreferences(MidiPortPreferences inputs, MidiPortPreferences outputs);
    std::uint64_t midiPortDropped(bool output, std::size_t port) const;
    std::uint32_t midiLeadFrames() const;
    // Owner thread: the shared audio lead (routed notes, clock, SPP and MTC)
    // with one port's offset at a candidate value.
    std::uint32_t midiLeadForOffset(std::size_t port, double offsetMs) const;
    const std::vector<std::string>& warnings() const;

    // --- meters (realtime.md) --------------------------------------------
    // The bank the GUI's meters read. Created with the backend and kept across
    // plan swaps; null while the engine is stopped (and for offline renders,
    // which do not meter). The audio threads write it; read it from the main
    // thread — see EngineApp::meters().
    std::shared_ptr<MeterBank> meterBank() const;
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
    std::uint64_t processErrors() const;
    // Audio cycles run since start (the main thread's way to see a request acted on).
    std::uint64_t cycles() const;
    const BackendConfig& config() const;
    // True when the last stop() stopped the plugins in the backend's final
    // (audio-thread) callback, as the Backend contract promises.
    bool lastStopOnAudioThread() const;

  private:
    friend struct EngineTestAccess;  // defined by the tests alone
    std::unique_ptr<Impl> impl_;
};

}  // namespace supple::engine

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What Engine holds and does (ADR-0107): its state by the thread that owns it,
// and the work of the main thread, the device callback and the renderer.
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

#include "devices/audition_output.h"
#include "launcher/launch_control.h"
#include "launcher/launch_queue.h"
#include "playback/executors.h"
#include "playback/metronome.h"
#include "playback/playback_view.h"
#include "plugins/plugin_output_queue.h"
#include "recording/held_midi.h"
#include "supple/audio/audio_file.h"
#include "supple/base/handoff.h"
#include "supple/base/main_thread_wake.h"
#include "supple/base/rt.h"
#include "supple/base/spsc.h"
#include "supple/base/thread.h"
#include "supple/engine/audition.h"
#include "supple/engine/backend.h"
#include "supple/engine/launch.h"
#include "supple/engine/media_cache.h"
#include "supple/engine/midi_ports.h"
#include "supple/engine/realtime.h"
#include "supple/engine/recording_types.h"
#include "supple/engine/sync.h"
#include "supple/engine/transport.h"

namespace supple::rack {
class Instance;
}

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
struct CutWindow;
class CutFade;
class DeviceSmoother;
}  // namespace detail

// Engine checks, in Debug builds without RealtimeSanitizer, that each
// group of its state is touched only by the thread that owns it
// (checkOwner). Release and rtsan builds compile the checks out.
#if !defined(NDEBUG) && !defined(SUPPLE_RTSAN_ENABLED)
#define SUPPLE_ENGINE_OWNER_CHECKS 1
#else
#define SUPPLE_ENGINE_OWNER_CHECKS 0
#endif

struct Engine::Impl {
    Impl(InstancePool& plugins, MediaCache& media, EngineOptions options);
    ~Impl();
    // Engine's, documented there.
    void setMainThreadWake(MainThreadWake& wake) {
        start_.mainWake_ = &wake;
        shared_.launch.setMainThreadWake(&wake);
    }
    void armOutputWake(std::uint64_t epoch, std::int64_t stream);
    Status start(Backend& backend, const BackendConfig& config);
    void stop();
    bool running() const { return control().backend_ != nullptr; }
    Status load(const model::Session& session, const std::filesystem::path& projectDir = {});
    Status loadOnBeats(const model::Session& session, const std::filesystem::path& projectDir,
                       const LoopRange& loop);
    std::optional<Error> takeUnplayedEdit() {
        return std::exchange(control().unplayedEdit_, std::nullopt);
    }
    std::optional<Error> takeDiskError() {
        return std::exchange(control().diskError_, std::nullopt);
    }
    const std::shared_ptr<const model::Session>& latestSession() const { return control().latest_; }
    bool setWriteHolds(std::vector<model::EnvTarget> holds, bool apply = true);
    const std::vector<model::EnvTarget>& writeHolds() const { return control().writeHolds_; }
    std::uint64_t mixEdits() const { return control().mixEdits_; }
    std::uint64_t buffersReused() const;
    std::uint64_t buffersMade() const;
    std::uint64_t patchEdits() const { return control().patchEdits_; }
    Status preparePlay();
    void play();
    void pause();
    void seek(double seconds);
    Status prepareSeek(double seconds);
    // Begins a new epoch there, with the loop a playrate seek prepared.
    void relocateTo(double seconds);
    void relocateTo(std::int64_t sample);
    // While it plays, in the epoch that runs where no end of the loop before or
    // after is near (moveLoop), else in one of its own (relocateLoop).
    void setLoop(const LoopRange& loop);
    LoopRange loopRange(double startSeconds, double endSeconds, bool on) const;
    LoopRange loop() const { return readLoop(); }
    void playCountIn(std::int64_t frames, std::int64_t beatFrames, int beatsPerBar);
    detail::AuditionOutput& audition() { return audition_; }
    detail::Metronome& metronome() { return metronome_; }
    detail::PluginOutputQueue& pluginOutputs() { return pluginOutputs_; }
    void takeControlMidi(std::vector<ControlMidiEvent>& out);
    std::uint64_t controlMidiDrops() const { return shared_.outputs.controlDrops_.load(); }
    std::vector<std::string> midiPorts() const {
        return control().backend_ ? control().backend_->midi().inputs().names
                                  : std::vector<std::string>{};
    }
    TransportState transport() const;
    bool playRequested() const {
        return shared_.xport.wantPlaying_.load(std::memory_order_acquire);
    }
    double effectivePlayrate() const;
    Status setSync(const SyncConfig& config);
    const SyncConfig& syncConfig() const { return control().syncConfig_; }
    SyncStatus syncStatus() const;
    void setSyncRate(double scale);
    double syncRate() const { return control().syncScale_; }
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
        return control().backend_ ? control().backend_->midi().outputs().names
                                  : std::vector<std::string>{};
    }
    std::vector<std::int64_t> midiOutputLatency() const {
        return control().backend_ ? control().backend_->midiOutputLatency()
                                  : std::vector<std::int64_t>{};
    }
    Status awaitTransport() { return awaitTransport(transportWaitSeconds()); }
    Status awaitTransport(double timeoutSeconds);
    bool awaitRendered(std::int64_t frames) { return awaitRendered(frames, awaitSeconds()); }
    bool awaitRendered(std::int64_t frames, double timeoutSeconds);
    std::int64_t renderedAhead() const;
    bool awaitPlan() { return awaitPlan(awaitSeconds()); }
    bool awaitPlan(double timeoutSeconds);
    std::uint64_t anticipationMisses() const { return shared_.counters.misses_.load(); }
    std::uint64_t diskMisses() const { return shared_.counters.diskMisses_.load(); }
    std::uint64_t bridgeLateCycles() const { return shared_.counters.bridgeLate_.load(); }
    BridgeOverruns bridgeOverruns() const {
        return {shared_.counters.overrunLateWait_.load(),
                shared_.counters.overrunSlowBridge_.load(),
                shared_.counters.overrunNotWaiting_.load(),
                shared_.counters.longestBridgedCycle_.load()};
    }
    DeadlineReport deadlines() const;
    void setReplacedItems(ReplacedItems items) { control().replacedItems_ = std::move(items); }
    void setRecordedTracks(std::optional<std::vector<RecordedTrack>> tracks) {
        control().recordedTracks_ = std::move(tracks);
    }
    void setRecordingMasters(std::vector<RecordingMaster> masters) {
        control().recordingMasters_ = std::move(masters);
    }
    Status startRecording(std::vector<RecordTarget> targets, RecordedPunch punch = {});
    Status setRecordingPunch(RecordedPunch punch);
    bool recordsAs(std::vector<RecordTarget> targets, RecordedPunch punch);
    Result<std::vector<RecordedTake>> stopRecording();
    std::vector<RecordingError> takeRecordingErrors();
    RecordedMidiProgress recordedMidi() const;
    std::vector<RecordedTake> midiSoFar();
    std::vector<RecordedSegment> recordedRuns();
    bool recording() const { return control().recorderOwned_ != nullptr; }
    void holdRenderer(bool hold) {
        shared_.rendered.holdSeen_.store(false, std::memory_order_release);
        shared_.rendered.hold_.store(hold, std::memory_order_release);
        wakeRenderer();
    }
    bool awaitRendererHeld();
    void holdRendererFrom(std::int64_t stream) {
        shared_.rendered.holdFrom_.store(stream, std::memory_order_release);
        wakeRenderer();
    }
    const EngineOptions& options() const { return start_.options_; }
    unsigned liveHelpers() const;
    std::vector<std::thread::native_handle_type> deadlineThreads();
    const Scheduling& scheduling() const { return control().scheduling_; }
    void service(const BackendStatus* device = nullptr);
    std::vector<model::Id> takeDirtyStates();
    // What the callback has played, all three of one moment.
    struct PlayedPosition {
        std::uint64_t epoch = 0;
        std::int64_t stream = 0, pos = 0;
    };
    PlayedPosition readPosition() const;
    std::int64_t playedStream(std::uint64_t epoch) const;
    std::optional<RackLatencyInfo> rackLatencies(model::Id rack, std::uint64_t version) const;
    std::uint64_t planGeneration() const { return control().publishedGen_; }
    std::uint64_t patchSequence() const {
        return shared_.handoff.patchSeq_.load(std::memory_order_relaxed);
    }
    bool bridgedLive() const { return control().bridgedLive_; }
    std::map<model::Id, double> modulationOffsets() const;
    detail::LaunchControl& launcher() noexcept {
        checkOwner(Owner::Control);
        return launcher_;
    }
    const detail::LaunchControl& launcher() const noexcept {
        checkOwner(Owner::Control);
        return launcher_;
    }
    std::uint32_t outputLatency() const;
    void setMidiPreferences(MidiPortPreferences inputs, MidiPortPreferences outputs);
    std::uint64_t midiPortDropped(bool output, std::size_t port) const;
    std::uint32_t midiLeadFrames() const;
    std::uint32_t midiLeadForOffset(std::size_t port, double offsetMs) const;
    const std::vector<std::string>& warnings() const { return control().warnings_; }
    std::shared_ptr<MeterBank> meterBank() const { return shared_.outputs.meters_; }
    MeterClock meterClock() const;
    std::uint64_t processErrors() const { return shared_.counters.processErrors_.load(); }
    std::uint64_t cycles() const { return shared_.played.cycles_.load(std::memory_order_acquire); }
    const BackendConfig& config() const { return start_.config_; }
    bool lastStopOnAudioThread() const { return shared_.shutdown.stoppedOnAudioThread_.load(); }

    void cycle(const float* const* in, float* const* out, std::uint32_t frames) SUPPLE_RT;
    // cycle() after its bookkeeping: count-in, then the transport's work.
    void cycleTransport(const float* const* in, float* const* out, std::uint32_t frames) SUPPLE_RT;
    // External sync: the runtime the main thread published, the one the
    // callback adopted, every one the main thread still owns.
    void runSync(const float* const* in, float* const* out, std::uint32_t frames,
                 double timelineBefore, std::int64_t streamBefore, std::uint64_t epochBefore,
                 bool playingBefore) SUPPLE_RT;
    void publishSyncStatus(const SyncStatus& status) SUPPLE_RT;
    Status startSync();            // main thread: a runtime for the running device
    void sayFarewell() SUPPLE_RT;  // audio thread: the current runtime's
    static constexpr std::size_t kSyncWords = (sizeof(SyncStatus) + 7) / 8;
    // One part of a device cycle (a count-in splits a cycle where it ends):
    // `midiBase` is where the part starts in the cycle's device MIDI.
    void cycleBody(const float* const* in, float* const* out, std::uint32_t frames,
                   std::uint32_t midiBase) SUPPLE_RT;
    struct ExecutorState;
    // The backend's last callback, without frames, once it stops.
    void finalCallback() SUPPLE_RT;
    // Stops what `x` processes and gives up its instances and `modules`.
    void letGo(ExecutorState& x, const std::vector<rack::Instance*>* modules) SUPPLE_RT;

    // In-callback: every node runs here.
    void callbackCycle(const float* const* in, float* const* out, std::uint32_t cycle,
                       std::uint32_t midiBase) SUPPLE_RT;
    // The plan to run now, for as many of the cycle's `frames` as it lets stand: then the next
    // queued one takes over.
    detail::Plan* nextPlan(std::uint32_t& frames) SUPPLE_RT;
    void enterEpoch(ExecutorState& cx) SUPPLE_RT;
    void runStopped(ExecutorState& cx, float* const* out, std::uint32_t frames,
                    std::uint32_t midiBase) SUPPLE_RT;
    // False when a block failed: the whole cycle is to be silent.
    bool playBlocks(ExecutorState& cx, const float* const* in, float* const* out,
                    std::uint32_t frames, std::uint32_t midiBase) SUPPLE_RT;

    // Either executor on the callback, for `k` frames of `plan` from `pos`:
    // what it hears of the device, what the recorder takes, and the word of
    // where it is for the other threads.
    void giveDeviceInput(detail::Plan& plan, const float* const* in,
                         std::uint32_t midiBase) SUPPLE_RT;
    // What the player holds, with the cycle's events before its frame `until`.
    void hearPlayer(std::uint32_t until) SUPPLE_RT;
    // After a capture(), the first or a later one, of `frames` from the cycle's `midiAt` on.
    void recordMidi(detail::Recorder& recorder, bool first, std::uint32_t midiAt,
                    std::uint32_t frames) SUPPLE_RT;
    void record(const detail::Plan& plan, const float* const* in, std::uint32_t midiAt,
                std::uint32_t k, std::int64_t pos, bool live) SUPPLE_RT;
    // A part of a cycle without the audio it should play: counted by its cause.
    void countMiss() SUPPLE_RT;
    // `frames` the callback's own nodes held for the disk.
    void countDiskHold(std::uint32_t frames) SUPPLE_RT;
    double playedRate(const detail::Plan& plan, std::int64_t pos, bool live) const SUPPLE_RT;
    void publishPlayed(detail::Plan& plan, std::int64_t pos, std::int64_t stream,
                       bool live) SUPPLE_RT;
    void publishPosition(std::int64_t pos, std::int64_t stream, double timeline,
                         double rate) SUPPLE_RT;
    // The main thread, if an edit waits for `stream` of `epoch` to be played.
    void wakeDeferredEdit(std::uint64_t epoch, std::int64_t stream) SUPPLE_RT;
    // An executor cannot take rate plan `plan` over: the main thread prepares a
    // fresh seek (recoverRate).
    void askReseek(const detail::Plan& plan) SUPPLE_RT;
    // It passed rate plan `plan` by, whose epoch has ended. A seek published its
    // own plan with the new epoch, a pause none: then no other plan has the edit.
    void missedEpoch(const detail::Plan& plan) SUPPLE_RT;
    // Anticipative: the callback's work — the master ring, or the live nodes.
    void anticipativeCycle(const float* const* in, float* const* out, std::uint32_t frames,
                           std::uint32_t midiBase) SUPPLE_RT;
    // Returns the frames rendered (fewer than asked at a loop wrap).
    // `offset`: where this part starts in the cycle (for the device MIDI).
    // The device outputs from `offset`: silence, or the plan's output masters.
    void silence(float* const* out, std::uint32_t offset, std::uint32_t k) const SUPPLE_RT;
    // Where in `out` the clicks and an audition are added.
    detail::SideOutput beside(float* const* out) const SUPPLE_RT;
    void writeDevice(detail::Plan& p, float* const* out, std::uint32_t offset,
                     std::uint32_t k) const SUPPLE_RT;
    // The transport de-click (EngineOptions::smoothTransport,
    // device_smoothing.h), on the device outputs an executor has just
    // written, before the clicks, LTC, the count-in and audition: `k` frames
    // from `offset`, of which the first `valid` are program audio the
    // transport plays; `p`'s monitored channels are left alone: before the
    // plan runs, prepareCut gives it the fade of what plays in them. `valid`
    // is what the renderer handed over, `own` what the callback's nodes play.
    // Returned: the part's window for smoothDevice, or null (a part without
    // nodes, or longer than a window). A new epoch cuts (smoothCut); a device
    // silenced outright drops (smoothDrop).
    const detail::CutWindow* prepareCut(detail::Plan& p, std::uint32_t k, std::uint32_t valid,
                                        std::uint32_t own) SUPPLE_RT;
    void smoothDevice(const detail::Plan* p, float* const* out, std::uint32_t offset,
                      std::uint32_t k, std::uint32_t valid,
                      const detail::CutWindow* cut = nullptr) SUPPLE_RT;
    // Where the callback plays only what was rendered.
    void smoothOwn(const detail::Plan* p, std::uint32_t k, std::uint32_t valid) SUPPLE_RT;
    void smoothCut() SUPPLE_RT;
    // Whether `next` waits for what the song played beside an input to fade out (`cut`: from now
    // on), `late` frames behind where it does. Only the plan that this was heard by can tell it
    // from the input.
    bool fadesFirst(const detail::Plan* now, const detail::Plan& next, bool cut,
                    std::int64_t late = 0) const SUPPLE_RT;
    void smoothDrop() SUPPLE_RT;
    // `out` advanced by `by` frames, every device channel.
    std::array<float*, model::kMaxDeviceOutputs> advanced(float* const* out,
                                                          std::uint32_t by) const SUPPLE_RT;
    bool wantNow() const SUPPLE_RT { return callback().xport_.want && !callback().countHold_; }
    // Adopts the plans the renderer handed over that are due; the frames until
    // the next one's turn (at most `k`).
    std::uint32_t takeHandoffs(std::uint32_t k) SUPPLE_RT;
    // The loop asked for while playing, on the callback: its in-callback
    // executor takes it by itself, the live region as the renderer passes it on
    // (takeLoopMoves). Either refuses one whose end it may have passed.
    void takeLoop(ExecutorState& cx) SUPPLE_RT;
    void takeLoopMoves() SUPPLE_RT;
    void playLoop(ExecutorState& x, const LoopRange& loop, std::uint64_t request) SUPPLE_RT;
    void refuseLoop(Side side, std::uint64_t request) SUPPLE_RT;
    // The callback has played up to frame `stream`, a loop's first.
    void noteWrap(ExecutorState& x, std::int64_t stream) SUPPLE_RT;
    // Without live nodes: plays what is rendered. Both return the frames done.
    std::uint32_t playRendered(const float* const* in, float* const* out, std::uint32_t k,
                               std::uint32_t midiAt) SUPPLE_RT;
    std::uint32_t liveRender(const float* const* in, float* const* out, std::uint32_t frames,
                             std::uint32_t offset) SUPPLE_RT;
    // False while the renderer has yet to place the epoch the callback is in.
    bool placeLive(detail::Plan& p) SUPPLE_RT;
    // What the renderer made for this position; the frames of it that are heard.
    // `playing` becomes false while that is not enough to start on.
    std::uint32_t pullFrontier(detail::Plan& p, std::uint32_t k, bool& playing) SUPPLE_RT;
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
    // Pre-roll: whether the callback may start hearing `epoch`, a cycle of
    // `frames` at its start. The renderer must have rendered a whole render
    // block of it, the whole cycle and the device's period (at most the
    // render-ahead span; prerollFrames): a first chunk cut short (a launch's
    // switch frame on a compensated track, a loop wrap) is not enough, nor one
    // block of a period a backend runs back to back (JACK).
    bool primeReady(std::uint64_t epoch, std::uint32_t frames) const SUPPLE_RT;
    std::int64_t prerollFrames(std::uint32_t frames) const SUPPLE_RT;
    // Device timing (main thread): the backend's period and latencies as
    // start(), load(), service() and startRecording() read them. The
    // render-ahead covers the period (setHorizon); sync and LTC take the
    // latencies at once; a plan that placed audio or MIDI by an older output
    // latency is compiled again by service() (deviceLatencyMoved), never
    // changed in place. `starting`: sets the horizon whatever the period.
    void takeDevice(const BackendStatus& device, bool starting = false);
    // What a recording of `targets` started now is set up with, but for its
    // files' names.
    struct RecordingSetup {
        std::vector<RecordTarget> targets;
        std::int64_t latency = 0;
        LoopRange loop;
        RecordedPunch punch;
        bool operator==(const RecordingSetup&) const = default;
    };
    RecordingSetup recordingSetup(std::vector<RecordTarget> targets, RecordedPunch punch);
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
    class RenderLoop;
    void rendererLoop(std::uint64_t firstEpoch);
    // Where an executor goes on after `k` frames of `plan` from `pos`, its nodes
    // of `cls` told of a loop wrap there.
    static std::int64_t advance(detail::Plan& plan, const LoopRange& loop, std::int64_t pos,
                                std::uint32_t k, NodeClass cls) SUPPLE_RT;
    void scheduleBackground();  // main thread, start(): renderer and pool policy
    // What the callback reads from its first cycle on.
    void prepareCallback(Backend& backend, const BackendConfig& config);
    void startLiveWorkers(Backend& backend);
    void startRenderer(Backend& backend);
    // stop(): lets external sync's Stop leave, and takes the instances back
    // once no audio thread runs.
    void awaitFarewell();
    void releasePlugins();
    void publishLiveWorkers(Backend& backend);
    // The background policy start() asks for under the callback's, or why
    // none: for the renderer and `helpers` pool threads.
    struct BackgroundRequest {
        ThreadPolicy want{ThreadPolicy::Kind::Normal, 0};
        std::string refused;
    };
    BackgroundRequest backgroundRequest(unsigned helpers) const;
    std::int64_t playedPosition(std::uint64_t epoch, std::int64_t epochStart) const;
    // The sample of a seek that opened an epoch after `taken`, the last one an
    // executor relocated for.
    std::optional<std::int64_t> seekSince(std::uint64_t taken) const;
    std::optional<std::int64_t> epochStart(std::uint64_t epoch) const;  // PlaybackView's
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
        // The loop asked for last, and the one the epoch begins with; each with
        // its request (Shared::Transport::Loop).
        LoopRange loop, startLoop;
        std::uint64_t loopSeq = 0, startLoopSeq = 0;
        bool want = false;  // wantPlaying_
        // Counts the stops of a transport that stood already: what rings on
        // through a cut ends with one.
        std::uint64_t silenceSeq = 0;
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
    // Main thread: `change` under xportSeq_ alone (a play request, a loop the
    // epoch takes: no new epoch, so nothing relocates and no capture ends), or
    // with a new epoch (writeTransport: seek, pause, relocateLoop).
    template <class F>
    void publishTransport(F&& change);
    template <class F>
    void writeTransport(F&& change);
    // The loop for the epoch that runs. False, and nothing asked for, where one
    // of its own is due: near an end, under a playrate or a launch capture.
    bool moveLoop(const LoopRange& loop);
    void relocateLoop(const LoopRange& loop);
    // A loop an executor refused begins an epoch after all. Whether one did.
    bool settleLoop();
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
    // loadNow()'s steps: a plan compiled and prepared off the audio path...
    std::vector<model::Id> stripsKeptLive() const;
    // Whether the song may still be on its way to the latest plan's rate where
    // the next one takes over.
    bool glides() const;
    bool keepsStretch() const;
    // Whether takes could now be read as they were recorded, which the latest
    // plan doesn't.
    bool settledAtRecorded() const;
    // It should play, and waits for a plan with the project's media.
    bool heldForMedia() const;
    Result<std::unique_ptr<detail::Plan>> buildPlan(const model::Session& session,
                                                    const std::filesystem::path& projectDir,
                                                    const std::vector<model::Id>& keepLive,
                                                    bool keepStretch);
    // True when an instance was replaced: the plan is to be built again.
    bool restartChanged(const detail::Plan& plan);
    void nameRecorded(detail::Plan& plan) const;  // Node::recordedAs
    void connectMidiPorts(detail::Plan& plan, const model::Session& session);
    void giveRings(detail::Plan& plan);  // and what the recorder takes from it
    // A value: its rate sources could only be prepared for a seek there, which
    // is to follow the plan.
    Result<std::optional<double>> prepareRate(detail::Plan& plan);
    // ...then the engine's newest, which the executors take.
    void publishPlan(std::unique_ptr<detail::Plan> plan, const model::Session& session,
                     std::optional<double> recoverySeek);
    // What the tempo of `plan`, over the one that plays, does to what is launched where the song is
    // left at its seconds; null where nothing is.
    std::shared_ptr<const detail::LaunchRetime> retimeInPlace(const detail::Plan& plan,
                                                              const model::Session& session,
                                                              std::optional<double> recoverySeek);
    // What it plays from the disk: waits for what it will play first, while the
    // plan before it plays on, and has the renderer woken by each page.
    void prepareDisk(detail::Plan& plan);
    void unfollowDisk();
    void noteDiskFailure();
    void giveMeterSlots(detail::Plan& plan);
    // The oldest plan generation an executor may still be using.
    std::uint64_t oldestInUse() const;
    // The rings of plans older than `oldest` (one reading of oldestInUse())
    // go to the pool, from which load() takes a ring of the shape it needs.
    void recycleRings(std::uint64_t oldest);
    std::unique_ptr<detail::ChunkRing> takeRing(std::size_t capacity, std::uint32_t frames);
    void publishPluginOutputs(detail::Plan& plan, Side side,
                              const detail::PluginOutputQueue::Block& at) SUPPLE_RT {
        if (pluginOutputs_.publish(plan, side, start_.options_.anticipative, at)) notifyMain();
    }
    void pushControlMidi() SUPPLE_RT;
    void notifyMain() SUPPLE_RT {
        if (start_.mainWake_) start_.mainWake_->notify();
    }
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
    // Where a rate plan takes over: a stream frame of its epoch, and the device
    // frame heard there.
    struct RateHand {
        std::int64_t stream = 0, device = 0;
    };
    Status prepareRatePlan(detail::Plan& plan);
    Status prepareRateHandover(detail::Plan& p, detail::Plan& previous,
                               const detail::PlayrateTimeline::Snapshot& seed, std::uint64_t epoch,
                               std::int64_t granularity, RateHand& hand);
    std::int64_t rateFrontier(std::uint64_t epoch) const;
    void primeLaunchSpares(detail::Plan& p, std::uint64_t epoch, bool changed);
    void primeStartSpares(detail::Plan& p, const RateHand& hand);
    // Classify a live edit once, before publishing any part of it.
    bool tryLiveEdit(const model::Session& session, const std::filesystem::path& projectDir);
    bool applyScalarRate(detail::Plan& plan, double saved);
    // Whether a playrate transition the executors are preparing is still ahead
    // of what is played: an edit waits for it (rateDeferred_).
    bool rateBusy() const;
    // Whether, with `stream` of `epoch` played, that transition is behind.
    bool ratePassed(std::uint64_t epoch, std::int64_t stream) const SUPPLE_RT;
    std::int64_t rateLead() const SUPPLE_RT;
    // service()'s steps.
    void reclaimSync();          // the sync runtimes the callback has moved past
    void retryScalarRate();      // a playrate move that came too late, or waits
    void recoverRate();          // an executor could not adopt a rate plan
    void seekToRecover();        // from the heard position, with fresh sources
    void compileDeferredEdit();  // once its transition was played
    bool servicePlugins();       // true: what they notified needs a new plan
    void expectPlugins();        // tells each whether the callback is to have it as it is
    // Has the callback let go of `instance` for a restart, without a plan (releaseLeaving). False:
    // it isn't the callback's to play.
    bool leaveLive(host::Instance& instance);
    void reloadIfNeeded(bool reload);
    bool applyMixValues(detail::Plan& plan, const model::Session& session);
    bool applyPatches(const model::Session& session, const std::vector<model::Id>& changed);
    bool releasesStaleCurve() const;  // a load must compile
    // Whose controls play instead of their curves: a write pass holds them, or their lanes are a
    // level that moved.
    std::vector<model::EnvTarget> playedHolds() const;
    void applyPendingHolds();  // after a shortcut that publishes no plan

    // --- State, by owner ---
    // Every data member sits with the thread that may touch it, or in Shared
    // under the protocol by which two threads do. Declared so that the start
    // constants (the helper pools and the ring) are destroyed first; stop(),
    // which ~Engine() runs, has joined every thread before then.

    // Set by the constructor for the engine's life.
    InstancePool& plugins_;
    MediaCache& media_;
    BackendUser device_{[this] { stop(); }};

    // The main thread's (the control thread: commands, load(), service(),
    // start() and stop()). The test hooks are set on it by the tests; two of
    // them are atomics the renderer reads.
    struct ControlState {
        SyncConfig syncConfig_;
        double syncScale_ = 1.0;
        std::vector<std::unique_ptr<detail::SyncRuntime>> syncRuntimes_;
        std::uint32_t syncRuntimeIds_ = 0;  // main thread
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
        // Tests only (EngineTestAccess): this many of the next prepareRatePlan
        // attempts are late, as if the renderer had passed their hand, so they
        // prepare again (the third fails, and a recovery seek follows).
        int lateAttemptsForTests_ = 0;
        bool bridgedLive_ = false;  // main thread (bridgedLive())
        // The session the engine plays: the newest published plan's, or a mix or
        // scalar edit of it. A playrate-deferred edit sets it before any plan
        // exists; rateDeferredFrom_ then holds the one it replaced, which load()
        // puts back if the deferred edit fails to compile.
        std::shared_ptr<const model::Session> latest_;
        // Main thread: a scalar playrate edit while stopped made the seek
        // transport.stop prepared stale (it holds the old rate).
        bool preparedSeekStale_ = false;
        // The launches made by the last prepared seek (LaunchControl::made),
        // whose clips it primed. One made since, while stopped, starts with the
        // play: under a stretched playrate that prepares its seek again.
        std::uint64_t preparedSeekLaunches_ = 0;
        std::optional<std::shared_ptr<const model::Session>> rateDeferredFrom_;
        // Whether a refused playrate move was pending when the deferral began:
        // the restore puts it back with rateDeferredFrom_.
        bool rateDeferredScalarPending_ = false;
        std::optional<Error> unplayedEdit_;  // takeUnplayedEdit()
        // The reader that wakes the renderer (prepareDisk), and a stream of the
        // newest plan that could not be read: said once, until none has failed.
        std::shared_ptr<detail::DiskReader> diskReader_;
        std::uint64_t diskListener_ = 0;
        std::optional<Error> diskError_;  // takeDiskError()
        bool diskFailed_ = false;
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
        // background policy on themselves as they started (start(), ADR-0012).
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
        // Lanes of one point that the newest plan has at a value their controls have left.
        std::vector<model::EnvTarget> levelHolds_;
        std::uint64_t mixEdits_ = 0;
        // The stream position, in this epoch, by which the renderer has taken the
        // last published edit it reads (applyMixValues).
        std::uint64_t renderedAheadEpoch_ = 0;
        std::int64_t renderedAheadUntil_ = 0;
        std::uint64_t patchEdits_ = 0;
        bool holdsPending_ = false;  // writeHolds_ not yet in the newest plan
        // Released since the last publishMix/seedMix, without duplicates.
        std::vector<model::EnvTarget> releasedHolds_;
        double ratePreparationSeconds_ = 0;
        std::unique_ptr<detail::Recorder> recorderOwned_;  // recording (Shared::Recording)
        RecordingSetup recordingSetup_;                    // what it was started with
        std::vector<RecordedTake> stoppedTakes_;  // main thread; retained until stopRecording()
        std::vector<RecordingMaster> recordingMasters_;             // main thread
        ReplacedItems replacedItems_;                               // main thread
        std::optional<std::vector<RecordedTrack>> recordedTracks_;  // main thread
        // The song's running count since the loop moved in `epoch`, where the
        // executors count on from its start: theirs is `behind` more (what
        // earlier wraps took back), and folds by `loop` from `from` on.
        struct LoopMoved {
            std::uint64_t epoch = UINT64_MAX;
            std::int64_t behind = 0, from = 0;
            LoopRange loop;
        };
        LoopMoved loopMoved_;
    };
    ControlState control_;

    // Touched by more than one thread: one struct per protocol, its writers
    // and readers named in its comment.
    struct Shared {
        // Transport: the main thread writes (play, pause, seek, setLoop); the
        // executors read the epoch with its seek and loop under xportSeq_
        // (readTransport).
        //
        // A loop changed while playing needs no new epoch as long as none of its
        // ends, nor of the loop before, lies between what is heard and what an
        // executor has read by now: up to there both play alike. The in-callback
        // executor takes it at its next cycle. The renderer takes it at the frame
        // it renders next, and passes it on with that frame (loopMoves_), for the
        // callback to fold by the same loop. An executor that has got too far
        // refuses (loopRefused_), and the main thread begins an epoch with it.
        struct Transport {
            // Transport requests: coalescing atomics (the latest request wins and none
            // is ever dropped), read by the audio thread at the start of each cycle.
            // The seek target changes only with the epoch, the loop and the play
            // request with the epoch or alone (moveLoop, play, playCountIn), under
            // the sequence lock below; the executors read the play request only
            // there, with the epoch it belongs to, and the main thread's readers
            // directly.
            std::atomic<bool> wantPlaying_{false};
            std::atomic<std::uint64_t> silenceSeq_{0};  // TransportSnapshot::silenceSeq
            std::atomic<std::int64_t> seekSample_{0};
            std::atomic<std::uint64_t> seekSeq_{0};
            // main thread: the epoch the last seek opened
            std::atomic<std::uint64_t> seekEpoch_{0};
            std::atomic<std::uint64_t> epoch_{0};  // main thread: seek, pause, relocateLoop
            // Epoch bumps (seek, pause, relocateLoop) with the seek target and the
            // loop, and play requests with a count-in's, written by the main thread
            // alone under one sequence lock (odd while writing), so an executor
            // starting an epoch gets exactly its seek, loop and play request.
            std::atomic<std::uint64_t> xportSeq_{0};
            // A loop with the number of the request it came with, which only grows.
            struct Loop {
                std::atomic<std::int64_t> start{0}, end{0};
                std::atomic<bool> on{false};
                std::atomic<std::uint64_t> request{0};
                LoopRange range() const SUPPLE_RT {
                    return {start.load(std::memory_order_relaxed),
                            end.load(std::memory_order_relaxed),
                            on.load(std::memory_order_relaxed)};
                }
                void store(const LoopRange& loop, std::uint64_t as) {
                    start.store(loop.start, std::memory_order_relaxed);
                    end.store(loop.end, std::memory_order_relaxed);
                    on.store(loop.on, std::memory_order_relaxed);
                    request.store(as, std::memory_order_relaxed);
                }
                void ask(const LoopRange& loop) {
                    store(loop, request.load(std::memory_order_relaxed) + 1);
                }
            };
            // The one asked for last, and the one the epoch begins with: that of
            // the last write that began one, or came while nothing played.
            Loop loop_, startLoop_;
            // Renderer -> callback: a loop it took in `epoch` at frame `stream`.
            struct LoopMove {
                std::uint64_t epoch = 0, request = 0;
                std::int64_t stream = 0;
                LoopRange loop;
            };
            SpscRing<LoopMove, 64> loopMoves_;
            // By the executors on each side: the latest request refused. And the
            // renderer's latest looked at (awaitTransport).
            PerSide<std::atomic<std::uint64_t>> loopRefused_{};
            std::atomic<std::uint64_t> loopSeen_{0};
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
            std::atomic<std::uint64_t> leaves_{
                0};  // how often a plug-in was asked to leave (leaveLive)
            std::atomic<detail::Plan*> handPlan_{nullptr};  // renderer -> callback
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
        struct Rendered {
            // The renderer holds for a launch (awaitRendered: as full).
            std::atomic<bool> rendererLaunchHeld_{false};
            // The callback's newest epoch entry (LaunchQueue::entered) as the
            // renderer decided that hold: an entry since records the end the
            // hold waits for, so the hold is no longer known until the
            // renderer looks again.
            std::atomic<std::uint64_t> rendererHeldEntered_{0};
            // It begins an epoch, and the live region has still to let go of what it plays there:
            // the device's cycles as it found that, -1 where it doesn't wait. (awaitRendered: as
            // full, as long as there was none since.)
            std::atomic<std::int64_t> rendererOwnerHeld_{-1};
            // Holding so (awaitRendered: as full), and the holds given up
            // because the callback had played all it had rendered.
            std::atomic<bool> rendererAgainHeld_{false};
            // It waits for the disk: what the callback lacks meanwhile is the
            // disk's (countMiss).
            std::atomic<bool> rendererDiskHeld_{false};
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
            // The render-ahead horizon: how far the renderer renders ahead of what the
            // callback played, and the most the callback's pre-roll waits for. The
            // main thread sets it as the device starts and whenever its period moves
            // (setHorizon; StartConstants::aheadFrames_ is its own copy); INT64_MAX
            // before. With it the device's period, for the pre-roll (prerollFrames).
            std::atomic<std::int64_t> primeAhead_{INT64_MAX};
            std::atomic<std::int64_t> primePeriod_{0};
            // Renderer: the epoch it has relocated for, once the plan made for it is handed over.
            std::atomic<std::uint64_t> epochDone_{0};
            std::atomic<std::int64_t> epochStart_{0};      // ... and where that epoch starts
            std::atomic<std::int64_t> renderedStream_{0};  // renderer: frames rendered in the epoch
        };
        Rendered rendered;

        // The callback's progress: the device callback writes what it has played
        // (stream, position and epoch, the timeline and rate clock, cycles,
        // its thread); the main thread and the
        // renderer read it.
        struct Played {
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
            std::atomic<std::uint64_t> rtPosEpoch_{0};  // ...in this epoch: stored after both
            // Odd while the callback writes these three, for who needs them of one moment.
            std::atomic<std::uint64_t> positionSequence_{0};
            class PositionWrite {
              public:
                explicit PositionWrite(Played& played) SUPPLE_RT
                    : sequence_(played.positionSequence_),
                      at_(sequence_.load(std::memory_order_relaxed)) {
                    sequence_.store(at_ + 1, std::memory_order_relaxed);
                    std::atomic_thread_fence(std::memory_order_release);
                }
                ~PositionWrite() SUPPLE_RT { sequence_.store(at_ + 2, std::memory_order_release); }
                PositionWrite(const PositionWrite&) = delete;
                PositionWrite& operator=(const PositionWrite&) = delete;

              private:
                std::atomic<std::uint64_t>& sequence_;
                const std::uint64_t at_;
            };
            // Linux only, for start-time CPU placement and deadlineThreads().
            std::atomic<std::thread::native_handle_type> callbackThread_{};
        };
        Played played;

        // The clip launcher's exchange.
        detail::LaunchQueue launch;

        // Control MIDI and meters: the callback pushes the MIDI, and counts what
        // it drops, and the executors the meter entries; the main thread drains
        // them. meters_ is set by start() before the backend runs.
        struct Outputs {
            std::unique_ptr<SpscRing<ControlMidiEvent, kControlRing>> controlMidi_ =
                std::make_unique<SpscRing<ControlMidiEvent, kControlRing>>();
            std::atomic<std::uint64_t> controlDrops_{0};
            std::shared_ptr<MeterBank> meters_;
        };
        Outputs outputs;

        // Counters: the executors and the callback count, the main thread reads.
        struct Counters {
            std::atomic<std::uint64_t> processErrors_{0};
            std::atomic<std::uint64_t> misses_{0};      // rendered too late...
            std::atomic<std::uint64_t> diskMisses_{0};  // ...or read too late
            std::atomic<std::uint64_t> bridgeLate_{0};
            std::atomic<std::uint64_t> overrunLateWait_{0}, overrunSlowBridge_{0},
                overrunNotWaiting_{0};
            std::atomic<std::int64_t> longestBridgedCycle_{0};
            std::unique_ptr<detail::DeadlineStats> deadlines_;  // set by the constructor
        };
        Counters counters;

        // External sync: the main thread publishes runtimes and asks for the
        // farewell; the callback adopts them and publishes its status words,
        // latencies and output counts.
        struct Sync {
            std::atomic<detail::SyncRuntime*> syncNext_{nullptr}, syncAdopted_{nullptr};
            std::atomic<std::int64_t> syncOutputLatency_{0}, syncInputLatency_{0},
                syncPlanLatency_{0}, syncAudioLead_{0};
            std::array<std::atomic<std::uint64_t>, kMaxSyncOutputs> syncOutSent_{},
                syncOutDropped_{};
            // Engine stop: the main thread asks the callback for the runtime's
            // farewell (Stop to running slaves) and waits for it.
            std::atomic<bool> syncFarewell_{false}, syncTransportRunning_{false};
            std::atomic<std::uint32_t> syncFarewells_{0};
            std::array<std::atomic<std::uint64_t>, kSyncWords> syncWords_{};
            std::atomic<std::uint64_t> syncSeq_{0};
        };
        Sync sync;

        struct CountIn {
            // Count-in (playCountIn): requested by the main thread with its play
            // request under Transport::xportSeq_ (countSeq_ changes on a
            // count-in or a pause, which cancels it), taken
            // by the audio thread at the start of a cycle.
            std::atomic<std::int64_t> countFrames_{0}, countBeat_{1};
            std::atomic<int> countBar_{4};
            std::atomic<std::uint64_t> countSeq_{0};
            // Whether the count of request countTaken_ still runs. The audio thread's, counting_
            // first.
            std::atomic<bool> counting_{false};
            std::atomic<std::uint64_t> countTaken_{0};
        };
        CountIn count;

        // Playrate scheduling: the main thread writes rateScheduling_ (the renderer
        // reads it) and the safe stream (the callback reads it). A main thread
        // with an edit waiting for that stream sets rateDeferredWake_; the
        // callback clears it and wakes the main thread once it has stored a
        // position that far (wakeDeferredEdit). The renderer and the callback
        // ask the main thread for a fresh seek (rateReseekGeneration_).
        struct Rate {
            std::atomic<bool> rateScheduling_{false};
            std::atomic<std::int64_t> rateSafeStream_{0};
            std::atomic<std::uint64_t> rateSafeEpoch_{0};
            // An executor asks the control thread to prepare a fresh seek for an edit
            // it cannot adopt continuously: the newest such plan (askReseek). Keep
            // playing the old plan; never spin/retry.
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
        // thread: the atomics at any time, a Hook between a manual backend's
        // cycles.
        struct TestHooks {
            // Called in the middle of a callback cycle, as a main thread acting
            // then (actAsMain; the hook disables RealtimeSanitizer itself).
            struct Hook {
                void (*call)(void*) = nullptr;
                void* context = nullptr;
            };
            Hook epochTaken;     // the in-callback executor has taken a new epoch
            Hook deferredWoken;  // the main thread was woken for a deferred edit
            Hook plansTaken;     // the callback has taken the plans handed to it, and plays next
            // The renderer is about to render a block it holds for nothing before.
            Hook rendererUnheld;
            // Where the renderer is in a pass: at its beginning; it has read the transport and
            // picked a plan; it has gone to a new epoch with that plan and has yet to hand it over;
            // it has, and has yet to publish the epoch.
            enum class PassStep { Begins, Picked, Placing, Placed };
            struct {
                void (*call)(void*, PassStep) = nullptr;
                void* context = nullptr;
            } rendererStep;
            // relocate()'s waits for the callback to enter an epoch end only
            // at a wake or the renderer's quit, never at their timeout, and
            // awaitRendered() does not wake a renderer still relocating: a missed wake
            // hangs the test.
            std::atomic<bool> patientRelocateForTests_{false};
        };
        TestHooks testHooks;
    };
    Shared shared_;
    void actAsMain(const Shared::TestHooks::Hook& hook) SUPPLE_RT;  // calls it, if set

    detail::AuditionOutput audition_;
    detail::Metronome metronome_;
    detail::PluginOutputQueue pluginOutputs_;
    detail::PlayedAlarm outputAlarm_;  // Engine::armOutputWake

    // The clip launcher's main-thread half (launcher()).
    const detail::PlaybackView playback_{*this};
    detail::LaunchControl launcher_{playback_, shared_.launch};

    // The device callback's (the audio thread), beyond its executors' own.
    struct CallbackState {
        detail::SyncRuntime* syncRt_ = nullptr;  // audio thread
        std::int64_t syncDevice_ = 0;            // audio thread: device frames since start
        bool syncPlayed_ = false;                // audio thread: the previous cycle played
        // One snapshot for the entire callback, including a cycle split by
        // the end of a count-in or a plan handoff.
        TransportSnapshot xport_;
        std::uint64_t countSeen_ = 0;
        std::int64_t countLeft_ = 0, countPos_ = 0;
        bool countHold_ = false;
        std::span<const MidiInputEvent> deviceMidi_;
        detail::HeldMidi held_;           // of deviceMidi_, up to
        std::size_t deviceMidiHeld_ = 0;  // this one
        // The callback: the last handoff it skipped since its adoption; kept
        // alive while the callback's own plan is (oldestInUse), reset at the
        // adoption.
        detail::Plan* classBase_ = nullptr;
        std::uint64_t rtEpoch_ = 0;  // audio thread
        // Audio thread: epochDone_ from before it looked for plans, so that it plays no epoch with
        // a plan of the one before.
        std::uint64_t placed_ = 0;
        std::uint32_t rtOffset_ = 0;  // audio thread: into the front chunk
        bool rtPrimed_ = false;       // audio thread: played a chunk of rtEpoch_
        // Audio thread: the next plan waits for a fade, and the place it belongs to with it
        // (nextPlan, takeHandoffs).
        bool fadesFirst_ = false;
        // Audio thread, non-split (pullAhead): after a miss, the device frames
        // it may still hold silent while the renderer renders a pre-roll's
        // worth again (bounded: the renderer may wait for what it has to be
        // played); 0: not re-priming. A new epoch and start() clear it.
        std::int64_t rtReprime_ = 0;
        // Audio thread: the disk caused the gap it is in, until it plays a whole
        // part of a cycle again.
        bool diskGap_ = false;
        // The transport de-click's state (device_smoothing.h): made with the
        // engine, reset by start() before the backend runs.
        std::unique_ptr<detail::DeviceSmoother> smoother_;
        // The same clock for what the callback's own nodes play into monitored
        // channels: a gap the renderer leaves is none of theirs.
        std::unique_ptr<detail::CutFade> ownFade_;
        std::uint64_t clickSeekSeen_ = 0;
        double rateEpochStart_ = 0;  // callback-only, unity trajectory before activation
        // Audio thread: the playrate that the main thread was last told rests, and in what.
        struct RateRest {
            std::uint64_t generation = 0, epoch = 0;
            double rate = 0;
            bool operator==(const RateRest&) const = default;
        } rateRest_;
        // Audio thread: the frames that takes behind late effects may still catch up with in this
        // callback, whatever the parts it is played in (shareCatchUp).
        std::int64_t catchesUp_ = 0;
        LoopRange loopC_;     // audio thread: the loop it plays
        LoopRange wrapLoop_;  // audio thread: the loop of its latest wrap
        // Audio thread: it refused a loop the renderer plays, so no later one of
        // the epoch fits either.
        bool loopLost_ = false;
    };
    CallbackState callback_;

    // The executors' own: one ExecutorState per executor, each touched by one
    // thread while the engine runs. exec(Executor::Callback) and
    // exec(Executor::Live) are the device callback's, exec(Renderer) the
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
        LoopRange loop_;               // Renderer: the loop it renders under
        // The latest loop request it acted on, and the frame of its epoch that its
        // latest wrap led to.
        std::uint64_t loopSeen_ = 0;
        std::int64_t wrappedAt_ = 0;
        bool ready_ = false;    // Live: pos_ is valid for rtEpoch_
        bool entered_ = false;  // Live: the next placement continues the renderer's nodes
        // Live: its strips play through the cut whose placement it waits for.
        bool ringsOn_ = false;
        // Some went through one since all of them started afresh (Cut::RingOn).
        bool rangOn_ = false;
        std::uint64_t silenceSeen_ = 0;  // TransportSnapshot::silenceSeq acted on
        // processErrors_ as releaseQuarantined() last read it: a changed
        // count is the only reason it looks through processing_.
        std::uint64_t errorsSeen_ = 0;
        std::uint64_t leavesSeen_ = 0;  // leaves_ as releaseLeaving() last read it
        std::int64_t leavingLeft_ = 0;  // the frames in which those that leave fade out
    };
    std::array<ExecutorState, 3> exec_;  // by Executor; through exec()

    // Debug owner-thread checks. Engine code reaches the thread-owned groups
    // through control(), callback() and exec(), which check the calling thread
    // when SUPPLE_ENGINE_OWNER_CHECKS is set and are plain member reads
    // otherwise:
    // - ControlState: any thread but an executor's (one inside cycle(), the
    //   renderer).
    // - CallbackState, exec(Callback), exec(Live): the thread inside cycle()
    //   (a manual backend's is the test's), or any thread while no backend may
    //   call it (before start() starts the backend, once stop() stopped it).
    // - exec(Renderer): the renderer thread, or any thread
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
    // Plan adoption (ADR-0107 3): one routine for every executor, in one
    // order. (a) Carry from the old plan for the executor's NodeClass: live
    // notes where it hears the device, rate sources, the mix; the renderer's
    // continuable carry into the live share. (b) Its rack modules, then its
    // share of the plan's instances (adoptShare, handing the live share over
    // unreset when continuable). (c) The swap and the rate hand position. (d)
    // Locate its nodes at the continuation (restartConsole false), or leave
    // that to the live region's first block (liveRender); the renderer then
    // sets the plan's hand position. (e) Its acknowledgements: the live
    // region's class moves (ackClassMoves), then its returns (ackReturns). (f)
    // Publish its generation: stoppedGen_ (the in-callback executor; the
    // renderer, with its handoff to the callback) or callbackGen_ (the live
    // region). What differs by executor is named in AdoptArgs.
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
    // The callback, after `frames` of `p`: lets go of its plug-ins that restart once they have
    // faded out. (It takes them again with its next block.) A new plan, which would do that, waits
    // until what is rendered ahead has played.
    void releaseLeaving(ExecutorState& x, const detail::Plan& p, std::uint32_t frames) SUPPLE_RT;
    // What a cut (a new epoch) does to the nodes someone is heard through
    // (Node::heard); every other node starts afresh.
    enum class Cut {
        RingOn,  // they play through it
        Afresh,  // they start afresh too, without a step
        Hard,    // as an offline render begins: smoothTransport is off, or it is recorded
    };
    // For a cut from which the transport plays (`want`) or stands.
    Cut cutFor(const detail::Plan* p, bool want) const SUPPLE_RT;
    // A master's or a rack's output is being recorded.
    bool recordsPlayback(const detail::Plan* p) const SUPPLE_RT;
    // Locates this class's nodes at `x.pos_` and resets what `x` owns.
    void relocateOwn(ExecutorState& x, NodeClass cls, Cut cut) SUPPLE_RT;
    // Reset owned processors, voices and held notes on this class's nodes.
    // The device callback can share in-process resets with its live pool.
    void resetOwned(ExecutorState& x, NodeClass cls = NodeClass::All,
                    Cut cut = Cut::Hard) SUPPLE_RT;

    // Epoch leave (ADR-0107 4): one routine for every executor, in one order.
    // (a) The heard end of the epoch it leaves, the caller's: the callback's
    // own stream; the renderer's, after its bounded wait for the callback
    // (relocate(): no real-time function may wait), or not known yet. (b) The
    // launches it leaves (LaunchQueue::leave), judged only on the callback;
    // the renderer's wait for the callback's end when that is not known
    // (leavePending). (c) Relocate: to the seek's sample, or the heard
    // position, its nodes located there and what it owns reset (relocateOwn);
    // the live region's waits for the renderer to place
    // the epoch (liveRender). (d) Publish the epoch it entered: the callback's rtEpoch_ and
    // rtEpochSeen_. (The renderer hands over the plan made for it first:
    // RenderLoop::publishPlaced.)
    // What differs by executor is named in LeaveArgs.
    struct LeaveArgs {
        Executor executor = Executor::Renderer;
        std::uint64_t left = 0;  // the epoch it leaves
        // (a) Where hearing ended there: the frames [0, heard) reached the
        // device. Not known yet (the renderer's wait ended first, or the
        // test hook): its leave settles once the callback's end is known.
        std::optional<std::int64_t> heard;
        // (c) Without a seek (a pause, relocateLoop), where it goes on:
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
        // verdicts and the published end.
        constexpr bool judges() const noexcept { return executor != Executor::Renderer; }
        // (c) The live region relocates once the renderer has placed the
        // epoch (liveRender), at the position it took there.
        constexpr bool defersRelocation() const noexcept { return executor == Executor::Live; }
    };
    // `x` is exec(args.executor); `t` the transport of the epoch it enters
    // (the live region: the epoch it publishes as the callback's, rtEpoch_).
    void leaveEpoch(ExecutorState& x, const TransportSnapshot& t, const LeaveArgs& args) SUPPLE_RT;
    // A pause resets in leaveEpoch. A start resets only the non-live
    // nodes so monitoring continues.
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
        // Anticipation: the renderer's chunks for the callback (null:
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

template <class F>
void Engine::Impl::publishTransport(F&& change) {
    const std::uint64_t seq = shared_.xport.xportSeq_.load(std::memory_order_relaxed);
    shared_.xport.xportSeq_.store(seq + 1, std::memory_order_relaxed);  // odd: being written
    std::atomic_thread_fence(std::memory_order_release);
    change();
    shared_.xport.xportSeq_.store(seq + 2, std::memory_order_release);
    wakeRenderer();
    notifyMain();
}

template <class F>
void Engine::Impl::writeTransport(F&& change) {
    launcher().capture().relocating();
    publishTransport([&] {
        change();
        auto& xport = shared_.xport;
        xport.startLoop_.store(xport.loop_.range(),
                               xport.loop_.request.load(std::memory_order_relaxed));
        xport.epoch_.fetch_add(1,
                               std::memory_order_release);  // anticipative: drop what is rendered
    });
}

}  // namespace supple::engine

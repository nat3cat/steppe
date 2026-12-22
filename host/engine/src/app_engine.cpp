// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// EngineApp's real-time engine: start and stop, the main-thread service, status and transport.
#include "app_internal.h"
#include "audition_loader.h"
#include "launch_commit.h"
#include "rack_runtime.h"
#include "runtime_protection.h"
#include "source_preparation.h"
#include "supple/engine/app.h"
#include "supple/engine/dummy_backend.h"
#include "supple/model/numeric.h"

#if !defined(_WIN32)
#include <poll.h>
#endif
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <optional>
#include <set>
#include <string_view>
#include <tuple>
#include "meters.h"
#include "recording.h"
#include "supple/audio/audio_file.h"
#include "supple/engine/jack.h"
#include "supple/product.h"

namespace supple::engine {

namespace fs = std::filesystem;
using model::Id;

// --- real-time engine -----------------------------------------------------------------------

namespace {
Result<RecordedPunch> punchFrames(const TransportRange& punch, double rate) {
    const long double start =
        static_cast<long double>(punch.start) * static_cast<long double>(rate);
    const long double end = static_cast<long double>(punch.end) * static_cast<long double>(rate);
    if (!std::isfinite(start) || !std::isfinite(end) || start < 0 || end < 0 ||
        start >= static_cast<long double>(detail::kRecordingClockLimit) + .5L ||
        end >= static_cast<long double>(detail::kRecordingClockLimit) + .5L)
        return Error("record.punch", "the punch is outside the recording clock range", "/punch",
                     "clear the punch or use a nonnegative range within 2^48 recording frames");
    RecordedPunch frames{punch.enabled, static_cast<std::int64_t>(std::llround(start)),
                         static_cast<std::int64_t>(std::llround(end))};
    SUPPLE_TRY(detail::validateRecordingPunch(frames));
    return frames;
}
}  // namespace
Status EngineApp::setPunch(const TransportRange& punch) {
    if (engine_ && engine_->recording()) {
        auto frames = punchFrames(punch, engine_->config().sampleRate);
        if (!frames) return std::move(frames).error();
        SUPPLE_TRY(engine_->setRecordingPunch(*frames));
    }
    punch_ = punch;
    return okStatus();
}

Status EngineApp::setAudioThreadLimit(unsigned limit) {
    if (limit > 64)
        return Error("engine.audio_threads", "audio processing thread limit is out of range",
                     "/audio_threads", "use 0 for Automatic or an integer from 1 to 64");
    audioThreadLimit_ = limit;
    return {};
}

Status EngineApp::setMemoryLock(bool requested) {
    return protections_->setMemoryLock(requested, engine_ && backend_);
}

const RuntimeProtectionStatus& EngineApp::memoryLockStatus() const {
    return protections_->memoryLock();
}

Status EngineApp::setPreventDeepIdle(bool requested) {
    return protections_->setPreventDeepIdle(requested, engine_ && backend_);
}

const RuntimeProtectionStatus& EngineApp::cpuIdleLatencyStatus() const {
    return protections_->cpuIdleLatency();
}

Status EngineApp::startEngine(Backend& backend, const BackendConfig& config) {
    return startEngine(backend, config, EngineOptions{});
}

Status EngineApp::startEngine(Backend& backend, const BackendConfig& config,
                              const EngineOptions& options) {
    if (engine_)
        return Error("engine.running", "the engine is already running", {},
                     "use engine.stop before changing the backend or starting another engine");
    auto effective = options;
    if (effective.workers < 0 && audioThreadLimit_ > 0)
        effective.workers = static_cast<int>(audioThreadLimit_ - 1);
    effective.hybridScheduling = effective.hybridScheduling && hybridScheduling_;
    engine_ = std::make_unique<Engine>(*pool_, media_, effective);
    engine_->setMainThreadWake(mainWake_);
    backend.setMainThreadWake(&mainWake_);
    engine_->setMidiPreferences(midiInputsPreferences_, midiOutputsPreferences_);
    auto st = engine_->start(backend, config);
    if (!st) {
        dropEngine();
        backend.setMainThreadWake(nullptr);
        return st;
    }
    model::Session atRate = head();
    auto project = *atRate.project;
    project.sampleRate = engine_->config().sampleRate;
    atRate.project = std::make_shared<const model::Project>(std::move(project));
    auto numeric = model::validateNumeric(atRate);
    if (numeric)
        for (const auto& range : {loop_, punch_})
            if (range.end > range.start) {
                numeric = model::checkedSeconds(atRate, range.end, "/end_seconds");
                if (!numeric) break;
            }
    if (!numeric) {
        engine_->stop();
        dropEngine();
        backend.setMainThreadWake(nullptr);
        return numeric.error();
    }
    backend_ = &backend;
    restartBackend_ = &backend;  // a caller-supplied backend: reuse it
    restartConfig_ = engine_->config();
    restartOptions_ = options;  // preserve Automatic for a later device/project restart
    restarting_ = false;
    playStart_ = 0.0;
    if (loop_.enabled || loop_.end > loop_.start)
        engine_->setLoop(loop_.start, loop_.end, loop_.enabled);
    engine_->setMetronome(metronome_.enabled, metronome_.volumeDb);
    applySync();  // before the first plan: a sync plan from the start (ADR-0071)
    auto loaded = engine_->load(head(), projectDir());
    if (!loaded) {
        haltEngine();
        return loaded;
    }
    loadedHead_ = versions_->head();
    protections_->start();
    startFaultWatch();
    return {};
}

void EngineApp::startFaultWatch() {
    faultWatch_.clear();
    processFaultBase_ = processPageFaults();
    watchFaults();
}

void EngineApp::watchFaults() {
    if (!engine_ || !processFaultBase_) return;
    for (const auto thread : engine_->deadlineThreads()) {
        const std::int64_t id = kernelThreadId(thread);
        if (id == 0 || std::any_of(faultWatch_.begin(), faultWatch_.end(),
                                   [&](const FaultWatch& w) { return w.id == id; }))
            continue;
        if (const auto now = threadPageFaults(id)) faultWatch_.push_back({id, *now, *now});
    }
}

Status EngineApp::startEngine(std::string_view backend, std::uint32_t block, bool anticipative,
                              const EngineDeviceOptions& device) {
    if (engine_)
        return Error("engine.running", "the engine is already running", {},
                     "engine.stop first to change the backend or block size");
    BackendConfig config;
    config.sampleRate = device.rate > 0 ? device.rate : view().project->sampleRate;
    config.blockSize = block;
    config.inputs = 2;          // at least the device's first stereo pair, for recording
    config.midiOutputs = true;  // device output API (ADR-0069); routing is separate
    config.midiInputs = true;   // its MIDI inputs, for MIDI tracks (ADR-0016)
    if (backend == "jack") {
#if defined(__linux__)
        JackOptions o;
        o.clientName = std::string(product::kSlug);
        o.library = options_.jackLibrary;
        o.requestRate = device.rate;  // an explicit rate is asked of the graph
        o.forceGraph = device.forceGraph;
        // One input per physical capture port (at least the first pair, at
        // most 32), so any device input can feed a track.
        if (auto names = JackBackend::captureNames(o); names && !names->empty())
            config.inputs =
                static_cast<std::uint32_t>(std::clamp<std::size_t>(names->size(), 2, 32));
        // One output per physical playback port (2 to 64): any master can
        // play to any of them (ADR-0056).
        if (device.outputs > 0)
            config.outputs = device.outputs;
        else if (auto names = JackBackend::playbackNames(o); names && !names->empty())
            config.outputs =
                static_cast<std::uint32_t>(std::clamp<std::size_t>(names->size(), 2, 64));
        ownedBackend_ = std::make_unique<JackBackend>(o);
#else
        return Error("backend.unsupported", "the JACK backend is unavailable on this platform",
                     "/backend", "select portaudio for a native device, or dummy without a device");
#endif
    } else if (backend == "portaudio") {
        config.inputs = device.inputs;
        config.outputs = device.outputs > 0 ? device.outputs : 2;
        PortAudioOptions native = device.native;
        native.changeDeviceRate = device.rate > 0;  // an explicit rate is asked of the device
        ownedBackend_ = std::make_unique<PortAudioBackend>(native);
    } else if (backend == "dummy") {
        config.outputs = device.outputs > 0 ? device.outputs : 2;
        ownedBackend_ = std::make_unique<DummyBackend>(
            DummyBackend::Options{.mode = DummyBackend::Mode::Thread,
                                  .paced = true,
                                  .midiOutputPorts = options_.dummyMidiOutputs,
                                  .midiPorts = options_.dummyMidiInputs});
    } else {
        return Error("engine.backend", "unknown backend " + std::string(backend), {},
                     "select jack, portaudio or dummy");
    }
    auto st = startEngine(
        *ownedBackend_, config,
        EngineOptions{.anticipative = anticipative, .hybridScheduling = device.hybridScheduling});
    if (!st) {
        haltEngine();  // e.g. the project's rate is not the device's
        return st;
    }
    // The app owns this backend: a restart recreates it (the instance may be
    // dead with the device).
    engineDevice_ = device;
    engineKind_ = std::string(backend);
    engineBlock_ = block;
    engineAnticipative_ = anticipative;
    restartBackend_ = nullptr;
    return st;
}

namespace {
// A capture that has begun: placed, and heard a frame. One turned on while
// stopped is placed at once (it begins where playing starts), its launches
// already holding what each track plays then; turned off before playing,
// it has captured nothing.
bool captureBegun(const LaunchCapture& c) { return c.placed && c.frames > 0; }
}  // namespace

// Every reader of the capture comes here, and haltEngine checks the same
// rule, so the kept capture is dropped the first time anyone looks after a
// newer one has begun: when that is asked does not change what is kept
// (review round 168 S4).
std::optional<EngineApp::CaptureView> EngineApp::launchCapture() {
    auto own = engine_ ? engine_->launchCapture() : std::nullopt;
    if (own && captureBegun(*own) && keptCapture_)  // the newer one ran: it replaces it
        keptCapture_.reset();
    // A pin no capture names any more goes at once: a kept capture replaced,
    // or the engine's replaced by a newer one (review round 168 recheck 2 S3).
    if (!commitPins_.empty())
        std::erase_if(commitPins_, [&](const auto& pin) {
            return !(own && own->committedIn == pin.first) &&
                   !(keptCapture_ && keptCapture_->capture.committedIn == pin.first);
        });
    if (own && (captureBegun(*own) || !keptCapture_)) {
        const double rate = engine_->config().sampleRate;
        return described(CaptureView{std::move(*own), rate, false, CaptureEnd::None});
    }
    if (!keptCapture_) return std::nullopt;
    return described(*keptCapture_);
}

EngineApp::CaptureView EngineApp::described(CaptureView view) const {
    view.commit = captureCommit(view.capture);
    const model::Session session = this->view();  // holds the time map
    const time::TimeMap& tm = *session.timeMap;
    const double rate = view.sampleRate > 0 ? view.sampleRate : 48000.0;
    view.startBeat = tm.beatAt(double(view.capture.startSample) / rate);
    view.endBeat = tm.beatAt(double(view.capture.startSample + view.capture.frames) / rate);
    view.replacedOnBegin = view.kept && engine_ && engine_->launchCapturing();
    const CapturedPerformance perf = performanceOf(view.capture, view.sampleRate);
    view.held = heldLaunches(perf).size();
    view.holdsPerformance = captureBegun(view.capture) && holdsLaunches(perf);
    return view;
}

EngineApp::CaptureCommit EngineApp::captureCommit(const LaunchCapture& c) const {
    const std::uint64_t in = c.committedIn;
    if (in == 0) return CaptureCommit::None;
    // Set only once the commit's transaction committed (a rollback drops the
    // mark), and the version is pinned (commitPins_), so it is never
    // squashed or collected. Committed while the head reaches it: by first
    // parents (an undo takes it back, a redo restores it), or through a
    // merge of a line that holds it.
    std::set<std::uint64_t> seen;
    return reachesCommit(versions_->headVersion(versions_->branch()), in, seen)
               ? CaptureCommit::Committed
               : CaptureCommit::Undone;
}

bool EngineApp::reachesCommit(std::uint64_t at, std::uint64_t in,
                              std::set<std::uint64_t>& seen) const {
    const model::VersionStore& store = *versions_;
    while (at > in) {  // ids grow from parent to child, replays included
        if (!seen.insert(at).second) return false;  // walked from here already
        const model::Version* v = store.version(at);
        // Not retained (a source step a budget squash folded away): say it
        // is uncommitted, the side that warns.
        if (!v) return false;
        // A merge's replayed step stands for its source (review round 168
        // recheck 2 F1): the commit itself, or a later step of its line.
        if (v->replayOf >= in && reachesCommit(v->replayOf, in, seen)) return true;
        // A merge's last step: its second parent is the merged branch's head.
        if (v->parents.size() > 1 && reachesCommit(v->parents[1], in, seen)) return true;
        if (v->parents.empty()) return false;
        at = v->parents[0];
    }
    return at == in;
}

void EngineApp::applyCommitMark(const CommitMark& mark, std::uint64_t version) {
    if (mark.version != version) return;
    if (mark.kept) {
        if (!keptCapture_) return;
        keptCapture_->capture.committedIn = version;
    } else {
        if (!engine_) return;
        engine_->markCaptureCommitted(version);
    }
    if (auto lease = versions_->pin(version)) commitPins_[version] = std::move(lease);
    pruneCommitPins();
}

void EngineApp::pruneCommitPins() {
    std::set<std::uint64_t> named;
    if (keptCapture_) named.insert(keptCapture_->capture.committedIn);
    if (engine_)
        if (const auto c = engine_->launchCapture()) named.insert(c->committedIn);
    std::erase_if(commitPins_, [&](const auto& pin) { return !named.contains(pin.first); });
}

bool EngineApp::captureUncommitted() {
    const auto c = launchCapture();
    // Holding a performance as launch.commit judges it (holdsLaunches): not
    // only what a crossfade at its start faded from (round 219 F2).
    if (!c || !c->holdsPerformance) return false;
    return c->commit != CaptureCommit::Committed;  // never written, or taken back
}

void EngineApp::markCaptureCommitted(std::uint64_t version) {
    if (replaying_) return;  // a replayed launch.commit writes a recorded performance
    const auto c = launchCapture();
    if (!c) return;
    pendingCommit_ = CommitMark{version, c->kept};  // applied by commitTransaction
}

bool EngineApp::captureKept() {
    (void)launchCapture();  // a newer capture that has begun replaces it
    return keptCapture_.has_value();
}

std::optional<std::string> EngineApp::captureKeptWarning() {
    if (!captureKept() || !captureUncommitted() || !keptCapture_) return std::nullopt;
    const char* then = keptCapture_->endedBy == CaptureEnd::EngineStop
                           ? " was running when the engine stopped: it ended there and is kept "
                             "uncommitted; launch.commit writes it"
                       : keptCapture_->endedBy == CaptureEnd::Device
                           ? " was running when the audio device restarted: it ended there and "
                             "is kept uncommitted; launch.commit writes it"
                           : " is kept uncommitted: launch.commit writes it";
    return "launch: " + captureLine(*keptCapture_, then);
}

std::optional<std::string> EngineApp::captureReplaceWarning() {
    if ((engine_ && engine_->launchCapturing()) || !captureUncommitted()) return std::nullopt;
    return "launch: this capture replaces " +
           captureLine(*launchCapture(),
                       ", uncommitted, once it begins; launch.capture {on: false} before then, "
                       "and launch.commit, keep it");
}

void EngineApp::keepEngineCapture() {
    if (!engine_) return;
    if (auto c = engine_->launchCapture(); c && captureBegun(*c))
        keptCapture_ =
            CaptureView{std::move(*c), engine_->config().sampleRate, true, CaptureEnd::None};
}

std::string EngineApp::captureLine(const CaptureView& c, std::string_view then) const {
    // Worded from the view's fields, the ones a client in-process reads.
    const CaptureView d = described(c);
    const auto beat = [](double b) { return json::formatDouble(std::round(b * 1000) / 1000); };
    // What it lays down (CaptureView::held): what was launched, not what a
    // crossfade at its start faded from.
    const std::size_t n = d.held;
    return "the capture from beat " + beat(d.startBeat) + " to " + beat(d.endBeat) + " (" +
           std::to_string(n) + (n == 1 ? " launch" : " launches") + ", version " +
           std::to_string(c.capture.version) + ")" + std::string(then);
}

void EngineApp::haltEngine(CaptureEnd why) {
    // A pass the halt interrupts is never finished (ADR-0061): its writes
    // must not come back as holds or a latch tail when a successor plays or
    // records (recording, unlike play, starts no new pass).
    autoWrite_.clear();
    stopAudition();  // the engine stopping drops it (ADR-0094)
    sourcePreparation_.reset();
    pendingSourceKey_.clear();
    preparationError_.clear();
    if (engine_) {
        // The capture is kept (ADR-0097, revision 2026-11-24): a running one
        // ended here, at the heard position, while the clock still reads.
        const bool running = engine_->launchCapturing();
        if (running) (void)engine_->captureLaunches(false);
        if (auto c = engine_->launchCapture(); c && captureBegun(*c))
            keptCapture_ = CaptureView{std::move(*c), engine_->config().sampleRate, true,
                                       running ? why : CaptureEnd::None};
        engine_->stop();
        auto takes = engine_->stopRecording();
        engine_->service();
        dropEngine();
        recordingFiles_.clear();
        recordingMasters_ = false;  // the engine that held them is gone
        if (takes) {
            if (auto committed = commitTakes(*takes); !committed) {
                const auto& error = committed.error();
                auto event = json::Value::object({{"code", error.code},
                                                  {"message", error.message},
                                                  {"path", error.path},
                                                  {"hint", error.hint}});
                emit("record.error", std::move(event));
            }
        }
        pool_->prune(head());  // nothing processes now: replaced instances can go
    }
    protections_->stop();
    processFaultBase_.reset();
    faultWatch_.clear();
    if (backend_) backend_->setMainThreadWake(nullptr);
    backend_ = nullptr;
    ownedBackend_.reset();
    outputGestures_.clear();
    pendingOutputs_.clear();
    outputGeneration_ = outputPatches_ = outputEpoch_ = 0;
    outputDrops_ = voiceDrops_ = consumerDrops_ = 0;
    outputOverflow_ = false;
}

void EngineApp::stopEngine() {
    restarting_ = false;  // an explicit stop cancels a pending restart
    haltEngine();
}

// --- main-thread service ------------------------------------------------------------

void EngineApp::emitRecordingError(const RecordingError& failure) {
    if (!recordingErrorsReported_.insert(failure.file).second) return;
    const auto& error = failure.error;
    auto event = json::Value::object(
        {{"track", failure.track.str()},
         {"file", failure.file.string()},
         {"error", error.toString()},
         {"code", error.code},
         {"message", error.message},
         {"path", error.path.empty() ? "/recording/" + failure.track.str() : error.path}});
    event["hint"] =
        error.hint.empty()
            ? "save the retained audio; check free space and storage before recording again"
            : error.hint;
    emit("record.error", std::move(event));
}

void EngineApp::tick() {
    mainWake_.drain();  // re-arm before inspecting producer queues
    serviceAudition();  // a decoded file audition to the engine (ADR-0094)
    std::erase_if(jobs_,
                  [](const auto& job) { return job.finished->load(std::memory_order_acquire); });
    if (sourcePreparation_)
        if (auto ready = sourcePreparation_->take()) {
            pendingSourceKey_.clear();
            if (*ready) {
                media_.adoptSources(**ready);
                preparationError_.clear();
                headChanged();
            } else {
                preparationError_ = ready->error().toString();
                emit("engine.error", preparationError_);
            }
        }
    if (clearScripts_ && scripts_ && !scripts_->active()) {
        scripts_->clear();
        clearScripts_ = false;
    }
    if (engine_) {
        // One device status a tick: the engine's period and latencies, then
        // the restart check below (unless a controller replaced the engine).
        const Engine* const serviced = engine_.get();
        const Backend* const polled = backend_;
        const std::optional<BackendStatus> device =
            backend_ ? std::optional<BackendStatus>(backend_->status()) : std::nullopt;
        engine_->service(device ? &*device : nullptr);
        noteUnplayedEdit();
        watchFaults();  // a callback thread seen for the first time
        // ADR-0086: the idle-latency request is held while a bridged plug-in
        // plays live (acts on a change only).
        (void)protections_->setBridgedLive(backend_ && engine_->bridgedLive(), backend_ != nullptr);
        for (const auto& error : engine_->takeRecordingErrors()) emitRecordingError(error);
        serviceSync();                  // what the sync master did, to the transport (ADR-0071)
        if (!txn_) updateWriteHolds();  // a touch hold's release time passed
        consumePluginOutputs();
        pollControl();
        // Controller actions may stop or replace the engine on this thread.
        auto dirty = engine_ ? engine_->takeDirtyStates() : std::vector<model::Id>{};
        for (const auto id : dirty)
            if (std::find(pendingDirtyStates_.begin(), pendingDirtyStates_.end(), id) ==
                pendingDirtyStates_.end())
                pendingDirtyStates_.push_back(id);
        if (!txn_) captureFxStates(std::exchange(pendingDirtyStates_, {}));
        // Failures reach subscribers without a client asking.
        checkFailures();
        if (backend_ && engine_) {
            const BackendStatus b = device && engine_.get() == serviced && backend_ == polled
                                        ? *device
                                        : backend_->status();
            if (b.restartNeeded)
                beginRestart(b.restartReason.empty() ? std::string("the device changed")
                                                     : std::string(b.restartReason),
                             engine_->transport().seconds);
        }
    } else if (restarting_) {
        retryRestart();
    }
    // Probe instances also own callback, FD and timer subscriptions. Their
    // idle outputs describe the probe only and never edit an arbitrary FX.
    for (const auto& [id, instance] : scratch_) {
        instance->serviceMainThread();
        instance->takeNotifications();
        instance->takeIdleOutputs();
    }
    if (!engine_) {
        for (const auto& fx : head().fx) {
            auto notes = pool_->service(fx.id);
            if (notes.stateDirty &&
                std::find(pendingDirtyStates_.begin(), pendingDirtyStates_.end(), fx.id) ==
                    pendingDirtyStates_.end())
                pendingDirtyStates_.push_back(fx.id);
        }
        consumePluginOutputs();
        pollControl();
        checkFailures();
    }
    if (!txn_) {
        auto dirty = std::exchange(pendingDirtyStates_, {});
        captureFxStates(dirty);
    }
    maybeAutosave();
    if (commands_) commands_->flushJobEvents();
    // What the tick emitted (fx.failed, engine.restarting, …) reaches scripts
    // now, not after some later command.
    if (scripts_ && !clearScripts_) scripts_->deliver();
}

std::uint64_t EngineApp::serviceClockMs() const {
    if (fixedClock_) return fixedClock_;
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}
std::vector<host::Instance*> EngineApp::serviceInstances() const {
    auto out = pool_->instances();
    for (const auto& [id, instance] : scratch_)
        if (instance) out.push_back(instance.get());
    return out;
}
std::vector<EngineApp::ServiceFd> EngineApp::serviceFds() const {
    std::vector<ServiceFd> out;
#if !defined(_WIN32)
    for (auto* instance : serviceInstances()) {
        if (instance->isolated()) continue;  // bridge owns its subscriptions
        for (const auto& [fd, flags] : instance->watchedFds()) {
            short events = 0;
            if (flags & CLAP_POSIX_FD_READ) events |= POLLIN;
            if (flags & CLAP_POSIX_FD_WRITE) events |= POLLOUT;
            if (flags & CLAP_POSIX_FD_ERROR) events |= POLLERR;
            out.push_back({fd, events, instance});
        }
    }
#endif
    return out;
}
void EngineApp::serviceFdReady(const ServiceFd& watch, short ready) {
#if defined(_WIN32)
    (void)watch;
    (void)ready;
#else
    // A preceding ready callback/command may replace an instance or unregister
    // an fd. Never dereference a stale owner from a poll snapshot.
    for (const auto& current : serviceFds()) {
        if (current.owner != watch.owner || current.fd != watch.fd) continue;
        std::uint32_t flags = 0;
        if (ready & POLLIN) flags |= CLAP_POSIX_FD_READ;
        if (ready & POLLOUT) flags |= CLAP_POSIX_FD_WRITE;
        if (ready & (POLLERR | POLLHUP | POLLNVAL)) flags |= CLAP_POSIX_FD_ERROR;
        current.owner->onFd(current.fd, flags);
        return;
    }
#endif
}
std::optional<std::uint64_t> EngineApp::nextServiceDelayMs() const {
    std::optional<std::uint64_t> delay;
    const auto now = serviceClockMs();
    auto at = [&](std::uint64_t deadline) {
        const auto ms = deadline <= now ? 0 : deadline - now;
        if (!delay || ms < *delay) delay = ms;
    };
    if (!autosaveDir().empty() && versions_->heads() != autosaveHeads_)
        at(autosaveMs_ + kAutosaveIntervalMs);
    if (restarting_) at(std::min(restartRetryAt_, restartUntil_));
    if (!txn_)
        for (const auto& [key, commit] : learnCommits_) at(commit.lastMs + 300);
    if (!txn_ && engine_) {
        const auto& holds = engine_->writeHolds();
        for (const auto& [id, w] : autoWrite_)  // touch holds end (ADR-0061)
            if (const auto* env = head().envelopes.find(id);
                w.touched && env && env->mode == model::EnvMode::Touch &&
                std::find(holds.begin(), holds.end(), env->target) != holds.end())
                at(w.lastMs + kTouchReleaseMs);
    }
    for (auto* instance : serviceInstances()) {
        if (instance->isolated()) continue;
        const int timer = instance->nextTimerMs();
        if (timer >= 0) at(now + static_cast<std::uint64_t>(timer));
    }
    return delay;
}
std::optional<std::chrono::steady_clock::time_point> EngineApp::nextServiceDeadline() const {
    const auto delay = nextServiceDelayMs();
    if (!delay) return {};
    return std::chrono::steady_clock::now() + std::chrono::milliseconds(*delay);
}

void EngineApp::maybeAutosave() {
    if (autosaveDir().empty()) return;
    const std::uint64_t now = serviceClockMs();
    if (!autosaveMarked_) {
        autosaveMarked_ = true;
        autosaveMs_ = now;
        autosaveHeads_ = versions_->heads();
        return;
    }
    // Autosave when the project (any branch) changed and an interval passed
    // since the last one.
    if (versions_->heads() == autosaveHeads_ || now < autosaveMs_ + kAutosaveIntervalMs) return;
    autosave();
}

void EngineApp::beginRestart(std::string reason, double seconds) {
    restartReason_ = std::move(reason);
    restartError_.clear();
    restartSeconds_ = seconds;
    restartBackoff_ = 0;
    restartUntil_ = serviceClockMs() + kRestartGiveUpMs;
    restartRetryAt_ = serviceClockMs();
    // Playback stays stopped; the position and the loop are restored. The
    // capture is kept; the event names it when it is uncommitted.
    haltEngine(CaptureEnd::Device);
    restarting_ = true;
    auto ev = json::Value::object({{"reason", restartReason_}});
    if (const auto warning = captureKeptWarning()) {
        ev["warnings"] = json::Value::array();
        ev["warnings"].push_back(*warning);
    }
    emit("engine.restarting", std::move(ev));
}

void EngineApp::retryRestart() {
    const std::uint64_t now = serviceClockMs();
    if (now >= restartUntil_) {
        restarting_ = false;
        auto ev = json::Value::object(
            {{"reason", restartReason_},
             {"error", restartError_.empty() ? "device restart deadline expired" : restartError_}});
        if (const auto warning = captureKeptWarning()) {
            ev["warnings"] = json::Value::array();
            ev["warnings"].push_back(*warning);
        }
        emit("engine.error", std::move(ev));
        return;
    }
    if (now < restartRetryAt_) return;
    Status st = okStatus();
    if (!engineKind_.empty())
        st = startEngine(engineKind_, engineBlock_, engineAnticipative_, engineDevice_);
    else if (restartBackend_)
        st = startEngine(*restartBackend_, restartConfig_, restartOptions_);
    else
        st = Error("engine.restart", "there is no backend to restart", {},
                   "start a backend with engine.start before requesting a restart");
    if (st) {
        restarting_ = false;
        if (engine_) {
            engine_->seek(restartSeconds_);  // the transport position is restored
            // ... before the tick returns, or the restart says it was not
            // yet: the engine runs, and the position is still queued.
            if (auto placed = engine_->awaitTransport(); !placed) {
                auto ev = json::Value::object({{"reason", restartReason_}, {"restarted", true}});
                ev["error"] =
                    "the engine restarted, but the device has not yet taken the "
                    "restored position; it stays queued";
                emit("engine.error", std::move(ev));
            }
        }
        return;
    }
    restartError_ = st.error().toString();
    const auto finishedAt = serviceClockMs();
    if (finishedAt >= restartUntil_) {
        restarting_ = false;
        auto ev = json::Value::object({{"reason", restartReason_}, {"error", restartError_}});
        // The same warning as the give-up above (review round 168 F3).
        if (const auto warning = captureKeptWarning()) {
            ev["warnings"] = json::Value::array();
            ev["warnings"].push_back(*warning);
        }
        emit("engine.error", std::move(ev));
        return;
    }
    restartBackoff_ =
        restartBackoff_ == 0 ? 250 : std::min<std::uint64_t>(restartBackoff_ * 2, 4000);
    restartRetryAt_ = finishedAt + restartBackoff_;
}

Status EngineApp::setPluginIsolation(model::Isolation isolation) {
    if (isolation == model::Isolation::Inherit)
        return Error("preferences.plugin_isolation", "inherit is not a default isolation",
                     "/plugin_isolation", "use in_process, shared_bridge or dedicated");
    pluginIsolation_ = isolation;
    if (pool_) pool_->setDefaultIsolation(isolation);
    return okStatus();
}

model::Isolation EngineApp::effectiveIsolation(model::Id fx) const {
    const model::FxInstance* instance = head().fx.find(fx);
    if (!instance) return model::Isolation::InProcess;
    return pool_ ? pool_->effectiveIsolation(fx, *instance) : instance->isolation;
}

void EngineApp::restartFx(model::Id fx) { restartPlayers({&fx, 1}); }

void EngineApp::restartPlayers(std::span<const model::Id> effects) {
    if (effects.empty()) return;
    for (auto id : effects) {
        pool_->restart(id);
        reportedFailures_.erase(id);
    }
    headChanged();  // a running engine gets all the new instances in one plan
}

EngineBridgeTiming bridgeTimingStatus(const host::BridgeTiming::Calls& live,
                                      const Engine::BridgeOverruns& overruns) {
    EngineBridgeTiming t;
    const double calls =
        live.calls + live.settles ? static_cast<double>(live.calls + live.settles) : 1.0;
    const double answered =
        live.calls > live.late ? static_cast<double>(live.calls - live.late) : 1.0;
    t.calls = static_cast<std::int64_t>(live.calls);
    t.late = static_cast<std::int64_t>(live.late + live.lateSettles);
    t.settles = static_cast<std::int64_t>(live.settles);
    t.pastDeadline = static_cast<std::int64_t>(live.pastDeadline);
    t.spun = static_cast<std::int64_t>(live.spun);
    t.waitMaxUs = static_cast<double>(live.waitMaxNs) / 1000.0;
    t.waitMeanUs = static_cast<double>(live.waitSumNs) / calls / 1000.0;
    t.wakeMaxUs = static_cast<double>(live.wakeMaxNs) / 1000.0;
    t.wakeMeanUs = static_cast<double>(live.wakeSumNs) / answered / 1000.0;
    t.workMaxUs = static_cast<double>(live.workMaxNs) / 1000.0;
    t.returnMaxUs = static_cast<double>(live.returnMaxNs) / 1000.0;
    t.longestCycleUs = static_cast<double>(overruns.longestCycleNs) / 1000.0;
    t.wakesOver200us = static_cast<std::int64_t>(live.wakesOver200us);
    t.wakesOver1ms = static_cast<std::int64_t>(live.wakesOver1ms);
    for (int c = 0; c < 64; ++c)
        if (live.bridgeCpus >> c & 1) t.bridgeCpus.push_back(c);
    t.migrations = live.migrations;
    t.classMismatches = static_cast<std::int64_t>(live.classMismatches);
    t.overrunsLateWait = static_cast<std::int64_t>(overruns.lateWait);
    t.overrunsSlowBridge = static_cast<std::int64_t>(overruns.slowBridge);
    t.overrunsNotWaiting = static_cast<std::int64_t>(overruns.notWaiting);
    return t;
}

namespace {
// The device's fields, from one status read (engineStatus, deviceReadout).
DeviceReadout readDevice(const Engine& engine, const Backend& backend, const BackendStatus& b) {
    DeviceReadout r;
    r.running = true;
    r.backend = backend.name();
    r.sampleRate = engine.config().sampleRate;
    r.block = engine.config().blockSize;
    r.period = b.period;
    r.deviceLatency = b.outputLatency;
    // A cycle a bridged plug-in made late is an xrun too (ADR-0081).
    r.bridgeLate = static_cast<std::int64_t>(engine.bridgeLateCycles());
    r.xruns = static_cast<std::int64_t>(b.xruns) + r.bridgeLate;
    r.processErrors = static_cast<std::int64_t>(engine.processErrors());
    r.anticipationMisses = static_cast<std::int64_t>(engine.anticipationMisses());
    r.restartNeeded = b.restartNeeded;
    r.deadline = engine.deadlines();
    return r;
}
}  // namespace

DeviceReadout EngineApp::deviceReadout() const {
    if (!engine_ || !backend_) return {};
    return readDevice(*engine_, *backend_, backend_->status());
}

EngineStatus EngineApp::engineStatus() {
    EngineStatus st;
    checkFailures(&st);
    st.midiInputs = midiPortsState(false);
    st.midiOutputs = midiPortsState(true);
    st.midiLeadFrames = engine_ ? engine_->midiLeadFrames() : 0;
    st.preparingAudio = !pendingSourceKey_.empty();
    st.preparationVersion = st.preparingAudio ? head().version : 0;
    st.preparedVersion = loadedHead_ ? loadedHead_->version : 0;
    st.preparationError = preparationError_;
    st.memoryLock = protections_->memoryLock();
    st.cpuIdleLatency = protections_->cpuIdleLatency();
    st.thpOptOut = protections_->thpOptOut();
    if (processFaultBase_) {
        watchFaults();
        auto& faults = st.audioPageFaults;
#if defined(__linux__)
        faults.scope = "audio_threads";
        for (FaultWatch& w : faultWatch_) {
            // Gone keeps its last count; an id reused by a later thread, whose
            // count starts again, is not taken for it.
            if (const auto now = threadPageFaults(w.id); now && now->minor >= w.last.minor)
                w.last = *now;
            faults.minor += w.last.minor - w.base.minor;
            *faults.major += w.last.major - w.base.major;
        }
        faults.threads = static_cast<std::int64_t>(faultWatch_.size());
#else
        faults.scope = "process";
        const PageFaults now = processPageFaults();
        faults.minor = now.minor - processFaultBase_->minor;
        if (now.saturated || processFaultBase_->saturated) {
            // A counter stopped at its limit: no delta is a count (round 23).
            faults.saturated = true;
            faults.minor = 0;
            faults.major.reset();
        } else if (now.major < 0)
            faults.major.reset();
        else
            faults.major = now.major - processFaultBase_->major;
#endif
    }
    if (st.thpOptOut.error)
        st.warnings.push_back(st.thpOptOut.error->message + "; " + st.thpOptOut.error->hint);
    // An automatic hold that failed is no warning: audio plays without it, and
    // on many systems only root may make the request (ADR-0086).
    if (st.cpuIdleLatency.error && st.cpuIdleLatency.requested)
        st.warnings.push_back(st.cpuIdleLatency.error->message + "; " +
                              st.cpuIdleLatency.error->hint);
    if (st.memoryLock.error)
        st.warnings.push_back(st.memoryLock.error->message + "; " + st.memoryLock.error->hint);
    for (const auto& entry : head().fx)
        if (loadModeOf(entry.value->plugin) == LoadMode::Disable)
            st.disabledFx.push_back(entry.id.str());
    for (model::Id id : pool_->isolationFallbacks()) {
        const model::FxInstance* fx = head().fx.find(id);
        st.warnings.push_back((fx ? fx->plugin.name : id.str()) + " (" + id.str() +
                              ") runs in process: no plug-in bridge was found for the plug-in "
                              "isolation preference; reinstall, or choose In the app");
    }
    st.dropped = static_cast<std::int64_t>(outputDrops_ + consumerDrops_);
    st.voiceDropped = static_cast<std::int64_t>(voiceDrops_);
    if (engine_) st.modulationDeferred = static_cast<std::int64_t>(engine_->modulationDeferred());
    for (const model::Id& id : pool_->bridgeThreadsRefused())
        st.bridgeThreadsRefused.push_back(id.str());
    st.sync = syncReport();
    if (!engine_ || !backend_) return st;
    const BackendStatus b = backend_->status();
    static_cast<DeviceReadout&>(st) = readDevice(*engine_, *backend_, b);
    st.planLatency = engine_->outputLatency();
    st.bridgeTiming = bridgeTimingStatus(host::bridgeTiming().live, engine_->bridgeOverruns());
    st.midiDropped = static_cast<std::int64_t>(backend_->midiDropped());
    st.midiWarnings = backend_->midiWarnings();
    st.midiOutDropped = static_cast<std::int64_t>(backend_->midiOutDropped());
    st.midiOutputWarnings = backend_->midiOutputWarnings();
    st.midiOutputLatency = backend_->midiOutputLatency();
    for (const auto& warning : st.midiOutputWarnings)
        st.warnings.push_back(warning.device + ": " + warning.message + " (" +
                              std::to_string(warning.osError) + "); " + warning.hint);
    for (const auto& warning : st.midiWarnings)
        st.warnings.push_back(warning.device + ": " + warning.message + " (" +
                              std::to_string(warning.osError) + "); " + warning.hint);
    st.cycles = static_cast<std::int64_t>(engine_->cycles());
    st.midiDevicesChanged = b.midiDevicesChanged;
    if (st.midiDevicesChanged)
        st.midiDevicesMessage = "MIDI devices changed; restart the engine to pick up the new set";
    st.anticipative = engine_->options().anticipative;
    st.liveHelpers = engine_->liveHelpers();
    const auto threadClass = [](ThreadPolicy p) { return ThreadClass{p.kind, p.priority}; };
    const Engine::Scheduling& sched = engine_->scheduling();
    st.scheduling = {threadClass(sched.callback), threadClass(sched.live),
                     threadClass(sched.renderer), threadClass(sched.background)};
    st.cpuPlacement = sched.placement;
    const WorkgroupStatus group = backend_->workgroup();
    st.workgroup = {group.state,   group.joined,  group.failed,
                    group.osError, group.message, group.hint};
    const auto warnings = engine_->warnings();
    st.warnings.insert(st.warnings.end(), warnings.begin(), warnings.end());
    if (const std::shared_ptr<MeterBank> bank = engine_->meterBank()) {
        st.meterDrops.renderer = static_cast<std::int64_t>(bank->droppedRenderer());
        st.meterDrops.callback = static_cast<std::int64_t>(bank->droppedCallback());
    }
    return st;
}

std::vector<MeterReading> EngineApp::meters() {
    if (!engine_) return {};
    const std::shared_ptr<MeterBank> bank = engine_->meterBank();
    if (!bank) return {};
    const Engine::MeterClock clock = engine_->meterClock();
    return bank->read(clock.epoch, clock.heardStream);
}

std::uint64_t EngineApp::meterActivitySequence() const {
    const auto bank = engine_ ? engine_->meterBank() : nullptr;
    return bank ? bank->activitySequence() : 0;
}

void EngineApp::armMeterActivity(std::uint64_t observed, float minimumPeak) {
    if (engine_)
        if (const auto bank = engine_->meterBank()) bank->armActivity(observed, minimumPeak);
}

Result<TransportInfo> EngineApp::transport(std::string_view action, std::optional<double> seconds) {
    if (!engine_)
        return Error("engine.stopped", "the real-time engine is not running", {},
                     "engine.start first");
    std::optional<std::vector<RecordedInfo>> recorded;
    if (action == "record") {
        const model::Session s = view();
        SUPPLE_TRY(model::validateRecordingPlayrate(s));  // before creating a record folder/file
        const fs::path dir = recordDir();
        std::vector<RecordTarget> targets;
        std::set<std::string> reservedStems;
        for (const auto& e : s.tracks) {
            const model::Track& tr = *e.value;
            if (tr.record.armed && tr.record.mode == model::RecordMode::Output)
                return Error("record.output_unsupported", "output recording is not supported yet",
                             "/tracks/" + e.id.str() + "/record/mode",
                             "output recording is not supported yet; use track.set {track: \"" +
                                 e.id.str() + "\", record_mode: \"input\"}");
            if (!tr.record.armed) continue;
            const bool output = tr.type == model::StripType::Master;  // ADR-0057
            const bool routed =
                !output &&
                (tr.record.mode == model::RecordMode::MidiOverdub ||
                 tr.record.mode == model::RecordMode::MidiReplace) &&
                std::any_of(s.routes.begin(), s.routes.end(), [&](const auto& route) {
                    return route.value->to.track == e.id && route.value->midi &&
                           (route.value->from.module || route.value->from.track);
                });
            const model::Route* in =
                output || !tr.record.input ? nullptr : s.routes.find(*tr.record.input);
            const auto* midi = output ? nullptr : model::midiInputRoute(s, e.id);
            // Explicit MIDI record modes capture sends independently of the selected input.
            std::string base;
            for (char c : tr.name.empty() ? e.id.str() : tr.name)
                base += std::isalnum(static_cast<unsigned char>(c)) ? c : '-';
            // <base>-<n> free for a WAV, its sidecar and a MIDI journal alike
            // (the writer also creates each exclusively).
            // Any entry takes a name, a dangling link too (fs::exists
            // follows it and says no).
            auto occupied = [](const fs::path& p) {
                std::error_code ec;
                return fs::exists(fs::symlink_status(p, ec));
            };
            auto freeName = [&](const char* extension) {
                for (int n = 1;; ++n) {
                    const std::string stem = base + "-" + std::to_string(n);
                    auto folded = stem;
                    for (char& c : folded)
                        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
                    const fs::path file = dir / (stem + extension);
                    const bool taken = reservedStems.contains(folded) ||
                                       occupied(dir / (stem + ".wav")) ||
                                       occupied(dir / (stem + ".rec.json")) ||
                                       occupied(dir / (stem + ".midi.jsonl")) ||
                                       occupied(dir / (stem + ".audio.jsonl"));
                    if (!taken) {
                        reservedStems.insert(std::move(folded));
                        return file;
                    }
                }
            };
            if (routed || midi) {  // MIDI (ADR-0016): events; a journal for recovery (ADR-0080)
                RecordTarget t;
                t.track = e.id;
                t.midi = RecordTarget::Midi{
                    midi ? midiPortMask(engine_->midiPorts(), *midi->from.midiDevice) : 0,
                    midi && midi->midi ? midi->midi->fromChannel : 0,
                    midi && midi->midi ? midi->midi->toChannel : 0, routed};
                t.file = freeName(".midi.jsonl");
                targets.push_back(std::move(t));
                continue;
            }
            if (!output && (!in || (!in->from.hwChannels && !in->from.module))) continue;
            RecordTarget t;
            t.track = e.id;
            t.output = output;
            t.rackInput = in && in->from.module.has_value();
            if (in && in->from.hwChannels)
                for (int ch : *in->from.hwChannels) t.inputs.push_back(ch - 1);
            t.file = freeName(".wav");
            targets.push_back(std::move(t));
        }
        auto recordPunch = punchFrames(punch_, engine_->config().sampleRate);
        if (!recordPunch) return std::move(recordPunch).error();
        std::vector<fs::path> files;  // WAVs and MIDI journals: not leftovers while recording
        for (const RecordTarget& t : targets)
            if (!t.file.empty()) files.push_back(t.file);
        // A recording master's own items are silent where it records: in the
        // punch range, else everywhere (ADR-0057). The plan changes first.
        std::vector<RecordingMaster> masters;
        for (const RecordTarget& t : targets)
            if (t.output) masters.push_back({t.track, !punch_.enabled, punch_.start, punch_.end});
        if (!masters.empty()) {
            engine_->setRecordingMasters(std::move(masters));
            recordingMasters_ = true;
            headChanged();
        }
        if (auto started = engine_->startRecording(std::move(targets), *recordPunch); !started) {
            endMasterRecording();
            return std::move(started).error();
        }
        recordingFiles_ = std::move(files);
        recordingErrorsReported_.clear();
        playStart_ = engine_->transport().seconds;
        startPlaying(metronome_.countInBars);
    } else if (action == "play") {
        // Already playing: the write pass and the point stop returns to stay.
        if (!engine_->playRequested()) {
            SUPPLE_TRY(engine_->preparePlay());
            playStart_ = engine_->transport().seconds;
            beginAutomationPass(playStart_);
            startPlaying(metronome_.countInPlayback ? metronome_.countInBars : 0);
        }
    } else if (action == "pause" || action == "stop") {
        const double stopSeconds = engine_->transport().seconds;
        const bool wasPlaying = engine_->transport().playing;
        engine_->pause();
        // A position that cannot be restored is reported once the take and the
        // automation pass are safe.
        const Status moved = action == "stop" ? engine_->prepareSeek(playStart_) : okStatus();
        if (engine_->recording()) {
            auto takes = engine_->stopRecording();
            if (!takes) return std::move(takes).error();  // record.busy: still recording
            recordingFiles_.clear();
            const auto before = head().version;
            const bool masters = recordingMasters_;
            if (masters) {
                engine_->setRecordingMasters({});
                recordingMasters_ = false;
            }
            auto committed = commitTakes(*takes);
            // The masters' items play everywhere again (a commit reloads anyway).
            if (masters && head().version == before) headChanged();
            if (!committed) return std::move(committed).error();
            recorded = std::move(*committed);
        }
        if (wasPlaying) SUPPLE_TRY(finishAutomationPass(stopSeconds));
        updateWriteHolds();  // the pass is over: its curves play again
        if (!moved) return moved.error();
    } else if (action == "seek") {
        SUPPLE_TRY(engine_->prepareSeek(seconds.value_or(0.0)));
        if (!engine_->transport().playing) playStart_ = seconds.value_or(0.0);
    }
    if (action != "get") SUPPLE_TRY(engine_->awaitTransport());
    engine_->service();
    checkFailures();
    const TransportState t = engine_->transport();
    TransportInfo info;
    info.playing = t.playing;
    info.recording = engine_->recording();
    info.countingIn = t.countingIn;
    info.seconds = t.seconds;
    info.beat = view().timeMap->beatAt(t.seconds);
    info.sample = t.sample;
    info.loop = loop_;
    info.punch = punch_;
    info.recorded = std::move(recorded);
    return info;
}

void EngineApp::startPlaying(int countInBars) {
    if (countInBars <= 0) {
        engine_->play();
        return;
    }
    // Whole bars of the meter at the start position, at its tempo.
    const time::TimeMap& tm = *view().timeMap;
    const double beat = tm.beatAt(engine_->transport().seconds);
    const time::MeterChange m = tm.meterAt(tm.barBeat(beat).bar);
    const auto state = playrateState();
    const double rate = state.envelopeValue.value_or(state.requestedRate);
    const double beatSeconds =
        4.0 / static_cast<double>(m.denominator) * 60.0 / (tm.bpmAt(beat) * rate);
    const auto beatFrames =
        static_cast<std::int64_t>(std::llround(beatSeconds * engine_->config().sampleRate));
    engine_->playCountIn(beatFrames * m.numerator * countInBars, beatFrames, m.numerator);
}

void EngineApp::setMetronome(const MetronomeSettings& m) {
    metronome_ = m;
    if (engine_) engine_->setMetronome(m.enabled, m.volumeDb);
}

// --- file audition (ADR-0094) ---------------------------------------------------------------

namespace {
// The cap bounds the source audio and the resampled voice alike, so it
// counts at the higher of the source's and the device's rates (the
// resampler's round(n * device / source) frames stay within it).
std::int64_t auditionCap(std::int64_t maxFrames, double sourceRate, double deviceRate) {
    return static_cast<std::int64_t>(
        std::floor(static_cast<double>(std::max<std::int64_t>(0, maxFrames)) *
                   std::min(1.0, sourceRate / deviceRate)));
}
}  // namespace

Result<PreparedAudition> prepareAudition(audio::AudioData audio, double deviceRate,
                                         std::int64_t maxFrames, bool loop) {
    const auto usable = [](double rate) { return std::isfinite(rate) && rate > 0; };
    if (!usable(audio.sampleRate) || !usable(deviceRate))
        return Error("audition.audio", "the audio's or the device's sample rate is not usable", {},
                     "give positive, finite rates; the device's is the running engine's");
    // The callback reads both channels up to the first's length.
    const std::size_t frames = audio.frames();
    if (audio.channels.empty() ||
        std::any_of(audio.channels.begin(), audio.channels.end(),
                    [&](const auto& channel) { return channel.size() != frames; }))
        return Error("audition.audio", "the audio has no channels, or channels of unequal length",
                     {}, "give planar audio with the same frame count in each channel");
    const std::int64_t cap = auditionCap(maxFrames, audio.sampleRate, deviceRate);
    if (loop && (audio.truncated || static_cast<std::int64_t>(frames) > cap))
        return Error("audition.loop", "the audio is too long to loop: only its start would repeat",
                     {}, "play it once, or loop a shorter section");
    PreparedAudition out;
    out.deviceRate = deviceRate;
    out.info.sampleRate = audio.sampleRate;
    out.info.channels = static_cast<int>(audio.channels.size());
    out.info.truncated = static_cast<std::int64_t>(frames) > cap;
    if (out.info.truncated)
        for (auto& channel : audio.channels) channel.resize(static_cast<std::size_t>(cap));
    out.info.seconds = audio.seconds();
    auto voice = auditionVoice(std::move(audio), deviceRate, loop);
    if (!voice) return std::move(voice).error();
    out.voice = std::move(*voice);
    return out;
}

Result<AuditionInfo> EngineApp::playAudition(const fs::path& given) {
    if (!engine_)
        return Error("engine.stopped", "the engine is not running", {}, "engine.start first");
    const fs::path path = given.is_relative() ? mediaDir() / given : given;
    auto inspected = audio::inspect(path);
    if (!inspected)
        return Error("audition.file", path.string() + ": " + inspected.error().message, "/path",
                     "give a WAV, FLAC or MP3 file: an absolute path, or a name in the "
                     "project's media folder");
    stopAudition();
    const double deviceRate = engine_->config().sampleRate;
    const std::int64_t cap =
        auditionCap(options_.auditionMaxFrames, inspected->sampleRate, deviceRate);
    AuditionInfo info;
    info.path = path.string();
    info.sampleRate = inspected->sampleRate;
    info.channels = inspected->channels;
    info.truncated = inspected->frames > cap;
    info.seconds = static_cast<double>(std::min(inspected->frames, cap)) / inspected->sampleRate;
    if (!auditionLoader_)
        auditionLoader_ = std::make_unique<AuditionLoader>([this] { mainWake_.notify(); });
    auditionRate_ = deviceRate;
    auditionRequest_ = auditionLoader_->request({path, cap, auditionRate_});
    auditionDecoding_ = true;
    auditionInfo_ = info;
    return info;
}

Result<AuditionInfo> EngineApp::playPreparedAudition(const PreparedAudition& prepared,
                                                     std::string label) {
    if (!engine_)
        return Error("engine.stopped", "the engine is not running", {}, "engine.start first");
    // The device it was resampled for (it may have restarted at another rate).
    const double deviceRate = engine_->config().sampleRate;
    if (!prepared.voice || prepared.deviceRate != deviceRate)
        return Error("audition.rate", "the audio was not prepared for the device's sample rate", {},
                     "prepare it again at the running engine's rate");
    stopAudition();
    AuditionInfo info = prepared.info;
    info.path = std::move(label);
    auditionRate_ = deviceRate;
    auditionVoice_ = engine_->audition(prepared.voice);
    if (auditionVoice_ != 0) auditionInfo_ = info;  // 0: no frames, nothing plays
    return info;
}

void EngineApp::stopAudition() {
    ++auditionSerial_;
    if (auditionLoader_) auditionLoader_->cancel();
    auditionRequest_ = 0;
    auditionDecoding_ = false;
    auditionInfo_ = {};
    if (engine_ && auditionVoice_ != 0) engine_->audition(nullptr);
    auditionVoice_ = 0;
}

void EngineApp::serviceAudition() {
    if (!auditionLoader_) return;
    auto done = auditionLoader_->take();
    if (!done || !auditionDecoding_ || done->generation != auditionRequest_) return;
    auditionDecoding_ = false;
    if (!done->voice) {
        auto event = json::Value::object({{"path", auditionInfo_.path},
                                          {"code", done->voice.error().code},
                                          {"message", done->voice.error().message}});
        emit("audition.error", std::move(event));
        auditionInfo_ = {};
        return;
    }
    // The device it was resampled for (a restart in between drops it).
    if (!engine_ || engine_->config().sampleRate != auditionRate_) {
        auditionInfo_ = {};
        return;
    }
    auditionVoice_ = engine_->audition(std::move(*done->voice));
    if (auditionVoice_ == 0) auditionInfo_ = {};  // an empty file: nothing plays
}

AuditionStatus EngineApp::auditionStatus() const {
    AuditionStatus s;
    s.decoding = auditionDecoding_;
    bool playing = false;
    std::int64_t position = 0;
    if (engine_ && auditionVoice_ != 0) {
        const AuditionState state = engine_->auditionState();
        // Published and not yet taken by the callback, or playing.
        playing = state.taken < auditionVoice_ || state.serial == auditionVoice_;
        if (state.serial == auditionVoice_) position = state.position;
    }
    s.playing = s.decoding || playing;
    if (!s.playing) return s;
    s.path = auditionInfo_.path;
    s.seconds = auditionInfo_.seconds;
    if (playing && auditionRate_ > 0) s.position = static_cast<double>(position) / auditionRate_;
    if (playing && auditionInfo_.scoreBeatAt) {
        const double beat = auditionInfo_.scoreBeatAt(s.position);
        if (std::isfinite(beat) && beat >= 0) s.scoreBeat = beat;
    }
    return s;
}

void EngineApp::setLoop(const TransportRange& loop) {
    loop_ = loop;
    if (engine_) engine_->setLoop(loop.start, loop.end, loop.enabled);
}

}  // namespace supple::engine

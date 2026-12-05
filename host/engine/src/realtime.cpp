// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/realtime.h"
#include "realtime_internal.h"
#include "supple/engine/bench_probe.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <limits>
#include <numbers>
#include <set>
#include <system_error>
#include <thread>
#include <type_traits>

#include "supple/base/environment.h"
#include "supple/base/sleep.h"
#include "supple/base/thread.h"
#include "supple/diagctx/table.h"
#include "supple/host/clap_host.h"

#include <cstring>
#include "hardware_midi.h"
#include "live_workers.h"
#include "meters.h"
#include "midi_output.h"

#include "plan.h"
#include "plan_dump.h"
#include "rack_runtime.h"
#include "recording.h"
#include "sync_runtime.h"
#include "workers.h"

namespace supple::engine {

void pushMeters(MeterBank& bank, const detail::Plan& plan, const std::vector<std::size_t>& nodes,
                std::uint64_t epoch, std::int64_t stream, std::uint32_t frames,
                bool renderer) SUPPLE_RT {
    for (std::size_t i : nodes) {
        const detail::Node& node = plan.nodes[i];
        if (node.meterSlot == MeterBank::kNoSlot) continue;
        MeterEntry entry;
        entry.epoch = epoch;
        entry.stream = stream;
        entry.frames = frames;
        entry.slot = node.meterSlot;
        entry.generation = node.meterGeneration;
        for (int c = 0; c < 2; ++c) {
            entry.peak[c] = node.meterPeak[c];
            entry.sumSq[c] = node.meterSumSq[c];
        }
        if (renderer)
            bank.pushRenderer(entry);
        else
            bank.pushCallback(entry);
    }
}

namespace {

// Recorded masters the renderer runs (ADR-0057): the frames [stream, stream +
// frames) of epoch `e` the callback is playing, from their record rings.
// Called whenever the callback plays, recording or not, so the rings drain.
void pullRecordTaps(detail::Plan& p, std::uint64_t e, std::int64_t stream,
                    std::uint32_t frames) SUPPLE_RT {
    for (detail::RecordTap& tap : p.recordTaps)
        if (tap.ring >= 0)
            p.recordRings[static_cast<std::size_t>(tap.ring)]->pullAt(
                e, stream, tap.pulled.l.data(), tap.pulled.r.data(), frames);
}

void captureRoutedMidi(detail::Recorder& recorder, const detail::Plan& plan,
                       std::uint32_t frames) SUPPLE_RT {
    for (const auto& node : plan.nodes)
        if ((!plan.split || node.live) && !node.routedMidi.empty())
            recorder.captureRoutedMidi(node.id, node.routedMidi, frames);
}

}  // namespace

std::uint64_t midiPortMask(const std::vector<std::string>& ports, std::string_view device) {
    auto lower = [](std::string_view v) {
        std::string out(v);
        for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return out;
    };
    const std::string want = lower(device);
    std::uint64_t mask = 0;
    for (std::size_t i = 0; i < ports.size() && i < 64; ++i)
        if (want.empty() || want == "*" || lower(ports[i]).find(want) != std::string::npos)
            mask |= std::uint64_t{1} << i;
    return mask;
}

// --- engine --------------------------------------------------------------------------

Engine::Engine(InstancePool& plugins, MediaCache& media, EngineOptions options)
    : plugins_(plugins),
      media_(media),
      shared_{.outputs = {.rendererOutputs_ = std::make_unique<OutputQueue>(),
                          .callbackOutputs_ = std::make_unique<OutputQueue>()}},
      start_{.options_ = options} {
    control_.idleOutputs_.reserve(4096);
    start_.options_.renderBlock = std::clamp<std::uint32_t>(start_.options_.renderBlock, 64, 8192);
    start_.options_.renderAheadMs = std::clamp(start_.options_.renderAheadMs, 10.0, 2000.0);
    processing_.reserve(kMaxInstances);
    liveProcessing_.reserve(kMaxInstances);
    if (start_.options_.recycleBuffers) {
        control_.bufferPool_ = std::make_unique<detail::BufferPool>();
        control_.bufferPool_->poisonForTests = start_.options_.poisonRecycledBuffers;
    }
}

Engine::~Engine() { stop(); }

std::uint64_t Engine::buffersReused() const {
    return control_.bufferPool_ ? control_.bufferPool_->reused() : 0;
}
std::uint64_t Engine::buffersMade() const {
    return control_.bufferPool_ ? control_.bufferPool_->made() : 0;
}

void Engine::setMidiPreferences(MidiPortPreferences inputs, MidiPortPreferences outputs) {
    control_.midiInputsPreferences_ = std::move(inputs);
    control_.midiOutputsPreferences_ = std::move(outputs);
    control_.midiSettingsDirty_ = true;
}
std::uint32_t Engine::midiLeadFrames() const {
    return start_.hardwareMidi_ ? start_.hardwareMidi_->lead() : 0;
}
std::uint32_t Engine::midiLeadForOffset(std::size_t port, double offsetMs) const {
    const auto* plan = shared_.handoff.latestPlan_.load(std::memory_order_acquire);
    return plan ? static_cast<std::uint32_t>(detail::hardwareMidiLead(*plan, port, offsetMs)) : 0;
}
std::uint32_t Engine::outputLatency() const { return control_.outputLatency_ + midiLeadFrames(); }
std::uint64_t Engine::midiPortDropped(bool output, std::size_t port) const {
    return start_.hardwareMidi_ ? start_.hardwareMidi_->dropped(output, port) : 0;
}

unsigned Engine::liveHelpers() const {
    return start_.liveWorkers_ ? start_.liveWorkers_->helpers() : 0;
}

std::vector<std::thread::native_handle_type> Engine::deadlineThreads() {
    std::vector<std::thread::native_handle_type> out;
    if (start_.liveWorkers_) out = start_.liveWorkers_->handles();
    const auto callback = shared_.played.callbackThread_.load(std::memory_order_relaxed);
    if (callback != std::thread::native_handle_type{}) out.insert(out.begin(), callback);
    return out;
}

Status Engine::start(Backend& backend, const BackendConfig& config) {
    if (control_.backend_)
        return Error("engine.running", "the engine is already running", {},
                     "use engine.stop before changing the backend or starting another engine");
    if (config.outputs < 2 || config.blockSize == 0)
        return Error("engine.config", "the engine needs a block size and two outputs", {},
                     "provide a positive block_size and at least two output channels");
    start_.hardwareMidi_ = std::make_unique<detail::HardwareMidiRuntime>();
    resetAuditions();  // the callback starts with nothing to play (ADR-0094)
    shared_.shutdown.shutDown_ = false;
    shared_.shutdown.shutdownRequested_ = false;
    // Before the backend starts: its callbacks push meter entries at once.
    // Kept across plan swaps; slots for a plan's strips are assigned in load().
    shared_.outputs.meters_ = std::make_shared<MeterBank>();
    if (start_.mainWake_) shared_.outputs.meters_->setMainThreadWake(*start_.mainWake_);
    if (start_.options_.anticipative) {
        // Allocated before the backend starts: its callbacks read the ring at
        // once. Room for the render-ahead amount at up to 192 kHz.
        const auto chunks = static_cast<std::size_t>(std::ceil(
            start_.options_.renderAheadMs / 1000.0 * 192000.0 / start_.options_.renderBlock));
        start_.deviceOutputs_ = std::min<std::uint32_t>(config.outputs, 64);
        start_.ring_ = std::make_unique<detail::ChunkRing>(chunks + 2, start_.options_.renderBlock,
                                                           false, start_.deviceOutputs_);
        const TransportSnapshot t = transportSnapshot();  // the main thread writes it
        callback_.rtEpoch_ = t.epoch;
        callback_.loopC_ = t.loop;
        callback_.rtOffset_ = 0;
        callback_.rtPrimed_ = false;
        shared_.rendered.primeAhead_.store(INT64_MAX, std::memory_order_relaxed);
        livePlan_ = nullptr;
        callback_.classBase_ = nullptr;
        liveReady_ = liveEntered_ = false;
        shared_.handoff.callbackGen_.store(0);
    }
    start_.deviceInputs_ =
        std::min<std::uint32_t>(config.inputs, 64);  // the callback's copy, set before it runs
    start_.deviceOutputs_ = std::min<std::uint32_t>(config.outputs, 64);
    shared_.outputs.outputWakeAt_.store(INT64_MAX);
    shared_.outputs.outputWakeSerial_.fetch_add(1);
    callback_.outputWakeSeen_ = 0;
    start_.midiSource_ = &backend;  // before any callback (backend_ is set after start returns)
    start_.deviceRate_.store(config.sampleRate, std::memory_order_relaxed);
    callback_.syncDevice_ = 0;
    callback_.syncRt_ = nullptr;
    for (auto& n : shared_.sync.syncOutSent_) n.store(0, std::memory_order_relaxed);
    for (auto& n : shared_.sync.syncOutDropped_) n.store(0, std::memory_order_relaxed);
    shared_.sync.syncSeq_.store(0, std::memory_order_relaxed);
    auto started = backend.start(config, [this](const float* const* in, float* const* out,
                                                std::uint32_t n) { cycle(in, out, n); });
    if (!started) {
        start_.ring_.reset();
        return started;
    }
    start_.config_ = backend.config();  // what the device granted (e.g. its rate)
    // Before any plan or sync runtime is published, so their release orders
    // it for every reader that loads it after acquiring one. BridgeCycle
    // loads it at the top of a cycle, before the plan: see there.
    start_.deviceRate_.store(start_.config_.sampleRate, std::memory_order_relaxed);
    start_.hardwareMidi_->prepare(start_.config_.sampleRate, start_.config_.outputs);
    control_.backend_ = &backend;
    control_.startWarnings_.clear();
    shared_.sync.syncInputLatency_.store(backend.status().inputLatency, std::memory_order_relaxed);
    if (auto synced = startSync(); !synced)
        control_.startWarnings_.push_back("sync: " + synced.error().toString());
    control_.scheduling_ = {};
    const unsigned requested = start_.options_.workers < 0
                                   ? detail::Workers::defaultHelpers()
                                   : static_cast<unsigned>(std::min(start_.options_.workers, 64));
    const unsigned helpers =
        std::min({requested, detail::LiveWorkers::maxHelpers(), backend.liveThreadCapacity()});
    if (helpers > 0) {
        try {
            start_.liveWorkers_ = std::make_unique<detail::LiveWorkers>(
                helpers, detail::LiveWorkers::Hooks{},
                backend.nativeThreadPolicy() ? &backend : nullptr);
        } catch (const std::system_error& error) {
            control_.startWarnings_.push_back(
                "live helper creation failed: " + std::string(error.what()) +
                "; using serial processing; lower Audio processing threads and restart the engine");
        }
        if (start_.liveWorkers_)
            if (auto configured = start_.liveWorkers_->configure(backend); !configured) {
                control_.startWarnings_.push_back(configured.error().message + "; " +
                                                  configured.error().hint);
                start_.liveWorkers_.reset();
            }
    } else if (requested > 0) {
        control_.startWarnings_.push_back(
            "live multiprocessing unavailable: fewer than two usable CPUs or "
            "backend scheduling information unavailable; using serial processing; "
            "check the backend and process CPU allowance, then restart the engine");
    }
    // Callbacks already exist, but cannot see a partially configured pool.
    shared_.handoff.liveWorkersReady_.store(start_.liveWorkers_.get(), std::memory_order_release);
    control_.scheduling_.callback = backend.callbackPolicy();
    if (start_.liveWorkers_) control_.scheduling_.live = start_.liveWorkers_->policy();
    // A bridged plug-in on a live node runs in the callback's class (ADR-0081).
    host::setLiveBridgeAudioPolicy(control_.scheduling_.callback.kind == ThreadPolicy::Kind::None
                                       ? ThreadPolicy{ThreadPolicy::Kind::Normal, 0}
                                       : control_.scheduling_.callback,
                                   start_.config_.blockSize, start_.config_.sampleRate);
    if (start_.options_.anticipative) {
        start_.aheadFrames_ =
            std::max<std::int64_t>(2 * start_.options_.renderBlock,
                                   static_cast<std::int64_t>(start_.options_.renderAheadMs /
                                                             1000.0 * start_.config_.sampleRate));
        start_.aheadFrames_ = std::min<std::int64_t>(
            start_.aheadFrames_,
            static_cast<std::int64_t>(start_.ring_->mask - 1) * start_.options_.renderBlock);
        shared_.rendered.primeAhead_.store(start_.aheadFrames_, std::memory_order_release);
        const auto backgroundHelpers =
            start_.options_.workers < 0
                ? detail::Workers::defaultHelpers()
                : static_cast<unsigned>(std::min(start_.options_.workers, 64));
        Backend* native = backend.nativeThreadPolicy() &&
                                  start_.options_.background != EngineOptions::Background::Normal
                              ? &backend
                              : nullptr;
        if (native && backgroundHelpers + 3 > allowedCpuCount()) {
            native = nullptr;
            control_.startWarnings_.push_back(
                "background audio threads run at normal priority: the pool "
                "must leave two usable CPUs free; lower Audio processing threads and restart");
        }
        // macOS takes a thread's QoS only from the thread itself, so without a
        // device policy the pool and the renderer set the background policy on
        // themselves as they start; elsewhere scheduleBackground() sets it.
        std::optional<ThreadPolicy> self;
#if defined(__APPLE__)
        selfApplied_ = okStatus();
        if (!backend.nativeThreadPolicy())
            if (const auto request = backgroundRequest(backgroundHelpers);
                request.want.kind == ThreadPolicy::Kind::High)
                self = request.want;
#endif
        // The renderer joins the pool's barrier (`extra`), so one refusal leaves
        // every background thread normal (ADR-0026 rule 3).
        start_.workers_ = std::make_unique<detail::Workers>(
            backgroundHelpers, detail::Workers::Hooks{}, native, self, self ? 1u : 0u);
        if (auto policy = start_.workers_->startupStatus(); !policy && native)
            control_.startWarnings_.push_back(policy.error().toString());
        if (!start_.workers_->startupStatus()) native = nullptr;
        std::shared_ptr<detail::ThreadStartup> rendererStartup;
        if (native) rendererStartup = std::make_shared<detail::ThreadStartup>(1, native, false);
        // The renderer's starting epoch is taken here, not on its thread: a
        // seek or pause issued before the thread runs must still be seen.
        const TransportSnapshot t = transportSnapshot();
        const std::uint64_t first = t.epoch;
        epochStartLocal_ = pos_;
        shared_.rendered.epochStart_.store(pos_);
        streamLocal_ = 0;
        shared_.rendered.renderedStream_.store(0);
        loopR_ = t.loop;
        shared_.rendered.epochDone_.store(first, std::memory_order_release);
        shared_.shutdown.rendererQuit_ = false;
        shared_.rendered.rendererWakeAt_.store(INT64_MAX);
        const bool rendererSelf = self.has_value();
        try {
            control_.renderer_ = std::thread([this, first, rendererStartup, rendererSelf, native] {
                nameThread("audio-render");
                (void)diagctx::registerThread(diagctx::ThreadRole::AudioRender);
                rt::prefaultStack();  // ADR-0025
                if (rendererSelf) (void)start_.workers_->enterStartup(start_.workers_->helpers());
                const bool elevated = rendererStartup && rendererStartup->enter(0);
                detail::ThreadStartup::Cleanup cleanup{elevated ? native : nullptr};
                rendererLoop(first);
            });
        } catch (...) {
            if (rendererSelf) start_.workers_->cancelStartup();  // the helpers wait for it
            throw;
        }
        auto rendererPolicy = rendererStartup ? rendererStartup->finish() : okStatus();
#if defined(__APPLE__)
        if (self) selfApplied_ = workers_->finishStartup();
#endif
        control_.scheduling_.renderer = {
            native && rendererPolicy ? ThreadPolicy::Kind::High : ThreadPolicy::Kind::Normal, 0};
        if (!rendererPolicy) control_.startWarnings_.push_back(rendererPolicy.error().toString());
        // No plan exists before start() returns, so no bridged instance has
        // started processing with an older policy.
        scheduleBackground();
    }
    // Every helper has joined or refused by now (the startup barriers returned).
    if (const WorkgroupStatus group = backend.workgroup();
        group.state == "failed" || group.state == "partial")
        control_.startWarnings_.push_back("audio workgroup " + group.state + ": " + group.message +
                                          "; " + group.hint);
    control_.warnings_ = control_.startWarnings_;
    return okStatus();
}

Engine::BackgroundRequest Engine::backgroundRequest(unsigned helpers) const {
    using Kind = ThreadPolicy::Kind;
    using Background = EngineOptions::Background;
    const ThreadPolicy callback = control_.scheduling_.callback;
    BackgroundRequest request;
    ThreadPolicy& want = request.want;
    std::string& refused = request.refused;
    if (start_.options_.background == Background::Auto
            ? callback.realtime()
            : start_.options_.background != Background::Normal) {
        int priority =
            start_.options_.background != Background::Auto && start_.options_.backgroundPriority > 0
                ? start_.options_.backgroundPriority
                : kBackgroundPriority;
        if (callback.realtime()) priority = std::min(priority, callback.priority - 1);
        priority = realtimePriorityLimit(priority);
        const int cpus = static_cast<int>(allowedCpuCount());
        const int threads = static_cast<int>(helpers) + 1;
        if (priority < 1)
            refused =
                "no real-time priority is available below the callback's and within "
                "RLIMIT_RTPRIO; grant real-time scheduling (the audio or realtime "
                "group's limits) and restart the engine";
        else if (threads + 2 > cpus)
            refused = "the renderer and its " + std::to_string(threads - 1) +
                      " helpers would leave fewer than two of the " + std::to_string(cpus) +
                      " allowed CPUs to the rest of the system; lower Audio processing threads "
                      "and restart the engine";
        else
#if defined(__linux__)
            want = {Kind::Fifo, priority};
#else
            want = {Kind::High, 0};
#endif
    }
    return request;
}

void Engine::scheduleBackground() {
    using Kind = ThreadPolicy::Kind;
    if (control_.backend_->nativeThreadPolicy()) {
        control_.scheduling_.background = start_.workers_->policy();
        host::setBridgeAudioPolicy(control_.scheduling_.renderer);
        return;
    }
    const ThreadPolicy normal{Kind::Normal, 0};
    auto [want, refused] = backgroundRequest(start_.workers_->helpers());  // why none, if so
    if (want != normal) {
#if defined(__APPLE__)
        // Set by each thread on itself as it started (start()), all or none
        // across the pool, the renderer only after it.
        const Status applied = selfApplied_;
        if (!applied) refused = applied.error().message + "; " + applied.error().hint;
#else
        Status applied = start_.workers_->setPolicy(want);
        if (applied) applied = setThreadPolicy(control_.renderer_.native_handle(), want);
        if (!applied) {  // all or nothing: a slower straggler would delay every job
            (void)start_.workers_->setPolicy(normal);
            (void)setThreadPolicy(control_.renderer_.native_handle(), normal);
            refused = applied.error().message + "; " + applied.error().hint;
        }
#endif
    }
    if (!refused.empty())
        control_.startWarnings_.push_back("background audio threads run at normal priority: " +
                                          refused);
    control_.scheduling_.renderer = threadPolicy(control_.renderer_.native_handle());
    control_.scheduling_.background = start_.workers_->policy();
    host::setBridgeAudioPolicy(control_.scheduling_.renderer);
}

void Engine::sayFarewell() SUPPLE_RT {
    if (!callback_.syncRt_) return;
    callback_.syncRt_->farewell(start_.midiSource_, shared_.sync.syncOutSent_.data(),
                                shared_.sync.syncOutDropped_.data());
    shared_.sync.syncTransportRunning_.store(false, std::memory_order_relaxed);
}

void Engine::stop() {
    if (!control_.backend_) return;
    // A MIDI output's slave is playing: Stop goes out in a running cycle,
    // then has the device's latency to leave (bounded like the native
    // sender's close). The next, silenced cycle releases routed notes, so
    // each port gets its Stop before the note-offs; the final callback is
    // the fallback for a device that runs no more cycles (ADR-0073 §9).
    if (shared_.sync.syncTransportRunning_.load(std::memory_order_acquire)) {
        const auto acked = shared_.sync.syncFarewells_.load(std::memory_order_acquire);
        shared_.sync.syncFarewell_.store(true, std::memory_order_release);
        const double period = start_.config_.sampleRate > 0
                                  ? start_.config_.blockSize / start_.config_.sampleRate
                                  : 0;
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                  std::chrono::duration<double>(std::max(0.05, 4 * period)));
        while (shared_.sync.syncFarewells_.load(std::memory_order_acquire) == acked &&
               std::chrono::steady_clock::now() < deadline)
            supple::sleepFor(std::chrono::milliseconds(1));
        if (shared_.sync.syncFarewells_.load(std::memory_order_acquire) != acked &&
            start_.config_.sampleRate > 0) {
            const double leave = static_cast<double>(shared_.sync.syncOutputLatency_.load(
                                     std::memory_order_relaxed)) /
                                     start_.config_.sampleRate +
                                 0.005;
            std::this_thread::sleep_for(std::chrono::duration<double>(
                std::min(leave, detail::kMidiOutputCloseWaitSeconds)));
        }
    }
    // Silence from the next cycle on, then stop the backend: its final
    // zero-frame callback stops every plugin on the audio thread.
    shared_.shutdown.shutdownRequested_.store(true, std::memory_order_release);
    shared_.shutdown.stoppedOnAudioThread_ = false;
    if (control_.renderer_.joinable()) {  // the renderer stops every plugin as it ends
        shared_.shutdown.rendererQuit_.store(true, std::memory_order_release);
        wakeRenderer();
        notifyMain();
        control_.renderer_.join();
    }
    shared_.recording.recorder_.store(nullptr, std::memory_order_release);
    control_.backend_->stop();
    shared_.handoff.liveWorkersReady_.store(nullptr, std::memory_order_release);
    start_.liveWorkers_.reset();
    if (control_
            .recorderOwned_) {  // no callback now: retain MIDI as well as the closed audio files
        auto takes = control_.recorderOwned_->finish(readLoop());
        for (auto& take : takes) control_.stoppedTakes_.push_back(std::move(take));
    }
    control_.recorderOwned_.reset();
    // Every audio thread has joined, so nothing else touches the plugins: stop
    // any the audio thread left processing (a backend that broke its stop()
    // contract, or that ran a cycle after the request) here.
    for (host::Instance* in : processing_)
        if (in->processing()) {
            shared_.shutdown.stoppedOnAudioThread_ = false;
            in->stopProcessing();
        }
    if (!liveProcessing_.empty()) shared_.shutdown.stoppedOnAudioThread_ = false;
    for (host::Instance* in : liveProcessing_) in->stopProcessing();
    for (auto* list : {&processing_, &liveProcessing_}) {
        for (host::Instance* in : *list) in->setOwner(nullptr);
        list->clear();
    }
    // Both executors and their helpers have joined, including a backend
    // that omitted its final callback. Recover any retained module owners.
    for (const auto& plan : control_.plans_)
        for (auto* in : plan->modules)
            if (in->owner() == &processing_ || in->owner() == &liveProcessing_) in->releaseOwner();
    control_.backend_ = nullptr;
    plan_ = nullptr;
    livePlan_ = nullptr;
    callback_.classBase_ = nullptr;  // freed with plans_ below
    callback_.syncRt_ = nullptr;     // no callback runs now
    resetAuditions();                // a voice playing is dropped (ADR-0094)
    shared_.sync.syncNext_.store(nullptr);
    shared_.sync.syncAdopted_.store(nullptr);
    control_.syncRuntimes_.clear();
    shared_.handoff.handPlan_.store(nullptr);
    detail::Plan* discarded = nullptr;
    while (shared_.handoff.planHandoffs_.pop(discarded)) {
    }
    while (shared_.handoff.ratePlanRequests_.pop(discarded)) {
    }
    shared_.handoff.latestPlan_.store(nullptr);
    control_.bridgedLive_ = false;
    for (const auto& plan : control_.plans_)
        for (auto* instance : plan->instances) instance->setAudioWake(nullptr);
    control_.ratePreparedTail_ = nullptr;
    shared_.rate.rateReseekGeneration_.store(0);
    control_.rateReseekServiced_ = 0;
    control_.rateDeferred_ = false;
    // A deferred edit dropped here never played either; the engine is
    // stopped, so the app's next start loads its head anyway.
    if (control_.rateDeferredFrom_)
        control_.latest_ = *std::exchange(control_.rateDeferredFrom_, std::nullopt);
    control_.scalarPending_ = false;
    control_.scalarHeardEpoch_ = UINT64_MAX;
    control_.ratePreparationSeconds_ = 0;
    shared_.rate.rateDeferredWake_.store(false);
    shared_.rate.rateSafeStream_.store(0);
    shared_.rate.rateSafeEpoch_.store(0);
    shared_.rate.rateScheduling_.store(false);
    control_.staleCurves_.clear();  // no plan left to be stale
    shared_.played.effectivePlayrate_.store(1);
    shared_.played.rtTimeline_.store(0);
    shared_.played.timelineEpoch_.store(0);
    shared_.played.rateClockSequence_.store(0);
    for (auto& word : shared_.played.rateClockWords_) word.store(0);
    control_.plans_.clear();     // nothing runs a plan now
    control_.ringPool_.clear();  // nor holds a ring for the next edit
    start_.hardwareMidi_->releaseHistory(true);
    shared_.handoff.callbackGen_.store(0);
    start_.workers_.reset();
    start_.ring_.reset();  // no callbacks after backend_->stop()
    control_.scheduling_ = {};
    host::setBridgeAudioPolicy({ThreadPolicy::Kind::Normal, 0});
    host::setLiveBridgeAudioPolicy({ThreadPolicy::Kind::Normal, 0});
}

Status Engine::load(const model::Session& session, const std::filesystem::path& projectDir) {
    const std::shared_ptr<const model::Session> before = control_.latest_;
    auto loaded = loadNow(session, projectDir);
    if (loaded && before) captureEdit(*before, session);  // a render's as_heard
    // A deferred edit compiles in the first load() past its deferral, whoever
    // calls it. If that failed, the edit never played: latest_ goes back to
    // the session that did, so the prune, the mix and scalar shortcuts and
    // later reloads do not act on it, and the app learns it (review 37 F1).
    // A failure before the deferral is decided leaves the edit deferred.
    if (!loaded && control_.rateDeferredFrom_ && !control_.rateDeferred_) {
        control_.latest_ = *std::exchange(control_.rateDeferredFrom_, std::nullopt);
        // A refused playrate move in that session is pending again: the
        // compile that cleared it never published it (review 37c F1).
        control_.scalarPending_ = control_.rateDeferredScalarPending_;
        control_.unplayedEdit_ = loaded.error();
    }
    return loaded;
}

Status Engine::loadNow(const model::Session& session, const std::filesystem::path& projectDir) {
    if (recording()) SUPPLE_TRY(model::validateRecordingPlayrate(session));
    // Neither shortcut may release a hold whose compiled curve is stale; the
    // scalar one publishes no mix values, so it carries pending holds after.
    const bool compile = control_.midiSettingsDirty_ || releasesStaleCurve();
    if (!compile && loadContextOnly(session, projectDir)) return {};
    if (!compile && loadScalarRate(session, projectDir)) {
        applyPendingHolds();
        return {};
    }
    if (!compile && loadMixValues(session, projectDir)) return {};
    if (!compile && loadPatches(session, projectDir)) {
        applyPendingHolds();
        return {};
    }
    const auto controlEpoch = shared_.xport.epoch_.load(std::memory_order_acquire);
    const auto lead = start_.options_.anticipative
                          ? start_.aheadFrames_
                          : static_cast<std::int64_t>(start_.config_.sampleRate *
                                                      start_.options_.renderAheadMs / 1000.);
    if (!control_.rateSeekTarget_ && shared_.xport.wantPlaying_.load(std::memory_order_acquire) &&
        shared_.rate.rateSafeEpoch_.load(std::memory_order_acquire) == controlEpoch &&
        playedStream(controlEpoch) + lead <
            shared_.rate.rateSafeStream_.load(std::memory_order_acquire)) {
        if (!control_.rateDeferredFrom_) {
            control_.rateDeferredFrom_ = control_.latest_;  // what keeps playing meanwhile
            control_.rateDeferredScalarPending_ = control_.scalarPending_;
        }
        control_.latest_ = std::make_shared<const model::Session>(session);
        control_.rateDeferredDir_ = projectDir;
        control_.rateDeferred_ = true;
        shared_.rate.rateDeferredWake_.store(true);
        if (playedStream(controlEpoch) + lead >= shared_.rate.rateSafeStream_.load()) notifyMain();
        return {};
    }
    control_.rateDeferred_ = false;
    control_.scalarPending_ = false;
    shared_.rate.rateDeferredWake_.store(false);
    if (!control_.notificationReload_)
        for (const auto& fx : session.fx) plugins_.resetAutomation(fx.id);
    if (!control_.backend_)
        return Error("engine.stopped", "start the engine first", {},
                     "call engine.start with a valid backend before loading or recording");
    // Instances the compile replaces may still play in plans up to this one.
    plugins_.setGeneration(control_.publishedGen_ + 1);
    // ADR-0014: a strip that leaves the live region (monitoring off, or auto
    // and disarmed) while the transport plays stays live until it stops. The
    // renderer could take its instance only at the render horizon, while the
    // callback still plays it up to there: the track would pass through for
    // the render-ahead time, or need a fresh instance without the plugin's
    // state and editor. The callback keeps it, unmonitored, and service()
    // reloads once the transport stands still.
    std::vector<model::Id> keepLive;
    if (start_.options_.anticipative && !control_.plans_.empty() &&
        (shared_.xport.wantPlaying_.load(std::memory_order_acquire) ||
         shared_.played.reportedPlaying_.load(std::memory_order_acquire)))
        for (const detail::Node& n : control_.plans_.back()->nodes)
            if (n.live) keepLive.push_back(n.id);
    std::sort(keepLive.begin(), keepLive.end());
    auto build = [&]() -> Result<std::unique_ptr<detail::Plan>> {
        // External sync input compiles the sync plan; anticipative engines
        // run it all live (a callback-only engine already does), and the rate
        // path is on when a chase can change the rate.
        const detail::SyncOverrides overrides{control_.syncScale_, start_.options_.anticipative,
                                              control_.syncConfig_.chases()};
        auto compiled =
            detail::compile(session, plugins_, 0.0,
                            start_.options_.anticipative
                                ? std::max(start_.options_.renderBlock, start_.config_.blockSize)
                                : start_.config_.blockSize,
                            start_.config_.sampleRate,  // the device's rate, whatever the project's
                            &keepLive, control_.recordingMasters_,
                            control_.syncConfig_.listens() ? &overrides : nullptr);
        if (!compiled) return std::move(compiled).error();
        auto built = std::make_unique<detail::Plan>(std::move(*compiled));
        built->projectDir = projectDir;
        built->media = &media_;
        built->rateBackendLatency = control_.backend_->status().outputLatency;
        built->rateEnabled |= shared_.rate.rateScheduling_.load(std::memory_order_acquire);
        built->buffers = control_.bufferPool_.get();
        built->gestureHolds = true;  // ADR-0061, amended: the hand holds its lanes
        auto sources = media_.prepareSources(session, projectDir, start_.config_.sampleRate);
        if (!sources) return sources.error();
        built->preparedSources = *sources;
        SUPPLE_TRY(detail::prepare(*built, session));
        return built;
    };
    auto first = build();
    if (!first) return std::move(first).error();
    std::unique_ptr<detail::Plan> plan = std::move(*first);
    {
        // A key connected or disconnected is part of a VST3's activation (its
        // auxiliary bus) and of a CLAP plug-in's with port activation, which a
        // processing instance cannot change: it gets a fresh one (ADR-0018).
        // Other CLAP plug-ins hear the key or silence as is.
        bool keyChanged = false;
        for (const detail::Node& n : plan->nodes)
            detail::forEachStage(n, [&](const detail::Stage& st) {
                if (st.instance && st.instance->processing() && st.instance->sidechainChannels() &&
                    st.instance->followsKeyActivation() &&
                    st.instance->sidechainActive() != st.keyed) {
                    plugins_.restart(st.fx);
                    keyChanged = true;
                }
            });
        if (keyChanged) {
            auto again = build();
            if (!again) return std::move(again).error();
            plan = std::move(*again);
        }
    }
    if (start_.options_.verifyPlans) {
        // Route E stage 5: the same session compiled again gives the same
        // plan. A compile services each instance it takes, so a plug-in
        // that asked for a restart, or one the executors have since stopped,
        // can change the second (round 46 F1): then the later compile is
        // the plan, checked against another, a few times at most.
        for (int tries = 0;; ++tries) {
            const auto changes = plugins_.availabilityChanges();
            if (tries == 0 && control_.betweenCompilesForTests_)
                control_.betweenCompilesForTests_(control_.betweenCompilesContext_);
            auto again = build();
            if (!again) return std::move(again).error();
            if (plugins_.availabilityChanges() != changes && tries < 3) {
                plan = std::move(*again);
                continue;
            }
            if (control_.secondCompileForTests_) control_.secondCompileForTests_(**again);
            const auto difference =
                detail::firstDifference(detail::dumpPlan(*plan), detail::dumpPlan(**again));
            if (!difference.empty())
                return Error(
                    "engine.plan_differs",
                    "a second compile of the same session gave a different plan: " + difference, {},
                    "an engine fault, not the session's: report it with the project");
            break;
        }
        ++control_.verifiedPlans_;
    }
    // Bridged FX on live nodes run in the callback under its bridge deadline
    // (ADR-0081): no stage is passed through for being isolated.
    if (std::any_of(plan->nodes.begin(), plan->nodes.end(),
                    [](const detail::Node& n) { return n.midiIn.has_value() || n.rack; })) {
        const std::vector<std::string> ports = control_.backend_->midiPorts();  // ADR-0016
        for (detail::Node& n : plan->nodes) {
            if (n.midiIn) n.midiIn->ports = midiPortMask(ports, n.midiIn->device);
            if (n.rack)  // Notes modules playing a device (ADR-0062)
                for (detail::NotesFeed& feed : n.rack->notes) {
                    if (feed.device) feed.ports = midiPortMask(ports, *feed.device);
                    if (feed.sourceDevice)
                        feed.sourcePorts = midiPortMask(ports, *feed.sourceDevice);
                }
        }
    }
    if (plan->instances.size() > kMaxInstances)
        return Error(
            "engine.too_many_plugins",
            "more than " + std::to_string(kMaxInstances) + " plugin instances", {},
            "remove unused FX or render tracks and remove their FX to reduce the number of "
            "live plugin instances");
    if (start_.options_.anticipative) {
        const auto quantum = plan->rateEnabled ? 64u : start_.options_.renderBlock;
        // Every ring keeps room for the render-ahead time in whole chunks at
        // up to 192 kHz. At lower rates that is the slack for short chunks:
        // no chunk crosses a loop wrap, so a loop shorter than a chunk fills
        // a ring with chunks that short, and a ring sized to the lead at the
        // device's rate would fill first (round 36 F1). Frontier and record
        // rings come from retired plans when their shape fits (route E
        // stage 1), so their size costs only when one is first built.
        const auto chunks = static_cast<std::size_t>(
            std::ceil(start_.options_.renderAheadMs / 1000. * 192000. / quantum));
        recycleRings(oldestInUse());
        if (plan->anyLive) {
            plan->split = true;
            for (std::size_t i = 0; i < plan->frontier.size(); ++i)
                plan->frontierRings.push_back(takeRing(chunks + 2, quantum));
        } else if (plan->rateEnabled) {
            plan->rateOutput = std::make_unique<detail::ChunkRing>(chunks + 2, quantum, true,
                                                                   start_.deviceOutputs_);
        }
        // A recorded master the renderer runs reaches the callback through a
        // record ring (ADR-0057).
        for (detail::RecordTap& tap : plan->recordTaps)
            if (!plan->split || !plan->nodes[tap.node].live) {
                tap.ring = static_cast<int>(plan->recordRings.size());
                plan->recordRings.push_back(takeRing(chunks + 2, quantum));
            }
    }
    // What the recorder takes for each recorded master: the node the callback
    // runs, or what it pulled from the master's record ring.
    for (detail::RecordTap& tap : plan->recordTaps) {
        const detail::Stereo& from =
            tap.ring >= 0 ? tap.pulled : detail::recordSignal(plan->nodes[tap.node]);
        plan->processedInputs.push_back(
            {plan->nodes[tap.node].id, {from.l.data(), from.r.data()}, 0});
    }
    SUPPLE_TRY(detail::prepareHardwareMidi(*plan, *control_.backend_,
                                           control_.midiInputsPreferences_,
                                           control_.midiOutputsPreferences_));
    if (plan->hardwareLead) start_.hardwareMidi_->ensureHistory();
    plan->rateBackendLatency += plan->hardwareLead;
    plan->rateDeviceMargin += plan->hardwareLead;
    control_.midiSettingsDirty_ = false;
    control_.outputLatency_ = static_cast<std::uint32_t>(plan->outputLatency);
    // Audio is heard after the plan's latency and the hardware MIDI lead,
    // which every sending port's clock and MTC follow too (ADR-0073 §10).
    shared_.sync.syncOutputLatency_.store(
        plan->outputLatency + plan->hardwareLead + control_.backend_->status().outputLatency,
        std::memory_order_relaxed);
    shared_.sync.syncPlanLatency_.store(plan->outputLatency + plan->hardwareLead,
                                        std::memory_order_relaxed);
    shared_.sync.syncAudioLead_.store(plan->hardwareLead, std::memory_order_relaxed);
    control_.warnings_ = plan->warnings;
    for (const detail::OutputTap& o : plan->outputs)  // ADR-0056
        if (std::max(o.left, o.right) >= static_cast<int>(start_.deviceOutputs_))
            control_.warnings_.push_back(
                plan->nodes[o.node].id.str() + " plays to output " +
                std::to_string(std::max(o.left, o.right) + 1) + ", but the device has " +
                std::to_string(start_.deviceOutputs_) +
                " outputs: set its hw_output, or start the engine with more outputs");
    control_.warnings_.insert(control_.warnings_.end(), control_.startWarnings_.begin(),
                              control_.startWarnings_.end());
    // Metering (P5.3c): every strip of this plan gets its bank slot here, on
    // the main thread — never while an audio side reads it — and the lists the
    // executors iterate are built from the slots.
    if (shared_.outputs.meters_) {
        shared_.outputs.meters_->beginPlan();
        for (detail::Node& node : plan->nodes) {
            node.meterSlot = shared_.outputs.meters_->slotFor(node.id);
            node.meterGeneration = shared_.outputs.meters_->generationFor(node.meterSlot);
        }
        shared_.outputs.meters_->endPlan();
        detail::Plan& p = *plan;
        p.meterNodes.clear();
        p.rendererMeterNodes.clear();
        p.liveMeterNodes.clear();
        for (std::size_t i = 0; i < p.nodes.size(); ++i)
            if (p.nodes[i].meterSlot != MeterBank::kNoSlot) p.meterNodes.push_back(i);
        for (std::size_t i : p.rendererNodes)
            if (p.nodes[i].meterSlot != MeterBank::kNoSlot) p.rendererMeterNodes.push_back(i);
        for (std::size_t i : p.liveNodes)
            if (p.nodes[i].meterSlot != MeterBank::kNoSlot) p.liveMeterNodes.push_back(i);
    }
    std::optional<double> recoverySeek;
    plan->generation = ++control_.publishedGen_;
    plan->rateEpochSeekSequence =
        shared_.xport.seekSeq_.load(std::memory_order_relaxed) + (control_.rateSeekTarget_ ? 1 : 0);
    if (plan->rateEnabled) {
        {
            if ((start_.options_.anticipative ? shared_.handoff.ratePlanRequests_.free()
                                              : shared_.handoff.planHandoffs_.free()) == 0)
                return Error("playrate.busy", "the prepared-plan queue is full", {},
                             "let audio consume pending edits before retrying");
            auto prepared = prepareRatePlan(*plan);
            if (!prepared && !control_.rateSeekTarget_ &&
                (prepared.error().code == "playrate.history" ||
                 prepared.error().code == "playrate.prepare_late")) {
                // The model edit is valid. Reuse locate's off-callback priming
                // and publish its epoch only once the new source state is ready.
                recoverySeek = transport().seconds;
                control_.rateSeekTarget_ =
                    double(time::samplesAt(std::max(0., *recoverySeek), start_.config_.sampleRate));
                plan->rateEpochSeekSequence =
                    shared_.xport.seekSeq_.load(std::memory_order_relaxed) + 1;
                prepared = prepareRatePlan(*plan);
                control_.rateSeekTarget_.reset();
            }
            SUPPLE_TRY(prepared);
        }
        if (plan->rateSafeDevice != INT64_MIN) {
            shared_.rate.rateSafeStream_.store(
                plan->handAt + plan->rateSafeDevice - plan->rateHandDevice,
                std::memory_order_release);
            shared_.rate.rateSafeEpoch_.store(plan->handEpoch, std::memory_order_release);
        }
        shared_.rate.rateScheduling_.store(true, std::memory_order_release);
    }
    // The playing clips this plan lacks fade out from copies (ADR-0097).
    if (!control_.plans_.empty()) detail::addRetiring(*plan, *control_.plans_.back());
    control_.latest_ = std::make_shared<const model::Session>(session);
    control_.compiled_ = control_.latest_;
    control_.rateDeferredFrom_.reset();  // the deferred edit compiled with this one
    control_.prunePending_ = true;
    if (start_.options_.anticipative)
        for (auto* instance : plan->instances)
            instance->setAudioWake(&shared_.rendered.rendererEvent_);
    if (plan->rateEnabled) {
        // The input can alias the session snapshot replaced above.
        plan->requestedScalar = plan->masterPlayrate.rate;
        plan->scalarHistory.reserve(1024);
        for (auto& timeline : plan->timelines)
            timeline->bindScalarPublication(plan->scalarPublication.get());
        if (start_.options_.anticipative)
            shared_.handoff.ratePlanRequests_.push(plan.get());
        else
            shared_.handoff.planHandoffs_.push(plan.get());
        control_.ratePreparedTail_ = plan.get();
    }
    // Compiled from the session: no curve is stale; holds carry over (ADR-0061).
    if (!control_.writeHolds_.empty()) detail::publishMix(*plan, session, control_.writeHolds_);
    control_.holdsPending_ = false;
    control_.staleCurves_.clear();
    shared_.handoff.latestPlan_.store(plan.get(), std::memory_order_release);
    // The callback's instances: the live nodes', or all of them without the
    // renderer (ADR-0086).
    {
        const auto& callback = start_.options_.anticipative ? plan->liveInstances : plan->instances;
        control_.bridgedLive_ =
            std::any_of(callback.begin(), callback.end(),
                        [](const host::Instance* in) { return in->isolated(); });
    }
    // Launches waiting in the epoch the recovery seek ends, placed again in
    // the one it begins, from the plan it prepared (round 227).
    if (recoverySeek)
        placeForRelocation(shared_.xport.epoch_.load(std::memory_order_acquire) + 1,
                           time::samplesAt(*recoverySeek, start_.config_.sampleRate));
    if (recoverySeek)
        writeTransport([&] {
            shared_.xport.seekSample_.store(
                time::samplesAt(*recoverySeek, start_.config_.sampleRate),
                std::memory_order_relaxed);
            shared_.xport.seekSeq_.fetch_add(1, std::memory_order_relaxed);
            shared_.xport.seekEpoch_.store(shared_.xport.epoch_.load(std::memory_order_relaxed) + 1,
                                           std::memory_order_relaxed);
        });
    wakeRenderer();
    notifyMain();
    control_.plans_.push_back(std::move(plan));
    collectPlans();
    plugins_.setGeneration(control_.publishedGen_ + 1);  // later replacements: after this plan
    return okStatus();
}

template <class F>
void Engine::writeTransport(F&& change) {
    captureRelocating();  // ADR-0097 L4: a capture ends at a relocation
    const std::uint64_t seq = shared_.xport.xportSeq_.load(std::memory_order_relaxed);
    shared_.xport.xportSeq_.store(seq + 1, std::memory_order_relaxed);  // odd: being written
    std::atomic_thread_fence(std::memory_order_release);
    change();
    shared_.xport.epoch_.fetch_add(
        1, std::memory_order_release);  // anticipative: drop what is rendered
    shared_.xport.xportSeq_.store(seq + 2, std::memory_order_release);
    wakeRenderer();
    notifyMain();
}

bool Engine::seekToPlayStart() {
    const auto* prepared = shared_.handoff.latestPlan_.load(std::memory_order_acquire);
    const bool preparedSeek =
        !control_.preparedSeekStale_ && prepared && prepared->rateSeekSequence != 0 &&
        prepared->preparedRateBoundary.epoch ==
            shared_.xport.epoch_.load(std::memory_order_acquire) &&
        prepared->rateSeekSequence == shared_.xport.seekSeq_.load(std::memory_order_acquire);
    if (shared_.xport.wantPlaying_.load(std::memory_order_acquire) ||
        !shared_.rate.rateScheduling_.load(std::memory_order_acquire) || preparedSeek)
        return true;
    auto ready = prepareSeek(transport().seconds);
    if (!ready) {
        control_.warnings_.push_back(ready.error().toString());
        notifyMain();
        return false;
    }
    // The seek begins a new epoch at the play position: the launches placed
    // while stopped, for the play start, are placed there again before the
    // transport runs (else service would place them once it runs, on the
    // next boundary).
    control_.playStart_.emplace(shared_.xport.seekEpoch_.load(std::memory_order_acquire),
                                shared_.xport.seekSample_.load(std::memory_order_acquire));
    takeBackUnheard();  // what the stop left unheard is placed there too
    placeLaunchesAgain();
    control_.playStart_.reset();
    return true;
}

void Engine::play() {
    if (!seekToPlayStart()) return;
    placeCapture();  // a capture armed while stopped begins at the play position
    shared_.xport.wantPlaying_.store(true, std::memory_order_release);
    wakeRenderer();
    notifyMain();
}
void Engine::pause() {
    shared_.xport.wantPlaying_.store(false, std::memory_order_release);
    writeTransport([] {});
}
void Engine::seek(double seconds) {
    auto ready = prepareSeek(seconds);
    if (!ready) {
        control_.warnings_.push_back(ready.error().toString());
        notifyMain();
    }
}

Status Engine::prepareSeek(double seconds) {
    if (shared_.rate.rateScheduling_.load(std::memory_order_acquire) && control_.latest_) {
        // The sample the transport lands on (seekSample_ below), as an
        // offline render from these seconds starts on: a fractional frame
        // seeded the rate timeline off its replay (round 229).
        control_.rateSeekTarget_ =
            double(time::samplesAt(std::max(0., seconds), start_.config_.sampleRate));
        const auto dir =
            control_.plans_.empty() ? std::filesystem::path{} : control_.plans_.back()->projectDir;
        const auto status = load(*control_.latest_, dir);
        control_.rateSeekTarget_.reset();
        if (!status) return status;
        control_.preparedSeekStale_ = false;
    }
    // Launches waiting in the epoch the seek ends, placed again in the one
    // it begins before any executor runs that (round 227).
    placeForRelocation(shared_.xport.epoch_.load(std::memory_order_acquire) + 1,
                       time::samplesAt(std::max(0., seconds), start_.config_.sampleRate));
    writeTransport([&] {
        shared_.xport.seekSample_.store(
            time::samplesAt(std::max(0., seconds), start_.config_.sampleRate),
            std::memory_order_relaxed);
        shared_.xport.seekSeq_.fetch_add(1, std::memory_order_relaxed);
        shared_.xport.seekEpoch_.store(shared_.xport.epoch_.load(std::memory_order_relaxed) + 1,
                                       std::memory_order_relaxed);
        if (control_.rateLoopTarget_) {
            shared_.xport.loopStart_.store(control_.rateLoopTarget_->start,
                                           std::memory_order_relaxed);
            shared_.xport.loopEnd_.store(control_.rateLoopTarget_->end, std::memory_order_relaxed);
            shared_.xport.loopOn_.store(control_.rateLoopTarget_->on, std::memory_order_relaxed);
        }
    });
    return {};
}

void Engine::setLoop(double startSeconds, double endSeconds, bool on) {
    if (shared_.rate.rateScheduling_.load(std::memory_order_acquire) && control_.latest_) {
        control_.rateLoopTarget_ =
            LoopRange{time::samplesAt(std::max(0., startSeconds), start_.config_.sampleRate),
                      time::samplesAt(std::max(0., endSeconds), start_.config_.sampleRate), on};
        const auto ready = prepareSeek(transport().seconds);
        control_.rateLoopTarget_.reset();
        if (!ready) {
            control_.warnings_.push_back(ready.error().toString());
            notifyMain();
        }
        return;
    }
    markNoFrame();  // where the epoch begins is the callback's (round 227)
    writeTransport([&] {
        shared_.xport.loopStart_.store(
            time::samplesAt(std::max(0.0, startSeconds), start_.config_.sampleRate),
            std::memory_order_relaxed);
        shared_.xport.loopEnd_.store(
            time::samplesAt(std::max(0.0, endSeconds), start_.config_.sampleRate),
            std::memory_order_relaxed);
        shared_.xport.loopOn_.store(on, std::memory_order_relaxed);
    });
}

bool Engine::readTransport(TransportSnapshot& t, int tries, std::uint64_t* seqOut) const SUPPLE_RT {
    for (int i = 0; i < tries; ++i) {
        const std::uint64_t seq = shared_.xport.xportSeq_.load(std::memory_order_acquire);
        if (seq & 1) continue;
        t.epoch = shared_.xport.epoch_.load(std::memory_order_relaxed);
        t.seekSeq = shared_.xport.seekSeq_.load(std::memory_order_relaxed);
        t.seekSample = shared_.xport.seekSample_.load(std::memory_order_relaxed);
        t.loop.start = shared_.xport.loopStart_.load(std::memory_order_relaxed);
        t.loop.end = shared_.xport.loopEnd_.load(std::memory_order_relaxed);
        t.loop.on = shared_.xport.loopOn_.load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (shared_.xport.xportSeq_.load(std::memory_order_relaxed) == seq) {
            if (seqOut) *seqOut = seq;
            return true;
        }
    }
    return false;
}

Engine::TransportSnapshot Engine::transportSnapshot() const {
    TransportSnapshot t;
    while (!readTransport(t, 64)) std::this_thread::yield();
    return t;
}

std::int64_t Engine::playedPosition(std::uint64_t epoch, std::int64_t epochStart) const {
    return shared_.played.rtPosEpoch_.load(std::memory_order_acquire) == epoch
               ? shared_.played.rtPos_.load()
               : epochStart;
}

std::int64_t Engine::anticipativePosition(std::uint64_t epoch) const {
    // Until the renderer has relocated for `epoch` (review round 70 P3: a
    // pause and a launch or capture in one main-thread turn), the position
    // relocate() will take: a seek's sample when a seek opened an epoch it
    // has not relocated for, else where the epoch it last relocated for was
    // heard (a pause or a loop change resumes there). Not that epoch's start.
    const auto done = shared_.rendered.epochDone_.load(std::memory_order_acquire);
    if (done < epoch) {
        if (shared_.xport.seekEpoch_.load(std::memory_order_acquire) > done)
            return shared_.xport.seekSample_.load();
        return playedPosition(done, shared_.rendered.epochStart_.load());
    }
    return playedPosition(epoch, shared_.rendered.epochStart_.load());
}

std::int64_t Engine::callbackPosition(std::uint64_t epoch) const {
    // As anticipativePosition, for the callback's executor: until its next
    // cycle takes `epoch` (it publishes rtPosEpoch_ there, stopped or
    // playing), the seek's sample when a seek opened an epoch it has not
    // taken, else where it is (a pause or a loop change resumes there). A
    // launch or capture placed while stopped, right after a seek, then
    // begins where the transport goes, not where it was (fault E, found by
    // the launch sequence test; 31-37 of 40 in-callback on a threaded
    // device, PROBE211 J).
    const auto taken = shared_.played.rtPosEpoch_.load(std::memory_order_acquire);
    if (taken < epoch && shared_.xport.seekEpoch_.load(std::memory_order_acquire) > taken)
        return shared_.xport.seekSample_.load();
    return shared_.played.reportedPos_.load();
}

std::int64_t Engine::playedStream(std::uint64_t epoch) const {
    const auto stream = shared_.played.rtStream_.load();  // consumption/renderer-arm handshake
    return shared_.played.rtPosEpoch_.load(std::memory_order_acquire) == epoch ? stream : 0;
}

TransportState Engine::transport() const {
    TransportState t;
    t.playing = shared_.played.reportedPlaying_.load();
    t.countingIn = shared_.count.counting_.load(std::memory_order_relaxed);
    const auto epoch = shared_.xport.epoch_.load(std::memory_order_acquire);
    if (shared_.rate.rateScheduling_.load(std::memory_order_acquire) &&
        shared_.played.timelineEpoch_.load(std::memory_order_acquire) == epoch) {
        const double sample = shared_.played.rtTimeline_.load(std::memory_order_relaxed);
        t.sample = static_cast<std::int64_t>(std::llround(sample));
        t.seconds = sample / start_.config_.sampleRate;
    } else {
        t.sample =
            start_.options_.anticipative ? anticipativePosition(epoch) : callbackPosition(epoch);
        const auto* prepared = shared_.handoff.latestPlan_.load(std::memory_order_acquire);
        if (prepared && prepared->rateSeekSequence != 0 &&
            prepared->preparedRateBoundary.epoch == epoch)
            t.sample =
                static_cast<std::int64_t>(std::llround(prepared->rateControl[0].clock.timeline));
        t.seconds = double(t.sample) / start_.config_.sampleRate;
    }
    t.loop = readLoop();
    return t;
}

Engine::MeterClock Engine::meterClock() const {
    MeterClock clock;
    clock.epoch = shared_.xport.epoch_.load(std::memory_order_acquire);
    if (!shared_.xport.wantPlaying_.load(std::memory_order_acquire) ||
        shared_.count.counting_.load(std::memory_order_relaxed)) {
        // Stopped (or counting in): the renderer renders nothing ahead, and what the callback
        // plays is monitored input, heard as it is produced.
        clock.heardStream = std::numeric_limits<std::int64_t>::max();
        return clock;
    }
    const std::int64_t played = playedStream(clock.epoch);
    const std::int64_t latency =
        control_.backend_ ? static_cast<std::int64_t>(control_.backend_->status().outputLatency +
                                                      midiLeadFrames())
                          : 0;
    clock.heardStream = std::max<std::int64_t>(0, played - latency);
    return clock;
}

namespace {
std::atomic<double> gTransportWaitSeconds{0};  // 0: the default or the environment's
}  // namespace

double transportWaitSeconds() {
    if (const double set = gTransportWaitSeconds.load(std::memory_order_relaxed); set > 0)
        return set;
    static const double fromEnvironment = environmentFlagEnabled("SUPPLE_TEST_TRANSPORT_PATIENT")
                                              ? kPatientTransportSeconds
                                              : kTransportWaitSeconds;
    return fromEnvironment;
}

void setTransportWaitSeconds(double seconds) {
    gTransportWaitSeconds.store(std::isfinite(seconds) && seconds > 0 ? seconds : 0,
                                std::memory_order_relaxed);
}

namespace {
std::atomic<double> gAwaitSeconds{0};  // 0: the default or the environment's
}  // namespace

double awaitSeconds() {
    if (const double set = gAwaitSeconds.load(std::memory_order_relaxed); set > 0) return set;
    static const double fromEnvironment = environmentFlagEnabled("SUPPLE_TEST_TRANSPORT_PATIENT")
                                              ? kPatientTransportSeconds
                                              : kAwaitSeconds;
    return fromEnvironment;
}

void setAwaitSeconds(double seconds) {
    gAwaitSeconds.store(std::isfinite(seconds) && seconds > 0 ? seconds : 0,
                        std::memory_order_relaxed);
}

Status Engine::awaitTransport(double timeoutSeconds) {
    if (!control_.backend_) return okStatus();
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::duration<double>(timeoutSeconds);
    // Whether it was done by the deadline: checked once more after it, so a
    // wait that slept past it still counts what happened meanwhile.
    auto waitUntil = [&](auto done) {
        while (!done()) {
            if (std::chrono::steady_clock::now() >= deadline) return done();
            supple::sleepFor(std::chrono::microseconds(200));
        }
        return true;
    };
    bool done = true;
    if (start_.options_.anticipative) {
        const std::uint64_t e = shared_.xport.epoch_.load();
        const bool want = shared_.xport.wantPlaying_.load();
        done = waitUntil([&] {
            return shared_.rendered.epochDone_.load() >= e &&
                   shared_.played.reportedPlaying_.load() == want;
        });
    } else if (control_.backend_->ownsThread()) {
        const std::uint64_t before =
            shared_.played.cycles_.load();  // the first may have begun before
        done = waitUntil([&] { return shared_.played.cycles_.load() >= before + 2; });
    }
    if (done) return okStatus();
    return Error("engine.transport",
                 "the audio engine did not act on the transport request within " +
                     std::to_string(timeoutSeconds) +
                     " s; it stays queued and takes effect when the device runs again",
                 {},
                 "the audio device may have stalled: check engine.status (callbacks, xruns); do "
                 "not repeat the request, which is still queued, and restart the engine if the "
                 "device does not recover");
}

bool Engine::awaitPlan(double timeoutSeconds) {
    if (!start_.ring_) return true;
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::duration<double>(timeoutSeconds);
    while (shared_.handoff.stoppedGen_.load(std::memory_order_acquire) < control_.publishedGen_)
        if (std::chrono::steady_clock::now() > deadline)
            return false;
        else
            supple::sleepFor(std::chrono::microseconds(200));
    return true;
}

bool Engine::awaitRendered(std::int64_t frames, double timeoutSeconds) {
    if (!start_.ring_) return true;
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::duration<double>(timeoutSeconds);
    const std::uint64_t e = shared_.xport.epoch_.load();
    const bool want = shared_.xport.wantPlaying_.load();
    for (;;) {
        if (shared_.rendered.epochDone_.load() >= e &&
            shared_.played.reportedPlaying_.load() == want) {
            if (!want) return true;
            const std::int64_t played = playedStream(e);
            // Before the epoch is heard the callback waits for a whole render
            // block (pre-roll, ADR-0012), unless a test holds the renderer short.
            std::int64_t goal = std::min(frames, start_.aheadFrames_);
            if (played == 0)
                goal = std::max(
                    goal, std::min<std::int64_t>(start_.options_.renderBlock, start_.aheadFrames_));
            goal =
                std::min(goal, shared_.rendered.holdFrom_.load(std::memory_order_acquire) - played);
            // A renderer waiting for room has rendered all it can hold.
            // Held for its leave (round 209), unless the callback has entered
            // an epoch since the renderer decided so: that entry records the
            // end the hold waits for, and wakes it to settle and render (a
            // manual backend's test, taking the old hold for full, played its
            // pre-roll through and found the launch not yet logged: round 219
            // F3).
            // (The wake armed first, then whether a hold for a launch placed
            // again armed it: that hold sets its flag before arming, and is
            // full only while no wake has come since it decided: round 227.)
            const bool armed = shared_.rendered.rendererWakeAt_.load() != INT64_MAX;
            const bool againHeld = shared_.rendered.rendererAgainHeld_.load();
            if (shared_.rendered.renderedStream_.load(std::memory_order_acquire) - played >= goal ||
                (armed && !againHeld) ||
                (againHeld && shared_.rendered.rendererAgainHeldAt_.load() ==
                                  shared_.rendered.rendererEvent_.load()) ||
                (shared_.rendered.rendererLaunchHeld_.load(std::memory_order_acquire) &&
                 shared_.rendered.rendererHeldEntered_.load(std::memory_order_acquire) ==
                     shared_.played.heardEndsEntered_.load(std::memory_order_acquire)))
                return true;
        }
        if (std::chrono::steady_clock::now() > deadline) return false;
        // A renderer without work (every node live) waits for no consumption:
        // wake it, so it reports the stream position it keeps ahead.
        wakeRenderer();
        supple::sleepFor(std::chrono::microseconds(200));
    }
}

std::int64_t Engine::renderedAhead() const {
    if (!start_.ring_) return INT64_MAX;
    const std::uint64_t e = shared_.xport.epoch_.load();
    if (shared_.rendered.epochDone_.load() != e)
        return 0;  // relocate stores the stream before the epoch
    return std::max<std::int64_t>(
        0, shared_.rendered.renderedStream_.load(std::memory_order_acquire) - playedStream(e));
}

bool Engine::awaitRendererHeld(double timeoutSeconds) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::duration<double>(timeoutSeconds);
    while (!shared_.rendered.holdSeen_.load(std::memory_order_acquire)) {
        if (std::chrono::steady_clock::now() > deadline) return false;
        supple::sleepFor(std::chrono::microseconds(200));
    }
    return true;
}

std::uint64_t Engine::oldestInUse() const {
    const std::uint64_t rendered = shared_.handoff.stoppedGen_.load(std::memory_order_acquire);
    return start_.options_.anticipative
               ? std::min(rendered, shared_.handoff.callbackGen_.load(std::memory_order_acquire))
               : rendered;
}

void Engine::recycleRings(std::uint64_t oldest) {
    if (control_.plans_.empty()) return;
    for (const auto& p : control_.plans_) {
        // As collectPlans retires plans: no executor reaches these rings again.
        if (p->generation >= oldest || p.get() == control_.plans_.back().get()) continue;
        for (auto* rings : {&p->frontierRings, &p->recordRings})
            for (auto& ring : *rings)
                if (ring) control_.ringPool_.push_back(std::move(ring));
    }
    // Keep as many as the plans still in use hold: what edits at this pace
    // have needed at once.
    std::size_t keep = 0;
    for (const auto& p : control_.plans_)
        if (p->generation >= oldest || p.get() == control_.plans_.back().get())
            keep += p->frontierRings.size() + p->recordRings.size();
    if (control_.ringPool_.size() > keep)
        control_.ringPool_.erase(control_.ringPool_.begin(),
                                 control_.ringPool_.begin() +
                                     static_cast<std::ptrdiff_t>(control_.ringPool_.size() - keep));
}

std::unique_ptr<detail::ChunkRing> Engine::takeRing(std::size_t capacity, std::uint32_t frames) {
    for (auto it = control_.ringPool_.rbegin(); it != control_.ringPool_.rend(); ++it)
        if ((*it)->fits(capacity, frames)) {
            auto ring = std::move(*it);
            control_.ringPool_.erase(std::next(it).base());
            ring->restart();
            return ring;
        }
    return std::make_unique<detail::ChunkRing>(capacity, frames);
}

std::uint64_t Engine::collectPlans() {
    // One reading decides both the rings recycled and the plans freed.
    const std::uint64_t oldest = oldestInUse();
    recycleRings(oldest);
    // The newest plan always stays (an executor may be about to adopt it).
    const auto retired = [&](const auto& p) {
        return p->generation < oldest && p.get() != control_.plans_.back().get();
    };
    for (const auto& p : control_.plans_) {
        if (retired(p) && start_.options_.anticipative)
            for (auto* instance : p->instances) {
                const bool retained =
                    std::any_of(control_.plans_.begin(), control_.plans_.end(), [&](const auto& q) {
                        return (q->generation >= oldest ||
                                q.get() == control_.plans_.back().get()) &&
                               std::binary_search(q->instances.begin(), q->instances.end(),
                                                  instance);
                    });
                if (!retained) instance->setAudioWake(nullptr);
            }
    }
    // Their buffers serve the next compiles (as their rings, above).
    if (control_.bufferPool_) {
        for (const auto& p : control_.plans_)
            if (retired(p)) control_.bufferPool_->harvest(*p);
        control_.bufferPool_->trim();
    }
    std::erase_if(control_.plans_, retired);
    if (std::none_of(control_.plans_.begin(), control_.plans_.end(),
                     [](const auto& p) { return p->hardwareLead; }))
        (void)start_.hardwareMidi_->releaseHistory();
    return oldest;
}

std::vector<model::Id> Engine::takeDirtyStates() {
    return std::exchange(control_.dirtyStates_, {});
}

void Engine::armOutputWake(std::uint64_t epoch, std::int64_t stream) {
    shared_.outputs.outputWakeEpoch_.store(epoch, std::memory_order_relaxed);
    shared_.outputs.outputWakeAt_.store(stream, std::memory_order_relaxed);
    // Paired SC operations with the callback's stream store and serial load:
    // either it sees this arm, or our following recheck sees its consumption.
    shared_.outputs.outputWakeSerial_.fetch_add(1);
    if (stream != INT64_MAX && playedStream(epoch) >= stream) notifyMain();
}
void Engine::wakeOutputConsumed() SUPPLE_RT {
    const auto serial = shared_.outputs.outputWakeSerial_.load();
    if (serial == callback_.outputWakeSeen_) return;
    const auto epoch = shared_.outputs.outputWakeEpoch_.load(std::memory_order_relaxed);
    const auto target = shared_.outputs.outputWakeAt_.load(std::memory_order_relaxed);
    if (shared_.outputs.outputWakeSerial_.load() != serial) return;  // next cycle retries
    if (target == INT64_MAX) {
        callback_.outputWakeSeen_ = serial;
        return;
    }
    if (epoch == callback_.rtEpoch_ && shared_.played.rtStream_.load() >= target) {
        callback_.outputWakeSeen_ = serial;
        notifyMain();
    }
}

std::optional<RackLatencyInfo> Engine::rackLatencies(model::Id id, std::uint64_t version) const {
    const auto* plan = shared_.handoff.latestPlan_.load(std::memory_order_acquire);
    if (!plan || plan->sessionVersion != version) return {};
    for (const auto& node : plan->nodes)
        if (node.rack && node.rack->rack == id) {
            RackLatencyInfo result;
            result.latency = node.latChain;
            for (std::size_t i = 0; i < node.rack->outIds.size(); ++i)
                result.outputs[node.rack->outIds[i]] = node.rack->outLatencies[i];
            for (const auto& out : node.rack->notesOut) result.outputs[out.id] = out.latency;
            return result;
        }
    return {};
}

void Engine::service() {
    reclaimAuditions();  // voices the callback has moved past (ADR-0094)
    // Sync runtimes the callback has moved past (ADR-0071).
    if (const auto* adopted = shared_.sync.syncAdopted_.load(std::memory_order_acquire)) {
        const auto at = std::find_if(control_.syncRuntimes_.begin(), control_.syncRuntimes_.end(),
                                     [&](const auto& rt) { return rt.get() == adopted; });
        if (at != control_.syncRuntimes_.end())
            control_.syncRuntimes_.erase(control_.syncRuntimes_.begin(), at);
    }
    bool reload = false;
    bool scalarLate = false;
    for (const auto& p : control_.plans_)
        if (p->rateEnabled)
            for (const auto& timeline : p->timelines)
                scalarLate |= timeline->scalarLate.exchange(false, std::memory_order_acq_rel);
    if (scalarLate && control_.latest_) {
        const auto ready = prepareSeek(transport().seconds);
        if (!ready) control_.warnings_.push_back("playrate recovery: " + ready.error().toString());
    }
    if (control_.scalarPending_ && control_.latest_) {
        const auto session = control_.latest_;
        const auto dir = control_.rateDeferredDir_;
        loadScalarRate(*session, dir);
    }
    serviceLaunches();  // the clip launcher's acks and misses (ADR-0097)
    placeCapture();
    // ADR-0096: modulation events that had to wait are reported, not lost.
    if (const auto deferred = shared_.outputs.modDeferred_.load();
        deferred != control_.modDeferredWarned_) {
        control_.warnings_.push_back(
            "modulation: " + std::to_string(deferred - control_.modDeferredWarned_) +
            " events waited past their grid point for room in a block "
            "(modulation.events)");
        control_.modDeferredWarned_ = deferred;
    }
    const auto reseek = shared_.rate.rateReseekGeneration_.load(std::memory_order_acquire);
    if (reseek != 0 && reseek != control_.rateReseekServiced_) {
        control_.rateReseekServiced_ = reseek;
        const auto* requested = shared_.handoff.latestPlan_.load(std::memory_order_acquire);
        // A newer prepared locate supersedes the failed queue entry. Ordinary
        // edits remain ordered behind it, so recover with the latest model.
        if (control_.latest_ && requested &&
            (requested->generation == reseek || requested->rateSeekSequence == 0)) {
            const auto ready = prepareSeek(transport().seconds);
            if (!ready)
                control_.warnings_.push_back("playrate recovery: " + ready.error().toString());
        }
    }
    if (control_.rateDeferred_ && control_.latest_) {
        const auto e = shared_.xport.epoch_.load(std::memory_order_acquire);
        const auto lead = start_.options_.anticipative
                              ? start_.aheadFrames_
                              : static_cast<std::int64_t>(start_.config_.sampleRate *
                                                          start_.options_.renderAheadMs / 1000.);
        if (!shared_.xport.wantPlaying_.load(std::memory_order_acquire) ||
            e != shared_.rate.rateSafeEpoch_.load(std::memory_order_acquire) ||
            playedStream(e) + lead >=
                shared_.rate.rateSafeStream_.load(std::memory_order_acquire)) {
            const auto session = *control_.latest_;
            const auto dir = control_.rateDeferredDir_;
            control_.rateDeferred_ = false;
            const auto loaded = load(session, dir);
            if (!loaded)
                control_.warnings_.push_back(
                    "deferred playrate edit: " + loaded.error().toString() +
                    "; it never played: the engine plays the session before it");
        }
    }
    if (control_.latest_) {
        const auto clock = transport();
        std::set<host::Instance*> serviced;
        auto drainIdle = [&](host::Instance& instance, model::Id fx, std::uint64_t generation) {
            auto idle = instance.takeIdleOutputs();
            control_.idleOutputDrops_ += idle.dropped;
            if (idle.dropped != 0) noteDroppedFx(fx);
            for (const auto& event : idle.events) {
                if (control_.idleOutputs_.size() == 4096) {
                    ++control_.idleOutputDrops_;
                    noteDroppedFx(fx);
                    continue;
                }
                PluginOutput output;
                output.fx = fx;
                output.planGeneration = generation;
                output.epoch = shared_.xport.epoch_.load(std::memory_order_acquire);
                output.patchSequence = shared_.handoff.patchSeq_.load(std::memory_order_relaxed);
                output.timelineSample = clock.sample;
                output.event = event;
                output.idle = true;
                control_.idleOutputs_.push_back(output);
            }
        };
        for (const auto& fx : control_.latest_->fx) {
            auto* instance = plugins_.find(fx.id);
            if (!instance) continue;
            serviced.insert(instance);
            const bool active = instance->active();
            const bool restarting = plugins_.restarting(fx.id);
            const bool cleared = plugins_.automationCleared(fx.id);
            auto notes = plugins_.service(fx.id);
            if (notes.stateDirty &&
                std::find(control_.dirtyStates_.begin(), control_.dirtyStates_.end(), fx.id) ==
                    control_.dirtyStates_.end())
                control_.dirtyStates_.push_back(fx.id);
            // A restart waiting on processing takes the plug-in off the
            // executors; once restarted, its (new) latency is compensated.
            // A values rescan matters only to automation (ADR-0092): one the
            // plug-in had cleared plays again, and an envelope's values are
            // sent again over what the plug-in changed.
            const bool rescan =
                detail::rescansParamList(notes) ||
                (notes.paramsRescan && (cleared || detail::automated(*control_.latest_, fx.id)));
            reload |= rescan || !notes.paramsClear.empty() || notes.restartError.has_value() ||
                      active != instance->active() || notes.latencyChanged ||
                      restarting != plugins_.restarting(fx.id);
            drainIdle(*instance, fx.id, control_.publishedGen_);
        }
        // Replaced instances still belong to older executor plans. Keep their
        // callbacks/timers and idle sinks serviced until both executors retire them.
        for (auto it = control_.plans_.rbegin(); it != control_.plans_.rend(); ++it)
            for (const auto& node : (*it)->nodes)
                detail::forEachStage(node, [&](const detail::Stage& st) {
                    if (!st.instance || !serviced.insert(st.instance).second) return;
                    st.instance->serviceMainThread();
                    st.instance->takeNotifications();
                    drainIdle(*st.instance, st.fx, (*it)->generation);
                });
        // A failed compilation may retire an instance before it appears in a
        // plan. Its subscriptions remain live until pruning is safe.
        for (auto* instance : plugins_.instances())
            if (serviced.insert(instance).second) {
                instance->serviceMainThread();
                instance->takeNotifications();
                instance->takeIdleOutputs();
            }
    }
    // A strip kept live while playing (load()) leaves once the transport stops.
    if (!control_.plans_.empty() && control_.plans_.back()->heldLive &&
        !shared_.xport.wantPlaying_.load(std::memory_order_acquire) &&
        !shared_.played.reportedPlaying_.load(std::memory_order_acquire))
        reload = true;
    if (reload && control_.backend_ && control_.latest_) {
        const auto session = *control_.latest_;
        const auto dir =
            control_.plans_.empty() ? std::filesystem::path{} : control_.plans_.back()->projectDir;
        control_.notificationReload_ = true;
        const auto loaded = load(session, dir);
        control_.notificationReload_ = false;
        if (!loaded)
            control_.warnings_.push_back("plugin notification reload: " +
                                         loaded.error().toString());
    }
    // The pool is pruned at the generation the plans were collected at: a
    // newer reading may let an executor's adoption since then free an
    // instance that a plan kept above still names (the next service()
    // walks those plans).
    const std::uint64_t live = collectPlans();
    if (control_.afterCollectForTests_)
        control_.afterCollectForTests_(control_.afterCollectContext_);
    if (control_.prunePending_ && !control_.rateDeferred_ && control_.compiled_ &&
        live >= control_.publishedGen_) {
        // Every executor has adopted the newest plan and stopped what it
        // dropped. Pruned against that plan's own session: latest_ may name
        // one that never compiled.
        plugins_.prune(*control_.compiled_, live);
        control_.prunePending_ = false;
    }
}

PluginOutputs Engine::takePluginOutputs() {
    PluginOutputs out;
    out.events = std::move(control_.idleOutputs_);
    control_.idleOutputs_.clear();
    control_.idleOutputs_.reserve(4096);
    for (auto* queue :
         {shared_.outputs.rendererOutputs_.get(), shared_.outputs.callbackOutputs_.get()}) {
        const auto count = queue->size();
        PluginOutput event;
        for (std::size_t i = 0; i < count && queue->pop(event); ++i) out.events.push_back(event);
    }
    out.dropped = pluginOutputDrops();
    out.voiceDropped = shared_.outputs.voiceDrops_.load();
    // A slot not yet written (a drop racing this take) or a full table: all.
    const auto count = shared_.outputs.droppedFxCount_.exchange(0, std::memory_order_acq_rel);
    out.droppedAll = shared_.outputs.droppedFxAll_.exchange(false, std::memory_order_acq_rel) ||
                     count > kDroppedFx;
    for (std::uint32_t i = 0; i < std::min<std::uint32_t>(count, kDroppedFx); ++i) {
        const auto v = shared_.outputs.droppedFx_[i].exchange(0, std::memory_order_acq_rel);
        if (v == 0) {
            out.droppedAll = true;
            continue;
        }
        const model::Id id{static_cast<model::Kind>((v >> 32) - 1),
                           static_cast<std::uint32_t>(v & 0xffffffffu)};
        if (std::find(out.droppedFx.begin(), out.droppedFx.end(), id) == out.droppedFx.end())
            out.droppedFx.push_back(id);
    }
    return out;
}

void Engine::noteDroppedFx(model::Id fx) SUPPLE_RT {
    const std::uint64_t v = (static_cast<std::uint64_t>(fx.kind) + 1) << 32 | fx.n;
    const auto known =
        std::min<std::uint32_t>(shared_.outputs.droppedFxCount_.load(std::memory_order_acquire),
                                static_cast<std::uint32_t>(kDroppedFx));
    for (std::uint32_t i = 0; i < known; ++i)
        if (shared_.outputs.droppedFx_[i].load(std::memory_order_relaxed) == v) return;
    const auto slot = shared_.outputs.droppedFxCount_.fetch_add(1, std::memory_order_acq_rel);
    if (slot < kDroppedFx)
        shared_.outputs.droppedFx_[slot].store(v, std::memory_order_release);
    else
        shared_.outputs.droppedFxAll_.store(true, std::memory_order_release);
}

void Engine::publishPluginOutputs(detail::Plan& p, bool renderer, std::uint64_t epoch,
                                  std::int64_t pos, std::int64_t stream,
                                  std::uint64_t patchSequence) SUPPLE_RT {
    auto& queue = renderer ? *shared_.outputs.rendererOutputs_ : *shared_.outputs.callbackOutputs_;
    bool changed = false;
    for (auto& node : p.nodes) {
        if (start_.options_.anticipative && node.live == renderer) continue;
        // A MIDI send's notes or events past its prepared capacity (ADR-0067)
        // count with the voices an instrument could not track.
        changed |= node.midiDropped != 0;
        shared_.outputs.voiceDrops_.fetch_add(node.midiDropped, std::memory_order_relaxed);
        node.midiDropped = 0;
        detail::forEachStage(node, [&](detail::Stage& st) {
            changed |= st.voiceDropped != 0 || st.outEvents.dropped != 0;
            shared_.outputs.voiceDrops_.fetch_add(st.voiceDropped, std::memory_order_relaxed);
            st.voiceDropped = 0;
            shared_.outputs.modDeferred_.fetch_add(st.modDeferred, std::memory_order_relaxed);
            st.modDeferred = 0;
            // The FX before its count, so a drain that sees the count can name it.
            if (st.outEvents.dropped != 0) noteDroppedFx(st.fx);
            shared_.outputs.outputDrops_.fetch_add(st.outEvents.dropped, std::memory_order_release);
            for (std::size_t i = 0; i < st.outEvents.count; ++i) {
                const auto& event = st.outEvents.storage[i];
                // Voice ends and note/MIDI output stay on the audio path;
                // the main thread takes parameter outputs only.
                if (event.kind == host::OutputEvent::Kind::NoteEnd || event.midiOutput()) continue;
                changed = true;
                PluginOutput output;
                output.fx = st.fx;
                output.planGeneration = p.generation;
                output.epoch = epoch;
                output.patchSequence = patchSequence;
                output.timelineSample = time::samplesAt(p.startSeconds, p.rate) +
                                        static_cast<std::int64_t>(std::llround(p.rateSample(
                                            pos + event.time - st.inputLatency, node.live)));
                output.streamSample = stream + event.time;
                output.event = event;
                output.anticipative = renderer;
                if (!queue.push(output)) {
                    noteDroppedFx(st.fx);
                    shared_.outputs.outputDrops_.fetch_add(1, std::memory_order_release);
                }
            }
        });
    }
    if (changed) notifyMain();
}

namespace {
// An instance whose start_processing() failed: nobody retries it until a plan
// that uses it is adopted again (its stage passes audio through).
const char kRefused = 0;
}  // namespace

void Engine::adoptShare(std::vector<host::Instance*>& owned,
                        const std::vector<host::Instance*>* next, const void* self,
                        const std::vector<host::Instance*>* handed) SUPPLE_RT {
    // Stop what the new plan no longer gives this executor, keep the rest
    // (lists are sorted; capacity was reserved and checked in load()).
    std::size_t kept = 0;
    for (host::Instance* in : owned) {
        if (next && std::binary_search(next->begin(), next->end(), in)) {
            owned[kept++] = in;
        } else {
            // Leaving this executor (removed, or moving to the other one):
            // no voice may hang on, e.g. live MIDI notes when monitoring stops.
            // One `handed` over continues where this executor left it (the
            // renderer's, into the live region: it holds no device notes).
            if (!handed || !std::binary_search(handed->begin(), handed->end(), in)) in->reset();
            in->stopProcessing();
            in->setOwner(nullptr);
        }
    }
    owned.resize(kept);  // shrinking never allocates
    if (next)
        for (host::Instance* in : *next)
            if (in->owner() == &kRefused) in->setOwner(nullptr);  // retry with a new plan
    startFree(owned, next, self);
}

void Engine::startFree(std::vector<host::Instance*>& owned,
                       const std::vector<host::Instance*>* next, const void* self) SUPPLE_RT {
    if (!next) return;
    for (host::Instance* in : *next) {
        // Ours already, refused, or still owned by the other executor. The
        // other executor may find the same instance free at the same moment
        // (one handed into the live region while a newer plan, stopped or
        // after an fx.move, gives it back to the renderer): the claim is one
        // compare-exchange, so only one of them starts it.
        if (in->owner() || in->processing() || !in->claimOwner(self)) continue;
        if (!in->startProcessing()) {
            // Refused: its stage passes audio through until a plan retries
            // it. It forgets what it holds here, where this executor has just
            // tried to start it: an instance handed over unreset (the
            // renderer's held note) that the callback then restarts must not
            // resume that note when a retry succeeds, untracked, so never ended.
            in->reset();
            if (in->startUnanswered()) {
                // Not refused: a bridge that has not answered by the live
                // deadline (ADR-0081). Looked at again next cycle, without a
                // wait; one that never answers fails at the lifecycle
                // deadline, as a start off the callback (ADR-0101).
                in->setOwner(nullptr);
                continue;
            }
            in->setOwner(&kRefused);
            shared_.counters.processErrors_.fetch_add(1);
            notifyMain();
            continue;
        }
        owned.push_back(in);  // within the reserved capacity
    }
}

void Engine::resetOwned(const std::vector<host::Instance*>& owned, detail::Plan* plan) SUPPLE_RT {
    for (host::Instance* in : owned) in->reset();
    if (!plan) return;
    auto owns = [&](host::Instance* in) {
        return in &&
               (in->owner() == &owned ||
                (!in->processing() && std::find(owned.begin(), owned.end(), in) != owned.end()));
    };
    for (auto& node : plan->nodes) {
        detail::forEachStage(node, [&](detail::Stage& st) {
            if (!owns(st.instance)) return;
            st.voices.clear();
            st.pendingVoices.clear();
            st.sleeping = false;
        });
        if (node.noteTarget >= 0 &&
            owns(node.chain[static_cast<std::size_t>(node.noteTarget)].instance)) {
            node.held.fill(0);
            node.liveHeld.fill(0);
        }
        for (auto& take : node.takeChains)
            if (take.noteTarget >= 0 &&
                owns(take.chain[static_cast<std::size_t>(take.noteTarget)].instance))
                take.held.fill(0);
    }
}

void Engine::cycle(const float* const* in, float* const* out, std::uint32_t frames) SUPPLE_RT {
    struct InCycle {
        Engine& engine;
        std::uint64_t errors, misses, generation, stopped, epoch;
        bool playing;
        float* const* out;
        std::uint32_t frames;
        explicit InCycle(Engine& e, float* const* output, std::uint32_t count)
            : engine(e),
              errors(e.shared_.counters.processErrors_.load()),
              misses(e.shared_.counters.misses_.load()),
              generation(e.shared_.handoff.callbackGen_.load()),
              stopped(e.shared_.handoff.stoppedGen_.load()),
              epoch(e.shared_.played.rtPosEpoch_.load()),
              playing(e.shared_.played.reportedPlaying_.load()),
              out(output),
              frames(count) {
            e.shared_.recording.cycleSeq_.fetch_add(1);
        }
        ~InCycle() {
            auto& e = engine;
            if (e.start_.hardwareMidi_)
                e.start_.hardwareMidi_->finish(
                    out, e.start_.deviceOutputs_, frames,
                    frames == 0 ||
                        e.shared_.shutdown.shutdownRequested_.load(std::memory_order_relaxed));
            e.shared_.recording.cycleSeq_.fetch_add(1, std::memory_order_release);
            e.wakeOutputConsumed();
            if (errors != e.shared_.counters.processErrors_.load() ||
                misses != e.shared_.counters.misses_.load() ||
                generation != e.shared_.handoff.callbackGen_.load() ||
                stopped != e.shared_.handoff.stoppedGen_.load() ||
                epoch != e.shared_.played.rtPosEpoch_.load() ||
                playing != e.shared_.played.reportedPlaying_.load())
                e.notifyMain();
        }
    } inCycle(*this, out, frames);
#if defined(__linux__)
    // The thread the device calls on, so its page faults can be counted
    // (deadlineThreads()). pthread_self() only reads thread-local storage.
    if (const auto self = currentThreadHandle();
        shared_.played.callbackThread_.load(std::memory_order_relaxed) != self)
        shared_.played.callbackThread_.store(self, std::memory_order_relaxed);
#endif
    // ADR-0081: bridged calls on this thread, and on the live helpers serving
    // this cycle, wait no later than the cycle's start plus its period or
    // 2 ms, whichever is larger. A cycle with a late call ran past its period.
    // The period is fixed here, before any bridged call (the final callback
    // below stops plug-ins), so before the cycle acquires its plan: in the
    // one cycle that first adopts a plan, a callback preempted between here
    // and that acquire for longer than the rest of start() and a whole load()
    // may still read the requested rate, and that cycle's deadline is off by
    // the requested-to-granted ratio. Later cycles read the granted rate.
    struct BridgeCycle {
        Engine& engine;
        std::uint64_t late = host::bridgeLateCalls();
        host::BridgeWaits waits = host::bridgeLiveWaits();
        std::int64_t start = host::steadyNanoseconds();
        std::int64_t period;
        host::LiveBridgeDeadline deadline;
        BridgeCycle(Engine& e, std::uint32_t count)
            : engine(e),
              period(static_cast<std::int64_t>(
                  count * 1e9 / e.start_.deviceRate_.load(std::memory_order_relaxed))),
              deadline(start +
                       std::max<std::int64_t>(
                           static_cast<std::int64_t>(e.start_.options_.liveBridgeDeadlineMs * 1e6),
                           period)) {}
        ~BridgeCycle() {
            const bool lateCall = host::bridgeLateCalls() != late;
            if (lateCall) {
                engine.shared_.counters.bridgeLate_.fetch_add(1, std::memory_order_relaxed);
                engine.notifyMain();
            }
            // Why a cycle with bridged calls ran past its period (ADR-0081
            // diagnostics). The waits are summed over this cycle's threads.
            const host::BridgeWaits now = host::bridgeLiveWaits();
            if (now.calls == waits.calls) return;
            const std::int64_t took = host::steadyNanoseconds() - start;
            std::int64_t longest =
                engine.shared_.counters.longestBridgedCycle_.load(std::memory_order_relaxed);
            while (took > longest &&
                   !engine.shared_.counters.longestBridgedCycle_.compare_exchange_weak(
                       longest, took, std::memory_order_relaxed)) {
            }
            if (took <= period) return;
            // The bridge is to blame only when its waits cover the overrun:
            // a call posted after the deadline had passed is late, but the
            // time went before it.
            if (now.waitNs - waits.waitNs < took - period)
                engine.shared_.counters.overrunNotWaiting_.fetch_add(1, std::memory_order_relaxed);
            else if (lateCall)
                engine.shared_.counters.overrunLateWait_.fetch_add(1, std::memory_order_relaxed);
            else
                engine.shared_.counters.overrunSlowBridge_.fetch_add(1, std::memory_order_relaxed);
        }
    } bridgeCycle(*this, frames);
    start_.hardwareMidi_->begin(*start_.midiSource_, frames);
    if (frames == 0) {  // the backend's final callback: stop every plugin here
        detail::adoptRackModules(livePlan_ ? &livePlan_->liveModules : nullptr, nullptr,
                                 &liveProcessing_);
        if (!start_.options_.anticipative)
            detail::adoptRackModules(plan_ ? &plan_->modules : nullptr, nullptr, &processing_);
        sayFarewell();  // if no running cycle sent it
        shared_.sync.syncFarewell_.store(false, std::memory_order_relaxed);
        // Anticipative: the renderer stopped its share as it ended; the live
        // share is this thread's.
        for (host::Instance* inst : liveProcessing_) {
            inst->stopProcessing();
            inst->setOwner(nullptr);
        }
        liveProcessing_.clear();
        // In the callback's executor, whatever processing_ still holds, shut
        // down or not. Anticipative, it is the renderer's, which stopped it as
        // it ended (shutDown_), so only a renderer that never ran leaves any.
        if (!start_.options_.anticipative || !shared_.shutdown.shutDown_.load()) {
            for (host::Instance* inst : processing_) {
                inst->stopProcessing();
                inst->setOwner(nullptr);
            }
            processing_.clear();
        }
        if (!shared_.shutdown.shutDown_.load()) {
            playing_ = false;
            shared_.shutdown.stoppedOnAudioThread_ = true;
            shared_.shutdown.shutDown_.store(true);
        }
        return;
    }
    callback_.deviceMidi_ =
        start_.hardwareMidi_->input(start_.midiSource_->midiInput(),
                                    shared_.handoff.latestPlan_.load(std::memory_order_acquire));
    pushControlMidi();
    // External sync (ADR-0071): the runtime the main thread published, and
    // the transport as the previous cycle left it.
    if (auto* next = shared_.sync.syncNext_.load(std::memory_order_acquire);
        next != callback_.syncRt_) {
        sayFarewell();  // the old runtime stops its slaves before it is dropped
        callback_.syncRt_ = next;
        shared_.sync.syncAdopted_.store(next, std::memory_order_release);
    }
    if (shared_.sync.syncFarewell_.load(std::memory_order_acquire)) {  // the engine stops
        sayFarewell();
        shared_.sync.syncFarewell_.store(false, std::memory_order_relaxed);
        shared_.sync.syncFarewells_.fetch_add(1, std::memory_order_release);
    }
    const double timelineBefore = shared_.played.rtTimeline_.load(std::memory_order_relaxed);
    const auto epochBefore = shared_.played.timelineEpoch_.load(std::memory_order_acquire);
    cycleTransport(in, out, frames);
    // After the project's output, before LTC (runSync) and the hardware
    // MIDI lead's delay (~InCycle), which apply to every channel.
    mixAudition(out, frames);
    runSync(in, out, frames, timelineBefore, epochBefore, callback_.syncPlayed_);
    callback_.syncDevice_ += frames;
}

void Engine::cycleTransport(const float* const* in, float* const* out,
                            std::uint32_t frames) SUPPLE_RT {
    // The play request first, then a count-in request (playCountIn stores them
    // in the other order), so this cycle cannot play past a count it missed.
    callback_.want_ = shared_.xport.wantPlaying_.load(std::memory_order_acquire);
    if (const std::uint64_t seq = shared_.count.countSeq_.load(std::memory_order_acquire);
        seq != callback_.countSeen_) {
        callback_.countSeen_ = seq;
        callback_.countLeft_ = shared_.count.countFrames_.load(std::memory_order_relaxed);
        callback_.countBeatA_ = shared_.count.countBeat_.load(std::memory_order_relaxed);
        callback_.countBarA_ = shared_.count.countBar_.load(std::memory_order_relaxed);
        callback_.countPos_ = 0;
    }
    if (!callback_.want_) callback_.countLeft_ = 0;  // a stop cancels the count
    if (callback_.countLeft_ > 0) {
        // The count holds the transport for its part of this cycle (heard as
        // stopped, plus the clicks); the rest of the cycle plays.
        shared_.count.counting_.store(true, std::memory_order_relaxed);
        const auto k =
            static_cast<std::uint32_t>(std::min<std::int64_t>(callback_.countLeft_, frames));
        callback_.countHold_ = true;
        cycleBody(in, out, k, 0);
        callback_.countHold_ = false;
        countClicks(out, k);
        callback_.countLeft_ -= k;
        if (k < frames) {
            std::array<const float*, 64> inAt{};
            for (std::uint32_t c = 0; c < start_.deviceInputs_ && c < inAt.size(); ++c)
                inAt[c] = in && in[c] ? in[c] + k : nullptr;
            const auto outAt = advanced(out, k);
            cycleBody(in ? inAt.data() : nullptr, outAt.data(), frames - k, k);
        }
        shared_.count.counting_.store(callback_.countLeft_ > 0, std::memory_order_relaxed);
        return;
    }
    cycleBody(in, out, frames, 0);
}

// External sync (ADR-0071): after the transport's work, so the LTC output
// replaces its channel after the masters are written, and the tracker sees
// the timeline this cycle played.
void Engine::runSync(const float* const* in, float* const* out, std::uint32_t frames,
                     double timelineBefore, std::uint64_t epochBefore,
                     bool playingBefore) SUPPLE_RT {
    detail::SyncRuntime* rt = callback_.syncRt_;
    if (!rt) return;
    const double rate = start_.deviceRate_.load(std::memory_order_relaxed);
    const double after = shared_.played.rtTimeline_.load(std::memory_order_relaxed);
    const auto epochAfter = shared_.played.timelineEpoch_.load(std::memory_order_acquire);
    // The timeline is published only for a cycle that played.
    const bool playing =
        callback_.want_ && !shared_.count.counting_.load(std::memory_order_relaxed) &&
        epochAfter == callback_.rtEpoch_ && (after != timelineBefore || epochAfter != epochBefore);
    double before = timelineBefore;
    // A loop wrap inside the cycle: the timeline ran from `before` to the
    // loop's end, then from its start to `after`.
    const bool wrapped = playing && playingBefore && epochAfter == epochBefore && after < before &&
                         callback_.loopC_.active() &&
                         before <= static_cast<double>(callback_.loopC_.end) &&
                         after >= static_cast<double>(callback_.loopC_.start);
    if (!wrapped && (!playingBefore || epochAfter != epochBefore || !(after >= before)))
        before = after - static_cast<double>(frames);  // a start or seek
    detail::SyncCycle c;
    c.in = in;
    c.inputs = start_.deviceInputs_;
    c.out = out;
    c.outputs = start_.deviceOutputs_;
    c.frames = frames;
    if (start_.midiSource_) c.midi = start_.midiSource_->syncMidi();
    c.device = callback_.syncDevice_;
    c.playing = playing;
    c.timelineStart = playing ? before / rate : after / rate;
    c.timelineEnd = after / rate;
    c.wrapped = wrapped;
    c.loopActive = callback_.loopC_.active();
    c.loopStart = static_cast<double>(callback_.loopC_.start) / rate;
    c.loopEnd = static_cast<double>(callback_.loopC_.end) / rate;
    c.planLatency = shared_.sync.syncPlanLatency_.load(std::memory_order_relaxed);
    c.audioLead = shared_.sync.syncAudioLead_.load(std::memory_order_relaxed);
    c.outputLatency = shared_.sync.syncOutputLatency_.load(std::memory_order_relaxed);
    c.inputLatency = shared_.sync.syncInputLatency_.load(std::memory_order_relaxed);
    const detail::Plan* p = start_.ring_ ? livePlan_ : plan_;
    c.timeMap = p ? p->timeMap.get() : nullptr;
    c.midiOut = start_.midiSource_;
    c.outSent = shared_.sync.syncOutSent_.data();
    c.outDropped = shared_.sync.syncOutDropped_.data();
    callback_.syncPlayed_ = playing;
    if (rt->process(c)) notifyMain();
    shared_.sync.syncTransportRunning_.store(rt->transportRunning(), std::memory_order_release);
    publishSyncStatus(rt->status());
}

// The status travels as words; copying it bytewise is sound.
static_assert(std::is_trivially_copyable_v<SyncStatus>);
static_assert(std::atomic<double>::is_always_lock_free);  // deviceRate_, read by the callback

void Engine::publishSyncStatus(const SyncStatus& status) SUPPLE_RT {
    std::array<std::uint64_t, kSyncWords> words{};
    std::memcpy(words.data(), &status, sizeof status);
    const auto seq = shared_.sync.syncSeq_.load(std::memory_order_relaxed);
    shared_.sync.syncSeq_.store(seq + 1, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    for (std::size_t i = 0; i < words.size(); ++i)
        shared_.sync.syncWords_[i].store(words[i], std::memory_order_relaxed);
    shared_.sync.syncSeq_.store(seq + 2, std::memory_order_release);
}

SyncStatus Engine::syncStatus() const {
    SyncStatus status;
    if (!control_.backend_ || !shared_.sync.syncAdopted_.load(std::memory_order_acquire))
        return status;
    std::array<std::uint64_t, kSyncWords> words{};
    for (;;) {
        const auto seq = shared_.sync.syncSeq_.load(std::memory_order_acquire);
        if (seq & 1) {
            std::this_thread::yield();
            continue;
        }
        for (std::size_t i = 0; i < words.size(); ++i)
            words[i] = shared_.sync.syncWords_[i].load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (seq == shared_.sync.syncSeq_.load(std::memory_order_relaxed)) break;
    }
    if (shared_.sync.syncSeq_.load(std::memory_order_acquire) == 0) return status;
    std::memcpy(static_cast<void*>(&status), words.data(), sizeof status);
    return status;
}

Status Engine::startSync() {
    // Always a runtime, "off" included: the callback adopts in publication
    // order, so service() frees those before the adopted one.
    auto rt = detail::SyncRuntime::create(control_.syncConfig_, start_.config_.sampleRate,
                                          ++control_.syncRuntimeIds_);
    if (!rt) return std::move(rt).error();
    shared_.sync.syncNext_.store(rt->get(), std::memory_order_release);
    control_.syncRuntimes_.push_back(std::move(*rt));
    return {};
}

Status Engine::setSync(const SyncConfig& config) {
    if (config == control_.syncConfig_) return {};
    // The plan changes when listening starts or stops, or the rate path does.
    const bool planChanged = config.listens() != control_.syncConfig_.listens() ||
                             config.chases() != control_.syncConfig_.chases();
    const bool sameRuntime = config.sameRuntime(control_.syncConfig_);
    control_.syncConfig_ = config;
    if (!config.chases()) control_.syncScale_ = 1.0;
    if (!control_.backend_) return {};
    if (sameRuntime && !control_.syncRuntimes_.empty() &&
        control_.syncRuntimes_.back().get() ==
            shared_.sync.syncNext_.load(std::memory_order_acquire))
        control_.syncRuntimes_.back()->adjust(config);  // the receivers keep what they know
    else
        SUPPLE_TRY(startSync());
    if (planChanged && control_.latest_) {
        const auto dir =
            control_.plans_.empty() ? std::filesystem::path{} : control_.plans_.back()->projectDir;
        const auto session = control_.latest_;
        SUPPLE_TRY(load(*session, dir));
    }
    return {};
}

// Each callback's device control messages, once, for MIDI learn (ADR-0027).
void Engine::pushControlMidi() SUPPLE_RT {
    if (!start_.midiSource_) return;
    bool changed = false;
    for (const MidiInputEvent& e : callback_.deviceMidi_) {
        if (e.size == 0 || !isControlMidi(e.bytes[0])) continue;
        changed = true;
        ControlMidiEvent c;
        c.port = e.port;
        c.bytes[0] = e.bytes[0];
        c.bytes[1] = e.size > 1 ? e.bytes[1] : 0;
        c.bytes[2] = e.size > 2 ? e.bytes[2] : 0;
        if (!shared_.outputs.controlMidi_->push(c))
            shared_.outputs.controlDrops_.fetch_add(1, std::memory_order_relaxed);
    }
    if (changed) notifyMain();
}

void Engine::takeControlMidi(std::vector<ControlMidiEvent>& out) {
    ControlMidiEvent e;
    while (shared_.outputs.controlMidi_->pop(e)) out.push_back(e);
}

void Engine::cycleBody(const float* const* in, float* const* out, std::uint32_t frames,
                       std::uint32_t midiBase) SUPPLE_RT {
    if (start_.ring_) {  // anticipative: the renderer has done most of the work
        anticipativeCycle(in, out, frames, midiBase);
        wakeRendererConsumed();
        shared_.played.cycles_.fetch_add(1, std::memory_order_release);
        return;
    }
    if (shared_.shutdown.shutdownRequested_.load(std::memory_order_acquire)) {
        // Stopping: this executor starts no plug-in again, neither a refused
        // one's retry nor a newer plan's, which the final callback and stop()
        // would then leave processing with no owner, so that an engine
        // restarted on this pool could never claim it.
        if (!shared_.shutdown.shutDown_.load()) {
            detail::adoptRackModules(plan_ ? &plan_->modules : nullptr, nullptr, &processing_);
            for (host::Instance* inst : processing_) {
                inst->stopProcessing();
                inst->setOwner(nullptr);
            }
            processing_.clear();
            playing_ = false;
            shared_.shutdown.stoppedOnAudioThread_ = true;
            shared_.shutdown.shutDown_.store(true);
        }
        silence(out, 0, frames);
        shared_.played.reportedPlaying_.store(false);
        shared_.played.cycles_.fetch_add(1, std::memory_order_release);
        return;
    }
    TransportSnapshot xport;
    std::uint64_t xportSeq = 0;
    const bool xportNew = shared_.xport.xportSeq_.load(std::memory_order_acquire) != xportSeen_ &&
                          readTransport(xport, kAudioTransportTries, &xportSeq);
    const auto handEpoch = xportNew ? xport.epoch : callback_.rtEpoch_;
    detail::Plan* plan = plan_;
    if (shared_.rate.rateScheduling_.load(std::memory_order_acquire)) {
        for (detail::Plan* candidate = nullptr; shared_.handoff.planHandoffs_.peek(candidate);) {
            if (candidate->handEpoch < handEpoch) {
                shared_.handoff.planHandoffs_.consume();
                continue;
            }
            if (candidate->handEpoch > handEpoch) break;
            const auto stream = shared_.played.rtStream_.load(std::memory_order_relaxed);
            const bool immediate = !wantNow() || candidate->rateSeekSequence != 0;
            if (!immediate && candidate->handAt > stream) {
                if (candidate->handAt - stream < frames) {
                    const auto first = static_cast<std::uint32_t>(candidate->handAt - stream);
                    cycleBody(in, out, first, midiBase);
                    std::array<const float*, 64> input{};
                    for (std::uint32_t c = 0; c < start_.deviceInputs_ && c < input.size(); ++c)
                        input[c] = in && in[c] ? in[c] + first : nullptr;
                    const auto rest = advanced(out, first);
                    cycleBody(in ? input.data() : nullptr, rest.data(), frames - first,
                              midiBase + first);
                    return;
                }
                break;
            }
            plan = candidate;
            shared_.handoff.planHandoffs_.consume();
            // Each trajectory is prepared against the preceding queued plan;
            // never skip a ready plan and its source transition.
            break;
        }
    } else
        plan = shared_.handoff.latestPlan_.load(std::memory_order_acquire);
    if (plan != plan_) {
        if (plan_ && plan) {
            detail::carryLiveNotes(*plan_, *plan, false);
            detail::carryRateSources(*plan_, *plan, NodeClass::All);
            detail::carryMix(*plan_, *plan, NodeClass::All);
            ackReturns(*plan, NodeClass::All, Side::Callback, callback_.rtEpoch_,
                       shared_.played.rtStream_.load(std::memory_order_relaxed));
        }
        detail::adoptRackModules(plan_ ? &plan_->modules : nullptr, plan ? &plan->modules : nullptr,
                                 &processing_);
        adoptShare(processing_, plan ? &plan->instances : nullptr, &processing_);
        plan_ = plan;
        if (plan) {
            if (plan->rateEnabled) pos_ = plan->rateHandDevice;
            detail::locate(*plan, pos_, false);
            shared_.handoff.stoppedGen_.store(plan->generation, std::memory_order_release);
        }
    }
    bool restarted = false;  // this cycle reset every instance it owns
    if (xportNew && xport.seekSeq != seekSeen_) {
        seekSeen_ = xport.seekSeq;
        callback_.clickAge_ = -1;
        pos_ = xport.seekSample;
        if (plan) {
            detail::locate(*plan, pos_);
            resetOwned(processing_, plan);
            restarted = true;
        }
    } else if (xportNew && xport.epoch != callback_.rtEpoch_ && plan) {
        // A new epoch without a seek (a pause, a loop change) starts afresh
        // where it is, as the anticipative engine's executors start every
        // epoch (the renderer's relocate, liveRender) and as its replay does:
        // the racks restart their modules and the modulation its run, held
        // voices end, a live Notes feed's gate starts over (review round 215
        // F-B1: the in-callback executor once kept them across a loop change
        // while playing, and across a pause and play with no block between,
        // classes C, G and H of the launch sequence test).
        detail::locate(*plan, pos_);
        resetOwned(processing_, plan);
        restarted = true;
    }
    if (const bool want = wantNow(); want != playing_) {
        playing_ = want;
        // No hanging notes; once: a pause's new epoch has just reset them
        // (twice was a second round trip to each bridged plug-in; round
        // 217).
        if (!want && !restarted) resetOwned(processing_, plan);
        // Starting: what ran while stopped (plugins, the Console 9 noise)
        // starts over, as in the renderer; monitored strips play on.
        if (want && plan) {
            detail::locateClass(*plan, pos_, false);
            for (detail::Node& node : plan->nodes)
                if (!node.live)
                    detail::forEachStage(node, [](detail::Stage& st) {
                        if (st.instance && st.instance->processing()) st.instance->reset();
                        st.voices.clear();
                        st.pendingVoices.clear();
                        st.sleeping = false;
                    });
        }
    }
    if (xportNew) {
        xportSeen_ = xportSeq;
        callback_.loopC_ = xport.loop;
    }
    if (xportNew && xport.epoch != callback_.rtEpoch_) {
        // Where the epoch it leaves stopped being heard (ADR-0097, dated
        // 2026-11-26): everything it processed there was handed to the device.
        const std::int64_t heard =
            shared_.played.rtPosEpoch_.load(std::memory_order_relaxed) == callback_.rtEpoch_
                ? shared_.played.rtStream_.load()
                : 0;
        // Both classes (it runs every node): the slots' verdicts, written
        // before the end is published (a renderer settling by it reads
        // them), then what it applied there and was not heard goes back,
        // here at the leave (round 203 F1).
        leaveLaunchEpoch(kBothBits, plan, callback_.rtEpoch_, heard, true, xport.epoch);
        noteHeardEnd(callback_.rtEpoch_, xport.epoch, heard);
        shared_.launch.launchLeftEpoch_[Side::Callback] = callback_.rtEpoch_;
        shared_.launch.launchLeftEnd_[Side::Callback] = heard;
        if (plan) takeBackNodes(*plan, NodeClass::All, callback_.rtEpoch_, heard);
        markLeft(kBothBits, callback_.rtEpoch_, xport.epoch);
        // The callback's own meter coordinates (P5.3c). With no anticipation it
        // is both renderer and player, so what it processes is what is heard;
        // the anticipative path keeps these in pullAhead/liveRender.
        callback_.rtEpoch_ = xport.epoch;
        callback_.rateEpochStart_ = double(pos_);
        shared_.played.rtStream_.store(0, std::memory_order_relaxed);
        // Its position with it: stopped, nothing else stores it, so a play
        // start's launch clock (launchClock) read the last position played
        // before the stop, and a capture switched on before the first cycle
        // began there (fault E, seed 4); and the reported one, which
        // transport() reads once the epoch is taken (callbackPosition), so a
        // launch or capture made during this cycle does not take the position
        // before a stopped seek (round 216 F-C1).
        shared_.played.rtPos_.store(pos_, std::memory_order_relaxed);
        shared_.played.reportedPos_.store(pos_);
        shared_.played.rtPosEpoch_.store(callback_.rtEpoch_, std::memory_order_release);
        if (control_.epochTakenForTests_) control_.epochTakenForTests_(control_.epochTakenContext_);
    }
    if (plan) {
        startFree(processing_, &plan->instances, &processing_);  // any refused, retried
        // For monitored inputs (audio and MIDI).
        plan->deviceIn = in;
        plan->deviceInChannels = start_.deviceInputs_;
        plan->deviceRecording = shared_.recording.recorder_.load() != nullptr;
        plan->deviceMidi = callback_.deviceMidi_;
        plan->deviceMidiOffset = midiBase;
    }
    if (plan && !playing_ && !shared_.shutdown.shutDown_.load() && frames <= plan->block) {
        // Stopped: plugins keep running (monitored input is heard, editors
        // answer, a sampler loads what its editor picked: it does so only in
        // process()), nothing plays.
        const auto patchSequence = shared_.handoff.patchSeq_.load(std::memory_order_acquire);
        if (detail::processCallbackBlock(
                shared_.handoff.liveWorkersReady_.load(std::memory_order_acquire), *plan, pos_,
                frames, false, false, &processing_)) {
            start_.hardwareMidi_->collect(*plan, pos_, frames, midiBase, false, callback_.rtEpoch_);
            publishPluginOutputs(*plan, false, callback_.rtEpoch_, pos_,
                                 shared_.played.rtStream_.load(), patchSequence);
            writeDevice(*plan, out, 0, frames);
            // Metering (P5.3c): monitored input is heard as it is produced —
            // there is no play position ahead of it to wait for.
            if (shared_.outputs.meters_)
                pushMeters(*shared_.outputs.meters_, *plan, plan->meterNodes, callback_.rtEpoch_,
                           shared_.played.rtStream_.load(std::memory_order_relaxed), frames, false);
        } else {
            shared_.counters.processErrors_.fetch_add(1);
            silence(out, 0, frames);
        }
        shared_.played.reportedPos_.store(pos_);
        shared_.played.reportedPlaying_.store(false);
        shared_.played.cycles_.fetch_add(1, std::memory_order_release);
        return;
    }
    const bool run =
        plan && playing_ && !shared_.shutdown.shutDown_.load() && frames <= plan->block;
    bool ok = run;
    std::array<const float*, 64> inAt{};
    // The callback's meter stream (P5.3c): the frames it has played in
    // rtEpoch_. It is the only writer here, so a plain local then one store.
    std::int64_t meterStream = shared_.played.rtStream_.load(std::memory_order_relaxed);
    for (std::uint32_t done = 0; ok && done < frames;) {
        std::uint32_t k = detail::rateUntil(*plan, pos_, frames - done, callback_.loopC_,
                                            NodeClass::All);  // split at a loop wrap
        k = launchesAt(*plan, NodeClass::All, callback_.rtEpoch_, meterStream, k,
                       Side::Callback);  // and at a launch
        for (std::uint32_t c = 0; c < start_.deviceInputs_ && c < inAt.size(); ++c)
            inAt[c] = in && in[c] ? in[c] + done : nullptr;
        const float* const* ins = in ? inAt.data() : nullptr;
        plan->deviceIn = ins;  // monitored input for this part of the cycle
        plan->deviceMidiOffset = midiBase + done;
        const auto patchSequence = shared_.handoff.patchSeq_.load(std::memory_order_acquire);
        if (!detail::processCallbackBlock(
                shared_.handoff.liveWorkersReady_.load(std::memory_order_acquire), *plan, pos_, k,
                true, false, &processing_, &callback_.loopC_)) {
            ok = false;
            break;
        }
        start_.hardwareMidi_->collect(*plan, pos_, k, midiBase + done, true, callback_.rtEpoch_);
        publishPluginOutputs(*plan, false, callback_.rtEpoch_, pos_, meterStream, patchSequence);
        writeDevice(*plan, out, done, k);
        addClicks(*plan, out, done, pos_, k);
        if (detail::Recorder* r = shared_.recording.recorder_.load()) {
            const auto timeline = static_cast<std::int64_t>(std::llround(plan->rateSample(pos_)));
            r->capture(ins, start_.deviceInputs_, k, timeline, plan->processedInputs);
            r->captureMidi(plan->deviceMidi, midiBase + done, k, timeline);
            captureRoutedMidi(*r, *plan, k);
        }
        // Metering (P5.3c): no anticipation here, so the callback renders and
        // plays in step; its own stream is the position a reader aligns to.
        if (shared_.outputs.meters_)
            pushMeters(*shared_.outputs.meters_, *plan, plan->meterNodes, callback_.rtEpoch_,
                       meterStream, k, false);
        meterStream += k;
        const auto next = plan->rateEnabled ? pos_ + k : callback_.loopC_.next(pos_, pos_ + k);
        if (detail::rateWrapped(*plan, pos_, pos_ + k, callback_.loopC_, false))
            detail::wrapTo(*plan, next, NodeClass::All);
        pos_ = next;
        done += k;
    }
    if (!ok) {
        if (run) shared_.counters.processErrors_.fetch_add(1);
        silence(out, 0, frames);
    }
    if (ok && run) {
        shared_.played.rtPos_.store(pos_, std::memory_order_relaxed);
        shared_.played.rtStream_.store(meterStream);
        shared_.played.rtPosEpoch_.store(callback_.rtEpoch_, std::memory_order_release);
    }
    if (plan && ok && run) {
        shared_.played.rtTimeline_.store(plan->rateSample(pos_), std::memory_order_relaxed);
        shared_.played.effectivePlayrate_.store(
            plan->rateEnabled ? plan->timelines[0]->rate(pos_ - 1 - plan->outputLatency -
                                                         plan->rateBackendLatency)
                              : 1.,
            std::memory_order_relaxed);
        shared_.played.timelineEpoch_.store(callback_.rtEpoch_, std::memory_order_release);
        publishRateClock(*plan, pos_, meterStream, callback_.rtEpoch_, false);
    }
    shared_.played.reportedPos_.store(pos_);
    shared_.played.reportedPlaying_.store(playing_);
    shared_.played.cycles_.fetch_add(1, std::memory_order_release);
}

// --- anticipation (ADR-0012) -----------------------------------------------------------------

void Engine::silence(float* const* out, std::uint32_t offset, std::uint32_t k) const SUPPLE_RT {
    for (std::uint32_t c = 0; c < start_.deviceOutputs_; ++c) std::fill_n(out[c] + offset, k, 0.0f);
}

void Engine::writeDevice(const detail::Plan& p, float* const* out, std::uint32_t offset,
                         std::uint32_t k) const SUPPLE_RT {
    detail::writeOutputs(p, out, start_.deviceOutputs_, offset, k);
}

std::array<float*, 64> Engine::advanced(float* const* out, std::uint32_t by) const SUPPLE_RT {
    std::array<float*, 64> at{};
    for (std::uint32_t c = 0; c < start_.deviceOutputs_; ++c) at[c] = out[c] + by;
    return at;
}

Engine::Pulled Engine::pullAhead(float* const* out, std::uint32_t frames) SUPPLE_RT {
    std::int64_t first = kNothingPlayed, firstStream = 0;
    const std::uint64_t e = callback_.rtEpoch_;  // anticipativeCycle took it with its loop
    if (start_.options_.benchProbe && callback_.rtPrimed_ && wantNow() &&
        shared_.rendered.epochDone_.load(std::memory_order_acquire) == e)
        start_.options_.benchProbe->observeAhead(
            shared_.rendered.renderedStream_.load(std::memory_order_acquire) - playedStream(e));
    detail::ChunkRing& ring =
        livePlan_ && livePlan_->rateOutput ? *livePlan_->rateOutput : *start_.ring_;
    while (const detail::Chunk* c = ring.front()) {  // flushed by a seek or pause
        if (c->epoch >= e) break;
        ring.pop();
        callback_.rtOffset_ = 0;
    }
    if (livePlan_)  // a recorded master's ring flushes with it (ADR-0057)
        for (const auto& record : livePlan_->recordRings) record->dropBefore(e);
    if (!callback_.rtPrimed_ && !primeReady(e, frames)) {  // pre-roll: time holds still
        silence(out, 0, frames);
        return {kNothingPlayed, 0, 0, false};
    }
    std::uint32_t done = 0;
    while (done < frames) {
        const detail::Chunk* c = ring.front();
        if (!c || c->epoch != e) break;
        bool wrapped = c->start + callback_.rtOffset_ != first + done;
        if (done > 0 && livePlan_ && livePlan_->rateEnabled) {
            const auto& clock = *livePlan_->timelines[1];
            wrapped |= clock.cycle(clock.phase(c->start + callback_.rtOffset_)) !=
                       clock.cycle(clock.phase(first));
        }
        if (done > 0 && wrapped) {
            // Primed: the cycle's rest after the wrap is not pre-roll again
            // (review round 96, S1).
            callback_.rtPrimed_ = true;
            return {first, done, firstStream, true};
        }
        const std::uint32_t take = std::min(frames - done, c->frames - callback_.rtOffset_);
        if (first == kNothingPlayed) {
            first = c->start + callback_.rtOffset_;
            firstStream = c->stream + callback_.rtOffset_;
        }
        for (std::uint32_t ch = 0; ch < start_.deviceOutputs_; ++ch) {
            if (ch < c->width())
                std::copy_n(c->channel(ch) + callback_.rtOffset_, take, out[ch] + done);
            else
                std::fill_n(out[ch] + done, take, 0.0f);
        }
        done += take;
        callback_.rtOffset_ += take;
        const auto pos = c->start + callback_.rtOffset_;
        const auto stream = c->stream + callback_.rtOffset_;
        const double timeline =
            c->timeline.empty() ? double(pos) : c->timeline[callback_.rtOffset_];
        double rate = c->rates.empty() ? 1. : c->rates[callback_.rtOffset_ - 1];
        if (c->stream == 0) callback_.rateEpochStart_ = double(c->start);
        if (livePlan_ && livePlan_->rateEnabled) {
            detail::prepareRateWindow(*livePlan_, pos, 1, NodeClass::Live, &callback_.loopC_);
            rate = livePlan_->timelines[1]->rate(pos - 1 - livePlan_->outputLatency -
                                                 livePlan_->rateBackendLatency);
        }
        if (livePlan_) publishRateClock(*livePlan_, pos, stream, e, true);
        if (callback_.rtOffset_ == c->frames) {
            ring.pop();
            callback_.rtOffset_ = 0;
        }
        // Publish freed slots before consumption, for the renderer arm/recheck
        // handshake. The chunk may be reused as soon as pop returns.
        shared_.played.rtPos_.store(pos, std::memory_order_relaxed);
        shared_.played.rtTimeline_.store(timeline, std::memory_order_relaxed);
        shared_.played.effectivePlayrate_.store(rate, std::memory_order_relaxed);
        shared_.played.timelineEpoch_.store(e, std::memory_order_release);
        shared_.played.rtStream_.store(stream);
        shared_.played.rtPosEpoch_.store(e);
    }
    // Primed first: a cycle that played audio and then ran short is a gap,
    // also the cycle that started the epoch.
    if (done > 0) callback_.rtPrimed_ = true;
    if (done < frames) {
        silence(out, done, frames - done);
        if (callback_.rtPrimed_ && shared_.xport.wantPlaying_.load(std::memory_order_relaxed))
            shared_.counters.misses_.fetch_add(1, std::memory_order_relaxed);
    }
    return {first, done, firstStream, false};
}

bool Engine::primeReady(std::uint64_t epoch, std::uint32_t frames) const SUPPLE_RT {
    if (shared_.rendered.epochDone_.load(std::memory_order_acquire) != epoch) return false;
    const std::int64_t need =
        std::min<std::int64_t>(std::max<std::int64_t>(start_.options_.renderBlock, frames),
                               shared_.rendered.primeAhead_.load(std::memory_order_acquire));
    if (shared_.rendered.renderedStream_.load(std::memory_order_acquire) - playedStream(epoch) >=
        need)
        return true;
    // Or a ring the renderer writes is full: a loop shorter than the rings'
    // chunks fills them before a whole block is rendered (engine.md, rings),
    // and what they hold is all there is until this callback plays it. The
    // rings' state, not the renderer's wake flag, which each of its passes
    // clears before it looks again: read then, it held a start one more
    // cycle. This callback is their only consumer, so full stays full.
    const auto full = [](const detail::ChunkRing& ring) {
        return ring.write.load(std::memory_order_acquire) -
                   ring.read.load(std::memory_order_relaxed) >
               ring.mask;
    };
    const detail::Plan* p = livePlan_;
    if (p)
        for (const auto& ring : p->recordRings)
            if (full(*ring)) return true;
    if (p && p->split) {
        for (const auto& ring : p->frontierRings)
            if (full(*ring)) return true;
        return false;
    }
    return full(p && p->rateOutput ? *p->rateOutput : *start_.ring_);
}

// --- the live region (ADR-0014) -----------------------------------------------------------

namespace {
// A node that joined the running live region without a continuous handoff:
// its voices, held notes, delays, console and rack restart at `pos`, and the
// plug-ins `owner` (the callback) runs are reset.
void restartJoined(detail::Plan& plan, detail::Node& n, std::int64_t pos,
                   const void* owner) SUPPLE_RT {
    detail::forEachStage(n, [&](detail::Stage& st) {
        st.preserveDryOnLocate = false;
        if (st.instance && st.instance->owner() == owner) st.instance->reset();
        st.voices.clear();
        st.pendingVoices.clear();
        st.sleeping = false;
    });
    n.releaseHeld = false;
    n.releaseLive = false;
    n.held.fill(0);
    n.liveHeld.fill(0);
    detail::locateNode(plan, n, pos, true);
}
}  // namespace

void Engine::adoptLive(detail::Plan* next, bool continuous) SUPPLE_RT {
    if (livePlan_ && next && next->split) {
        detail::carryRateSources(*livePlan_, *next, NodeClass::Live);
        detail::carryLiveNotes(*livePlan_, *next, true);
        detail::carryMix(*livePlan_, *next, NodeClass::Live);
    }
    detail::adoptRackModules(livePlan_ ? &livePlan_->liveModules : nullptr,
                             next ? &next->liveModules : nullptr, &liveProcessing_);
    adoptShare(liveProcessing_, next ? &next->liveInstances : nullptr, &liveProcessing_);
    const bool wasLive = livePlan_ && livePlan_->split;
    detail::Plan* const previous = livePlan_;
    livePlan_ = next;
    if (!next) return;
    start_.hardwareMidi_->collect(*next, livePos_, 0, 0, wantNow(), callback_.rtEpoch_);
    if (next->split) {
        if (wasLive && liveReady_) {
            detail::locateClass(*next, livePos_, true, false);  // continue at the switch position
            // Nodes joining the live region continue only from an exact
            // handoff; otherwise what the renderer carried (or left in the
            // instance) belongs elsewhere in time: they start afresh.
            if (!continuous)
                for (detail::Node& n : next->nodes) {
                    if (!n.live) continue;
                    const bool joined = std::none_of(
                        previous->nodes.begin(), previous->nodes.end(),
                        [&](const detail::Node& old) { return old.id == n.id && old.live; });
                    if (joined) restartJoined(*next, n, livePos_, &liveProcessing_);
                }
        } else {
            liveReady_ = false;  // entering the live mode: liveRender takes the position
            // Taken over at the handoff while playing, the renderer's nodes
            // continue with the state it carried (adoptRendererSources): held
            // notes play on. Otherwise (the first plan, stopped, a seek) the
            // live nodes start afresh.
            liveEntered_ = continuous;
            if (!continuous)
                for (detail::Node& n : next->nodes)  // (not continuous: carry no dry signal)
                    if (n.live)
                        detail::forEachStage(
                            n, [](detail::Stage& st) { st.preserveDryOnLocate = false; });
        }
    }
    shared_.handoff.callbackGen_.store(next->generation, std::memory_order_release);
}

void Engine::anticipativeCycle(const float* const* in, float* const* out, std::uint32_t frames,
                               std::uint32_t midiBase) SUPPLE_RT {
    TransportSnapshot xport;
    if (shared_.xport.epoch_.load(std::memory_order_acquire) != callback_.rtEpoch_ &&
        readTransport(xport,
                      kAudioTransportTries)) {  // else: the main thread is writing, next cycle
        if (callback_.clickSeekSeen_ != xport.seekSeq) {
            callback_.clickAge_ = -1;
            callback_.clickSeekSeen_ = xport.seekSeq;
        }
        // Where the epoch it leaves stopped being heard: what it consumed of
        // it (ADR-0097, dated 2026-11-26), before it plays anything newer.
        const std::int64_t heard = playedStream(callback_.rtEpoch_);
        leaveLaunchEpoch(kLiveBit, livePlan_, callback_.rtEpoch_, heard, true,
                         xport.epoch);  // first (above)
        noteHeardEnd(callback_.rtEpoch_, xport.epoch, heard);
        shared_.launch.launchLeftEpoch_[Side::Callback] = callback_.rtEpoch_;
        shared_.launch.launchLeftEnd_[Side::Callback] = heard;
        if (livePlan_) takeBackNodes(*livePlan_, NodeClass::Live, callback_.rtEpoch_, heard);
        markLeft(kLiveBit, callback_.rtEpoch_, xport.epoch);
        callback_.rtEpoch_ = xport.epoch;
        callback_.rtOffset_ = 0;
        callback_.rtPrimed_ = false;
        liveReady_ = liveEntered_ = false;  // a new epoch: the live region starts afresh
        callback_.loopC_ = xport.loop;      // the renderer takes the loop with the epoch too
        shared_.played.rtEpochSeen_.store(callback_.rtEpoch_, std::memory_order_release);
        wakeRenderer();
        notifyMain();
    }
    const std::uint64_t e = callback_.rtEpoch_;
    const bool playing = wantNow();
    std::array<const float*, 64> inAt{};
    const std::uint32_t inputs = start_.deviceInputs_;
    for (std::uint32_t done = 0; done < frames;) {
        std::uint32_t k = frames - done;
        // Adopt every rendered trajectory at its stream boundary. Replacing
        // this queue with a latest pointer would skip an intermediate rate on
        // live sources while its frontier audio was already audible.
        for (detail::Plan* hand = nullptr; shared_.handoff.planHandoffs_.peek(hand);) {
            const bool oldEpoch = hand->handEpoch < e;
            // Unity plans have no epoch-specific prepared source state. A
            // seek/loop between renderer adoption and the first callback must
            // not discard the only graph for live monitoring. Rate plans keep
            // the strict epoch check: their converter state belongs to a seek.
            if (oldEpoch && hand->rateEnabled) {
                // Skipped, never adopted: a node it took into the live region
                // is lost there (round 178 F2, round 180 F1).
                ackSkipped(*hand);
                callback_.classBase_ = hand;
                shared_.handoff.planHandoffs_.consume();
                continue;
            }
            if (hand->handEpoch > e) break;
            const auto here =
                livePlan_ && livePlan_->split && liveReady_ ? liveStream_ : playedStream(e);
            if (oldEpoch || !playing || here >= hand->handAt) {
                // Exactly at the handoff, playing, in its epoch: the renderer's
                // carried state is the callback's here (adoptLive).
                const bool continuous =
                    !oldEpoch && playing && hand->handContinuable && here == hand->handAt;
                if (livePlan_)
                    ackClassMoves(*livePlan_, callback_.classBase_, *hand, hand->liveCarried, e,
                                  here);
                callback_.classBase_ = nullptr;
                adoptLive(hand, continuous);
                ackReturns(*hand, NodeClass::Live, Side::Callback, e,
                           here);  // the live region's own
                shared_.handoff.planHandoffs_.consume();
                wakeRenderer();
                continue;
            }
            if (hand->handAt - here < k) k = static_cast<std::uint32_t>(hand->handAt - here);
            break;
        }
        for (std::uint32_t c = 0; c < inputs; ++c) inAt[c] = in && in[c] ? in[c] + done : nullptr;
        const auto outAt = advanced(out, done);
        const float* const* ins = in ? inAt.data() : nullptr;
        if (livePlan_ && livePlan_->split) {
            k = liveRender(ins, outAt.data(), k, midiBase + done);
        } else if (callback_.countHold_) {  // counting in: the rendered audio waits
            silence(outAt.data(), 0, k);
        } else {
            // Nothing runs here, but the launch queue still hears from the
            // callback: its horizon, and that it has nothing of an applied
            // launch (else the slot would never be free again).
            if (playing && livePlan_)
                (void)launchesAt(*livePlan_, NodeClass::Live, e, playedStream(e), k,
                                 Side::Callback);
            const Pulled played = pullAhead(outAt.data(), k);
            if (played.wrapped) k = played.frames;  // the rest continues at the loop start
            if (played.first != kNothingPlayed && livePlan_)
                addClicks(*livePlan_, outAt.data(), 0, played.first, played.frames);
            if (livePlan_ && played.first != kNothingPlayed)
                pullRecordTaps(*livePlan_, e, played.stream, played.frames);
            // Only input that went with played audio is recorded; what came
            // during a dropout had no timeline position and counts as lost.
            if (detail::Recorder* r = shared_.recording.recorder_.load()) {
                if (played.first != kNothingPlayed) {
                    const auto timeline =
                        livePlan_ ? static_cast<std::int64_t>(
                                        std::llround(livePlan_->rateSample(played.first, true)))
                                  : played.first;
                    r->capture(ins, inputs, played.frames, timeline,
                               livePlan_ ? std::span<const detail::ProcessedInput>(
                                               livePlan_->processedInputs)
                                         : std::span<const detail::ProcessedInput>());
                    r->captureMidi(callback_.deviceMidi_, midiBase + done, played.frames, timeline);
                    r->lose(k - played.frames);
                } else if (playing) {
                    r->lose(k);
                }
            }
        }
        done += k;
    }
}

std::uint32_t Engine::liveRender(const float* const* in, float* const* out, std::uint32_t k,
                                 std::uint32_t offset) SUPPLE_RT {
    detail::Plan& p = *livePlan_;
    const void* self = &liveProcessing_;
    if (!liveReady_) {
        if (shared_.rendered.epochDone_.load(std::memory_order_acquire) <
            callback_.rtEpoch_) {  // not placed yet
            silence(out, 0, k);
            return k;
        }
        livePos_ = playedPosition(callback_.rtEpoch_, shared_.rendered.epochStart_.load());
        liveStream_ = playedStream(callback_.rtEpoch_);
        // The heard clock's count from the epoch's start (publishRateClock,
        // unity): set here too, as the consumed first chunk sets it, which
        // may come after this cycle's publish (F5, round 209: a capture
        // placed meanwhile began at the previous epoch's count).
        if (liveStream_ == 0) callback_.rateEpochStart_ = double(livePos_);
        // The first plan, or a new epoch, starts afresh; a plan taking over
        // from the renderer mid-epoch continues (adoptLive).
        detail::locateClass(p, livePos_, true, !liveEntered_);
        if (!liveEntered_) resetOwned(liveProcessing_, &p);
        liveReady_ = true;
        liveEntered_ = false;
    }
    detail::claimRackModules(p.liveModules, self);
    startFree(liveProcessing_, &p.liveInstances, self);  // let go by the renderer
    // The frontier: what the renderer made for this position. Before its
    // first chunk (pre-roll) time holds still; the monitored input is heard.
    bool playing = wantNow();
    if (start_.options_.benchProbe && playing && callback_.rtPrimed_ && p.feedsCallback() &&
        shared_.rendered.epochDone_.load(std::memory_order_acquire) == callback_.rtEpoch_)
        start_.options_.benchProbe->observeAhead(
            shared_.rendered.renderedStream_.load(std::memory_order_acquire) - liveStream_);
    if (playing)
        k = detail::rateUntil(p, livePos_, k, callback_.loopC_,
                              NodeClass::Live);  // stop at a loop wrap
    if (playing)
        k = launchesAt(p, NodeClass::Live, callback_.rtEpoch_, liveStream_, k,
                       Side::Callback);  // or a launch
    // Pre-roll until a whole render block of the epoch is rendered (ADR-0012).
    // Its rings let go of older epochs' chunks meanwhile: the renderer may
    // be waiting for that room.
    if (playing && p.feedsCallback() && !callback_.rtPrimed_) {
        for (const auto& ring : p.frontierRings) ring->dropBefore(callback_.rtEpoch_);
        for (const auto& ring : p.recordRings) ring->dropBefore(callback_.rtEpoch_);
        if (!primeReady(callback_.rtEpoch_, k)) playing = false;
    }
    std::uint32_t found = k;
    for (std::size_t j = 0; j < p.frontier.size(); ++j) {
        detail::Edge& e = p.edges[p.frontier[j]];
        const std::uint32_t got =
            playing ? p.frontierRings[j]->pullAt(callback_.rtEpoch_, liveStream_,
                                                 e.frontierBuf.l.data(), e.frontierBuf.r.data(), k)
                    : 0;
        if (!playing) e.frontierBuf.clear(k);
        found = std::min(found, got);
    }
    for (detail::RecordTap& tap : p.recordTaps) {  // recorded masters (ADR-0057)
        if (tap.ring < 0) continue;
        const std::uint32_t got =
            playing
                ? p.recordRings[static_cast<std::size_t>(tap.ring)]->pullAt(
                      callback_.rtEpoch_, liveStream_, tap.pulled.l.data(), tap.pulled.r.data(), k)
                : 0;
        if (!playing) tap.pulled.clear(k);
        found = std::min(found, got);
    }
    if (playing && p.feedsCallback()) {
        if (found > 0) {
            callback_.rtPrimed_ = true;
        } else if (!callback_.rtPrimed_) {
            playing = false;  // pre-roll
        }
        if (callback_.rtPrimed_ && found < k)
            shared_.counters.misses_.fetch_add(1, std::memory_order_relaxed);
    }
    p.deviceIn = in;
    p.deviceInChannels = start_.deviceInputs_;
    p.deviceRecording = shared_.recording.recorder_.load() != nullptr;
    p.deviceMidi = callback_.deviceMidi_;
    p.deviceMidiOffset = offset;
    const auto patchSequence = shared_.handoff.patchSeq_.load(std::memory_order_acquire);
    const bool ok = detail::processCallbackBlock(
        shared_.handoff.liveWorkersReady_.load(std::memory_order_acquire), p, livePos_, k, playing,
        true, self, &callback_.loopC_);
    if (!ok) {
        shared_.counters.processErrors_.fetch_add(1);
        notifyMain();
    }
    if (ok) start_.hardwareMidi_->collect(p, livePos_, k, offset, playing, callback_.rtEpoch_);
    publishPluginOutputs(p, false, callback_.rtEpoch_, livePos_, liveStream_, patchSequence);
    // Metering (P5.3c): the callback measures the live nodes it just played, at
    // the position it played them from. While the transport is stopped nothing
    // is rendered ahead, so a monitored input is heard as it is produced.
    if (ok && shared_.outputs.meters_ && (playing || !wantNow()))
        pushMeters(*shared_.outputs.meters_, p, p.liveMeterNodes, callback_.rtEpoch_, liveStream_,
                   k, false);
    if (ok)
        writeDevice(p, out, 0, k);
    else
        silence(out, 0, k);
    if (playing) addClicks(p, out, 0, livePos_, k);
    if (playing) {
        if (detail::Recorder* r = shared_.recording.recorder_.load()) {
            const auto timeline =
                static_cast<std::int64_t>(std::llround(p.rateSample(livePos_, true)));
            r->capture(in, start_.deviceInputs_, k, timeline, p.processedInputs);
            r->captureMidi(p.deviceMidi, offset, k, timeline);
            captureRoutedMidi(*r, p, k);
        }
        const auto next =
            p.rateEnabled ? livePos_ + k : callback_.loopC_.next(livePos_, livePos_ + k);
        if (detail::rateWrapped(p, livePos_, livePos_ + k, callback_.loopC_, true))
            detail::wrapTo(p, next, NodeClass::Live);
        livePos_ = next;
        liveStream_ += k;
        shared_.played.rtPos_.store(livePos_, std::memory_order_relaxed);
        shared_.played.rtTimeline_.store(p.rateSample(livePos_, true), std::memory_order_relaxed);
        shared_.played.effectivePlayrate_.store(
            p.rateEnabled
                ? p.timelines[1]->rate(livePos_ - 1 - p.outputLatency - p.rateBackendLatency)
                : 1.,
            std::memory_order_relaxed);
        shared_.played.timelineEpoch_.store(callback_.rtEpoch_, std::memory_order_release);
        publishRateClock(p, livePos_, liveStream_, callback_.rtEpoch_, true);
        shared_.played.rtStream_.store(liveStream_);
        shared_.played.rtPosEpoch_.store(callback_.rtEpoch_);
    }
    return k;
}

}  // namespace supple::engine

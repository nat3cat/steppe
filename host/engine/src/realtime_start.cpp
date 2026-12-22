// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Starting and stopping the engine: its threads, their scheduling and the
// device's timing.
#include "engine_impl.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <system_error>
#include <thread>

#include "deadline_stats.h"
#include "device_smoothing.h"
#include "hardware_midi.h"
#include "live_workers.h"
#include "meters.h"
#include "midi_output.h"
#include "plan.h"
#include "rack_runtime.h"
#include "recording.h"
#include "supple/base/sleep.h"
#include "supple/base/thread.h"
#include "supple/diagctx/table.h"
#include "sync_runtime.h"
#include "workers.h"

namespace supple::engine {

unsigned Engine::Impl::liveHelpers() const {
    return start_.liveWorkers_ ? start_.liveWorkers_->helpers() : 0;
}

std::vector<std::thread::native_handle_type> Engine::Impl::deadlineThreads() {
    std::vector<std::thread::native_handle_type> out;
    if (start_.liveWorkers_) out = start_.liveWorkers_->handles();
    const auto callback = shared_.played.callbackThread_.load(std::memory_order_relaxed);
    if (callback != std::thread::native_handle_type{}) out.insert(out.begin(), callback);
    return out;
}

Status Engine::Impl::start(Backend& backend, const BackendConfig& config) {
    if (control().backend_)
        return Error("engine.running", "the engine is already running", {},
                     "use engine.stop before changing the backend or starting another engine");
    if (config.outputs < 2 || config.blockSize == 0)
        return Error("engine.config", "the engine needs a block size and two outputs", {},
                     "provide a positive block_size and at least two output channels");
    start_.hardwareMidi_ = std::make_unique<detail::HardwareMidiRuntime>();
    shared_.counters.deadlines_->reset();  // this run's
    shared_.shutdown.shutDown_ = false;
    shared_.shutdown.shutdownRequested_ = false;
    // Before the backend starts: its callbacks push meter entries at once.
    // Kept across plan swaps; slots for a plan's strips are assigned in load().
    shared_.outputs.meters_ = std::make_shared<MeterBank>();
    if (start_.mainWake_) shared_.outputs.meters_->setMainThreadWake(*start_.mainWake_);
    callback().xport_ = transportSnapshot();
    shared_.played.callbackThread_.store({}, std::memory_order_relaxed);
    if (start_.options_.anticipative) {
        // Allocated before the backend starts: its callbacks read the ring at
        // once. Every ring (this one, and each plan's frontier, record and
        // rate rings) has room for the render-ahead time at up to 192 kHz
        // (or the requested rate), which at lower rates is the slack for the
        // short chunks of a short loop, and for the horizon of a period of
        // kPeriodRoom frames (or the requested block), so that a device whose
        // period grows while it runs needs no new ring (setHorizon).
        const auto block = static_cast<std::int64_t>(start_.options_.renderBlock);
        start_.roomFrames_ =
            std::max({static_cast<std::int64_t>(std::ceil(start_.options_.renderAheadMs / 1000.0 *
                                                          std::max(192000.0, config.sampleRate))),
                      static_cast<std::int64_t>(std::max(kPeriodRoom, config.blockSize)) + block,
                      2 * block});
        start_.deviceOutputs_ = std::min<std::uint32_t>(config.outputs, 64);
        start_.ring_ = std::make_unique<detail::ChunkRing>(ringChunks(start_.options_.renderBlock),
                                                           start_.options_.renderBlock, false,
                                                           start_.deviceOutputs_);
        const TransportSnapshot& t = callback().xport_;
        callback().rtEpoch_ = t.epoch;
        callback().loopC_ = t.loop;
        callback().rtOffset_ = 0;
        callback().rtPrimed_ = false;
        shared_.rendered.primeAhead_.store(INT64_MAX, std::memory_order_relaxed);
        ExecutorState& lx = exec(Executor::Live);
        lx.plan_ = nullptr;
        callback().classBase_ = nullptr;
        lx.ready_ = lx.entered_ = false;
        shared_.handoff.callbackGen_.store(0);
    }
    start_.deviceInputs_ =
        std::min<std::uint32_t>(config.inputs, 64);  // the callback's copy, set before it runs
    start_.deviceOutputs_ = std::min<std::uint32_t>(config.outputs, 64);
    outputAlarm_.set(0, INT64_MAX);
    // Before any callback: nothing of an earlier run sounds or waits to be
    // smoothed (its first play is never shaped), and no miss is re-priming.
    callback().smoother_->reset(start_.options_.smoothTransport);
    callback().rtReprime_ = 0;
    start_.midiSource_ = &backend;  // before any callback (backend_ is set after start returns)
    start_.deviceRate_.store(config.sampleRate, std::memory_order_relaxed);
    callback().syncDevice_ = 0;
    callback().syncRt_ = nullptr;
    for (auto& n : shared_.sync.syncOutSent_) n.store(0, std::memory_order_relaxed);
    for (auto& n : shared_.sync.syncOutDropped_) n.store(0, std::memory_order_relaxed);
    shared_.sync.syncSeq_.store(0, std::memory_order_relaxed);
#if SUPPLE_ENGINE_OWNER_CHECKS
    owners_.callbackLive.store(true, std::memory_order_relaxed);  // callbacks may run from here
#endif
    auto started = backend.start(config, [this](const float* const* in, float* const* out,
                                                std::uint32_t n) { cycle(in, out, n); });
    if (!started) {
#if SUPPLE_ENGINE_OWNER_CHECKS
        owners_.callbackLive.store(false, std::memory_order_relaxed);
#endif
        start_.ring_.reset();
        return started;
    }
    start_.config_ = backend.config();  // what the device granted (e.g. its rate)
    // Before any plan or sync runtime is published, so their release orders
    // it for every reader that loads it after acquiring one. BridgeCycle
    // loads it at the top of a cycle, before the plan: see there.
    start_.deviceRate_.store(start_.config_.sampleRate, std::memory_order_relaxed);
    start_.hardwareMidi_->prepare(start_.config_.sampleRate, start_.config_.outputs);
    control().backend_ = &backend;
    control().startWarnings_.clear();
    // The device's timing from scratch: nothing of an earlier run's latencies
    // or render-ahead survives into this one (the horizon is set here, once
    // the granted rate is known, before any plan or renderer exists).
    control().device_ = {};
    control().horizonWarning_.clear();
    shared_.sync.syncPlanLatency_.store(0, std::memory_order_relaxed);
    shared_.sync.syncAudioLead_.store(0, std::memory_order_relaxed);
    takeDevice(backend.status(), true);
    if (auto synced = startSync(); !synced)
        control().startWarnings_.push_back("sync: " + synced.error().toString());
    control().scheduling_ = {};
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
            control().startWarnings_.push_back(
                "live helper creation failed: " + std::string(error.what()) +
                "; using serial processing; lower Audio processing threads and restart the engine");
        }
        if (start_.liveWorkers_)
            if (auto configured = start_.liveWorkers_->configure(backend); !configured) {
                control().startWarnings_.push_back(configured.error().message + "; " +
                                                   configured.error().hint);
                start_.liveWorkers_.reset();
            }
    } else if (requested > 0) {
        control().startWarnings_.push_back(
            "live multiprocessing unavailable: fewer than two usable CPUs or "
            "backend scheduling information unavailable; using serial processing; "
            "check the backend and process CPU allowance, then restart the engine");
    }
    control().scheduling_.callback = backend.callbackPolicy();
    publishLiveWorkers(backend);
    // A bridged plug-in on a live node runs in the callback's class (ADR-0081).
    host::setLiveBridgeAudioPolicy(control().scheduling_.callback.kind == ThreadPolicy::Kind::None
                                       ? ThreadPolicy{ThreadPolicy::Kind::Normal, 0}
                                       : control().scheduling_.callback,
                                   start_.config_.blockSize, start_.config_.sampleRate);
    if (start_.options_.anticipative) {
        try {
            startRenderer(backend);
        } catch (const std::system_error& error) {
            stop();
            return Error(
                "engine.threads",
                "the background audio threads could not start: " + std::string(error.what()), {},
                "lower Audio processing threads or close other programs, then start "
                "the engine again");
        }
    }
    // Every helper has joined or refused by now (the startup barriers returned).
    if (const WorkgroupStatus group = backend.workgroup();
        group.state == "failed" || group.state == "partial")
        control().startWarnings_.push_back("audio workgroup " + group.state + ": " + group.message +
                                           "; " + group.hint);
    control().warnings_ = control().startWarnings_;
    return okStatus();
}

// The background pool and the renderer, the callback already running. Throws
// std::system_error when a thread cannot be created.
void Engine::Impl::startRenderer(Backend& backend) {
    const auto backgroundHelpers =
        start_.options_.workers < 0 ? detail::Workers::defaultHelpers()
                                    : static_cast<unsigned>(std::min(start_.options_.workers, 64));
    Backend* native = backend.nativeThreadPolicy() &&
                              start_.options_.background != EngineOptions::Background::Normal
                          ? &backend
                          : nullptr;
    if (native && backgroundHelpers + 3 > allowedCpuCount()) {
        native = nullptr;
        control().startWarnings_.push_back(
            "background audio threads run at normal priority: the pool "
            "must leave two usable CPUs free; lower Audio processing threads and restart");
    }
    // macOS takes a thread's QoS only from the thread itself, so without a
    // device policy the pool and the renderer set the background policy on
    // themselves as they start; elsewhere scheduleBackground() sets it.
    std::optional<ThreadPolicy> self;
#if defined(__APPLE__)
    control().selfApplied_ = okStatus();
    if (!backend.nativeThreadPolicy())
        if (const auto request = backgroundRequest(backgroundHelpers);
            request.want.kind == ThreadPolicy::Kind::High)
            self = request.want;
#endif
    // The renderer joins the pool's barrier (`extra`), so one refusal leaves
    // every background thread normal (ADR-0026 rule 3).
    start_.workers_ = std::make_unique<detail::Workers>(backgroundHelpers, detail::Workers::Hooks{},
                                                        native, self, self ? 1u : 0u);
    if (auto policy = start_.workers_->startupStatus(); !policy && native)
        control().startWarnings_.push_back(policy.error().toString());
    if (!start_.workers_->startupStatus()) native = nullptr;
    std::shared_ptr<detail::ThreadStartup> rendererStartup;
    if (native) rendererStartup = std::make_shared<detail::ThreadStartup>(1, native, false);
    // The renderer's starting epoch is taken here, not on its thread: a
    // seek or pause issued before the thread runs must still be seen.
    const TransportSnapshot t = transportSnapshot();
    const std::uint64_t first = t.epoch;
    ExecutorState& rx = exec(Executor::Renderer);
    rx.epochStart_ = rx.pos_;
    shared_.rendered.epochStart_.store(rx.pos_);
    rx.stream_ = 0;
    shared_.rendered.renderedStream_.store(0);
    rx.loop_ = t.loop;
    shared_.rendered.epochDone_.store(first, std::memory_order_release);
    shared_.shutdown.rendererQuit_ = false;
    shared_.rendered.rendererWakeAt_.store(INT64_MAX);
    const bool rendererSelf = self.has_value();
    try {
        control().renderer_ = std::thread([this, first, rendererStartup, rendererSelf, native] {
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
#if SUPPLE_ENGINE_OWNER_CHECKS
    owners_.renderer.store(control().renderer_.get_id(), std::memory_order_relaxed);
#endif
    auto rendererPolicy = rendererStartup ? rendererStartup->finish() : okStatus();
#if defined(__APPLE__)
    if (self) control().selfApplied_ = start_.workers_->finishStartup();
#endif
    control().scheduling_.renderer = {
        native && rendererPolicy ? ThreadPolicy::Kind::High : ThreadPolicy::Kind::Normal, 0};
    if (!rendererPolicy) control().startWarnings_.push_back(rendererPolicy.error().toString());
    // No plan exists before start() returns, so no bridged instance has
    // started processing with an older policy.
    scheduleBackground();
}

void Engine::Impl::publishLiveWorkers(Backend& backend) {
    auto& pool = start_.liveWorkers_;
    auto& scheduling = control().scheduling_;
    const bool automatic = start_.options_.workers < 0;
    if (start_.options_.hybridScheduling && backend.ownsThread()) {
        std::vector<LiveThreads::Handle> live;
        if (pool) live = pool->handles();
        const auto callback = shared_.played.callbackThread_.load(std::memory_order_relaxed);
        if (auto placed = backend.placeLiveThreads({callback, live, automatic})) {
            scheduling.placement = *placed;
        } else {
            // A partial change could leave equal-priority spinners competing
            // for one CPU. No callback has seen these helpers yet.
            control().startWarnings_.push_back(placed.error().toString());
            pool.reset();
        }
    }
    if (pool) {
        scheduling.live = pool->policy();
        if (automatic) pool->enableAuto(scheduling.placement);
    }
    // Callbacks already exist, but cannot see a partially configured pool.
    shared_.handoff.liveWorkersReady_.store(pool.get(), std::memory_order_release);
}

Engine::Impl::BackgroundRequest Engine::Impl::backgroundRequest(unsigned helpers) const {
    using Kind = ThreadPolicy::Kind;
    using Background = EngineOptions::Background;
    const ThreadPolicy callback = control().scheduling_.callback;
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

void Engine::Impl::scheduleBackground() {
    using Kind = ThreadPolicy::Kind;
    if (control().backend_->nativeThreadPolicy()) {
        control().scheduling_.background = start_.workers_->policy();
        host::setBridgeAudioPolicy(control().scheduling_.renderer);
        return;
    }
    const ThreadPolicy normal{Kind::Normal, 0};
    auto [want, refused] = backgroundRequest(start_.workers_->helpers());  // why none, if so
    if (want != normal) {
#if defined(__APPLE__)
        // Set by each thread on itself as it started (start()), all or none
        // across the pool, the renderer only after it.
        const Status applied = control().selfApplied_;
        if (!applied) refused = applied.error().message + "; " + applied.error().hint;
#else
        Status applied = start_.workers_->setPolicy(want);
        if (applied) applied = setThreadPolicy(control().renderer_.native_handle(), want);
        if (!applied) {  // all or nothing: a slower straggler would delay every job
            (void)start_.workers_->setPolicy(normal);
            (void)setThreadPolicy(control().renderer_.native_handle(), normal);
            refused = applied.error().message + "; " + applied.error().hint;
        }
#endif
    }
    if (!refused.empty())
        control().startWarnings_.push_back("background audio threads run at normal priority: " +
                                           refused);
    control().scheduling_.renderer = threadPolicy(control().renderer_.native_handle());
    control().scheduling_.background = start_.workers_->policy();
    host::setBridgeAudioPolicy(control().scheduling_.renderer);
}

void Engine::Impl::stop() {
    if (!control().backend_) return;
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
    if (control().renderer_.joinable()) {  // the renderer stops every plugin as it ends
        shared_.shutdown.rendererQuit_.store(true, std::memory_order_release);
        wakeRenderer();
        notifyMain();
        control().renderer_.join();
#if SUPPLE_ENGINE_OWNER_CHECKS
        owners_.renderer.store(std::thread::id{}, std::memory_order_relaxed);
#endif
    }
    shared_.recording.recorder_.store(nullptr, std::memory_order_release);
    control().backend_->stop();
#if SUPPLE_ENGINE_OWNER_CHECKS
    owners_.callbackLive.store(false, std::memory_order_relaxed);  // no callback runs now
#endif
    shared_.handoff.liveWorkersReady_.store(nullptr, std::memory_order_release);
    start_.liveWorkers_.reset();
    if (control_
            .recorderOwned_) {  // no callback now: retain MIDI as well as the closed audio files
        auto takes = control().recorderOwned_->finish(readLoop());
        for (auto& take : takes) control().stoppedTakes_.push_back(std::move(take));
    }
    control().recorderOwned_.reset();
    // Every audio thread has joined, so nothing else touches the plugins: stop
    // any the audio thread left processing (a backend that broke its stop()
    // contract, or that ran a cycle after the request) here.
    // (The executor running every node or the rendered ones: in-callback, the
    // callback's; anticipative, the renderer's. The other is empty.)
    // Sample the acknowledgement after both joins. A callback can service the
    // request immediately, before the control thread even enters stop().
    bool audioStopped = shared_.shutdown.shutDown_.load();
    for (const Executor whole : {Executor::Callback, Executor::Renderer})
        for (host::Instance* in : exec(whole).processing_)
            if (in->processing()) {
                audioStopped = false;
                in->stopProcessing();
            }
    ExecutorState& lx = exec(Executor::Live);
    if (!lx.processing_.empty()) audioStopped = false;
    for (host::Instance* in : lx.processing_) in->stopProcessing();
    shared_.shutdown.stoppedOnAudioThread_ = audioStopped;
    for (ExecutorState& x : exec_) {
        for (host::Instance* in : x.processing_) in->setOwner(nullptr);
        x.processing_.clear();
    }
    // Every executor and its helpers have joined, including a backend that
    // omitted its final callback. Recover any retained module owners.
    for (const auto& plan : control().plans_)
        for (auto* in : plan->modules)
            if (std::any_of(exec_.begin(), exec_.end(),
                            [&](const ExecutorState& x) { return in->owner() == &x.processing_; }))
                in->releaseOwner();
    control().backend_ = nullptr;
    for (ExecutorState& x : exec_) x.plan_ = nullptr;
    callback().classBase_ = nullptr;  // freed with plans_ below
    callback().syncRt_ = nullptr;     // no callback runs now
    audition_.clear();
    shared_.sync.syncNext_.store(nullptr);
    shared_.sync.syncAdopted_.store(nullptr);
    control().syncRuntimes_.clear();
    shared_.handoff.handPlan_.store(nullptr);
    detail::Plan* discarded = nullptr;
    while (shared_.handoff.planHandoffs_.pop(discarded)) {
    }
    while (shared_.handoff.ratePlanRequests_.pop(discarded)) {
    }
    shared_.handoff.latestPlan_.store(nullptr);
    control().bridgedLive_ = false;
    for (const auto& plan : control().plans_)
        for (auto* instance : plan->instances) instance->setAudioWake(nullptr);
    control().ratePreparedTail_ = nullptr;
    shared_.rate.rateReseekGeneration_.store(0);
    control().rateReseekServiced_ = 0;
    control().rateDeferred_ = false;
    control().reloadOwed_ = false;
    // A deferred edit dropped here never played either; the engine is
    // stopped, so the app's next start loads its head anyway.
    if (control().rateDeferredFrom_)
        control().latest_ = *std::exchange(control().rateDeferredFrom_, std::nullopt);
    control().scalarPending_ = false;
    control().scalarHeardEpoch_ = UINT64_MAX;
    control().ratePreparationSeconds_ = 0;
    shared_.rate.rateDeferredWake_.store(false);
    shared_.rate.rateSafeStream_.store(0);
    shared_.rate.rateSafeEpoch_.store(0);
    shared_.rate.rateScheduling_.store(false);
    control().staleCurves_.clear();  // no plan left to be stale
    shared_.played.effectivePlayrate_.store(1);
    shared_.played.rtTimeline_.store(0);
    shared_.played.timelineEpoch_.store(0);
    shared_.played.rateClockSequence_.store(0);
    for (auto& word : shared_.played.rateClockWords_) word.store(0);
    control().plans_.clear();     // nothing runs a plan now
    control().ringPool_.clear();  // nor holds a ring for the next edit
    start_.hardwareMidi_->releaseHistory(true);
    shared_.handoff.callbackGen_.store(0);
    start_.workers_.reset();
    start_.ring_.reset();  // no callbacks after backend_->stop()
    control().scheduling_ = {};
    host::setBridgeAudioPolicy({ThreadPolicy::Kind::Normal, 0});
    host::setLiveBridgeAudioPolicy({ThreadPolicy::Kind::Normal, 0});
}

// --- device timing (main thread) -----------------------------------------------------------

void Engine::Impl::takeDevice(const BackendStatus& device, bool starting) {
    if (start_.ring_ && (starting || device.period != control().device_.period))
        setHorizon(device.period);
    if (starting || device.outputLatency != control().device_.outputLatency)
        control().deviceCompiledFor_ = -1;
    control().device_ = {device.period, device.outputLatency, device.inputLatency};
    // Read by the callback each cycle: external sync and LTC (ADR-0071,
    // ADR-0073) place what they hear and send by these at once.
    shared_.sync.syncInputLatency_.store(device.inputLatency, std::memory_order_relaxed);
    shared_.sync.syncOutputLatency_.store(
        shared_.sync.syncPlanLatency_.load(std::memory_order_relaxed) + device.outputLatency,
        std::memory_order_relaxed);
}

bool Engine::Impl::deviceLatencyMoved() {
    // A plan that placed audio or MIDI by the device's output latency (the
    // playrate heard at the device, hardware MIDI's lead) carries it; one
    // compiled with another latency is compiled again, once a latency.
    if (control().plans_.empty()) return false;
    const detail::Plan& p = *control().plans_.back();
    const std::int64_t now = control().device_.outputLatency;
    const bool placed =
        p.rateEnabled || std::any_of(p.hardwareLeadBase.begin(), p.hardwareLeadBase.end(),
                                     [](const auto& base) { return base.has_value(); });
    if (!placed || p.rateBackendLatency - p.hardwareLead == now ||
        control().deviceCompiledFor_ == now)
        return false;
    control().deviceCompiledFor_ = now;
    return true;
}

std::int64_t Engine::Impl::horizonFor(std::uint32_t period) const {
    const auto block = static_cast<std::int64_t>(start_.options_.renderBlock);
    // A backend may run a period's blocks back to back (JACK splits a period
    // larger than the engine's block into callbacks that come at once): the
    // period must be rendered as it begins, and the block in progress.
    const auto burst = static_cast<std::int64_t>(std::max(period, start_.config_.blockSize));
    return std::max({2 * block, burst + block,
                     static_cast<std::int64_t>(start_.options_.renderAheadMs / 1000.0 *
                                               start_.config_.sampleRate)});
}

std::size_t Engine::Impl::ringChunks(std::uint32_t quantum) const {
    // Two more than the room: the chunk the callback is part way through,
    // and the one the renderer may start while just short of the horizon.
    return static_cast<std::size_t>((start_.roomFrames_ + quantum - 1) / quantum) + 2;
}

void Engine::Impl::setHorizon(std::uint32_t period) {
    const std::int64_t want = horizonFor(period);
    const std::int64_t ahead = std::min(want, start_.roomFrames_);
    const std::int64_t before = shared_.rendered.primeAhead_.load(std::memory_order_relaxed);
    start_.aheadFrames_ = ahead;
    shared_.rendered.primePeriod_.store(period, std::memory_order_relaxed);
    shared_.rendered.primeAhead_.store(ahead, std::memory_order_release);
    // A renderer waiting for room it now has (its wake event moves after the
    // store, so a pass that read the old horizon looks again).
    if (ahead > before && before != INT64_MAX) wakeRenderer();
    // A period the rings cannot cover (larger than kPeriodRoom and the
    // requested block): the renderer keeps to what they hold, so the device
    // may miss audio; a restart sizes the rings for it. Nothing is
    // reallocated under the running callback, and recording goes on.
    std::string warning;
    if (want > ahead)
        warning = "render-ahead: " + std::to_string(want) + " frames are needed ahead (a " +
                  std::to_string(period) + "-frame device period at " +
                  std::to_string(static_cast<long>(start_.config_.sampleRate)) +
                  " Hz), but the engine's rings hold " + std::to_string(ahead) +
                  "; expect dropouts, and restart the engine to make room";
    if (warning == control().horizonWarning_) return;
    for (auto* list : {&control().startWarnings_, &control().warnings_}) {
        if (!control().horizonWarning_.empty()) std::erase(*list, control().horizonWarning_);
        if (!warning.empty()) list->push_back(warning);
    }
    control().horizonWarning_ = std::move(warning);
}

}  // namespace supple::engine

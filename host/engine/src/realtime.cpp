// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/realtime.h"
#include "realtime_internal.h"
#include "supple/engine/bench_probe.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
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
#include "deadline_stats.h"
#include "device_smoothing.h"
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
    control().idleOutputs_.reserve(4096);
    shared_.counters.deadlines_ = std::make_unique<detail::DeadlineStats>();
    callback().smoother_ = std::make_unique<detail::DeviceSmoother>();  // its curve, off RT
    start_.options_.renderBlock = std::clamp<std::uint32_t>(start_.options_.renderBlock, 64, 8192);
    start_.options_.renderAheadMs = std::clamp(start_.options_.renderAheadMs, 10.0, 2000.0);
    for (ExecutorState& x : exec_) x.processing_.reserve(kMaxInstances);
    if (start_.options_.recycleBuffers) {
        control().bufferPool_ = std::make_unique<detail::BufferPool>();
        control().bufferPool_->poisonForTests = start_.options_.poisonRecycledBuffers;
    }
}

Engine::~Engine() { stop(); }

DeadlineReport Engine::deadlines() const { return shared_.counters.deadlines_->snapshot(); }

#if SUPPLE_ENGINE_OWNER_CHECKS
void Engine::checkOwner(Owner owner) const noexcept {
    const std::thread::id me = std::this_thread::get_id();
    const std::thread::id cycle = owners_.cycle.load(std::memory_order_relaxed);
    const std::thread::id renderer = owners_.renderer.load(std::memory_order_relaxed);
    const char* group = "";
    bool owned = true;
    switch (owner) {
        case Owner::Control:
            owned = me != cycle && me != renderer;
            group = "the control state (ControlState)";
            break;
        case Owner::Callback:
            owned = me == cycle || !owners_.callbackLive.load(std::memory_order_relaxed);
            group = "the device callback's state (CallbackState, exec(Callback), exec(Live))";
            break;
        case Owner::Renderer:
            owned = me == renderer || renderer == std::thread::id{};
            group = "the renderer's state (RendererState, exec(Renderer))";
            break;
    }
    if (owned) return;
    std::fprintf(stderr, "Engine: %s touched on a thread that does not own it (ADR-0107)\n", group);
    std::abort();
}

Engine::CycleOwner::CycleOwner(OwnerThreads& o) noexcept
    : owners(o), previous(o.cycle.load(std::memory_order_relaxed)) {
    owners.cycle.store(std::this_thread::get_id(), std::memory_order_relaxed);
}
Engine::CycleOwner::~CycleOwner() { owners.cycle.store(previous, std::memory_order_relaxed); }
#endif

std::uint64_t Engine::buffersReused() const {
    return control().bufferPool_ ? control().bufferPool_->reused() : 0;
}
std::uint64_t Engine::buffersMade() const {
    return control().bufferPool_ ? control().bufferPool_->made() : 0;
}

void Engine::setMidiPreferences(MidiPortPreferences inputs, MidiPortPreferences outputs) {
    control().midiInputsPreferences_ = std::move(inputs);
    control().midiOutputsPreferences_ = std::move(outputs);
    control().midiSettingsDirty_ = true;
}
std::uint32_t Engine::midiLeadFrames() const {
    return start_.hardwareMidi_ ? start_.hardwareMidi_->lead() : 0;
}
std::uint32_t Engine::midiLeadForOffset(std::size_t port, double offsetMs) const {
    const auto* plan = shared_.handoff.latestPlan_.load(std::memory_order_acquire);
    return plan ? static_cast<std::uint32_t>(detail::hardwareMidiLead(*plan, port, offsetMs)) : 0;
}
std::uint32_t Engine::outputLatency() const { return control().outputLatency_ + midiLeadFrames(); }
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
    if (control().backend_)
        return Error("engine.running", "the engine is already running", {},
                     "use engine.stop before changing the backend or starting another engine");
    if (config.outputs < 2 || config.blockSize == 0)
        return Error("engine.config", "the engine needs a block size and two outputs", {},
                     "provide a positive block_size and at least two output channels");
    start_.hardwareMidi_ = std::make_unique<detail::HardwareMidiRuntime>();
    resetAuditions();                      // the callback starts with nothing to play (ADR-0094)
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
    shared_.outputs.outputWakeAt_.store(INT64_MAX);
    shared_.outputs.outputWakeSerial_.fetch_add(1);
    callback().outputWakeSeen_ = 0;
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
void Engine::startRenderer(Backend& backend) {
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

void Engine::publishLiveWorkers(Backend& backend) {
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

Engine::BackgroundRequest Engine::backgroundRequest(unsigned helpers) const {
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

void Engine::scheduleBackground() {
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

void Engine::sayFarewell() SUPPLE_RT {
    if (!callback().syncRt_) return;
    callback().syncRt_->farewell(start_.midiSource_, shared_.sync.syncOutSent_.data(),
                                 shared_.sync.syncOutDropped_.data());
    shared_.sync.syncTransportRunning_.store(false, std::memory_order_relaxed);
}

void Engine::stop() {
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
    resetAuditions();                 // a voice playing is dropped (ADR-0094)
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

Status Engine::load(const model::Session& session, const std::filesystem::path& projectDir) {
    const std::shared_ptr<const model::Session> before = control().latest_;
    auto loaded = loadNow(session, projectDir);
    if (loaded && before) captureEdit(*before, session);  // a render's as_heard
    // A deferred edit compiles in the first load() past its deferral, whoever
    // calls it. If that failed, the edit never played: latest_ goes back to
    // the session that did, so the prune, the mix and scalar shortcuts and
    // later reloads do not act on it, and the app learns it (review 37 F1).
    // A failure before the deferral is decided leaves the edit deferred.
    if (!loaded && control().rateDeferredFrom_ && !control().rateDeferred_) {
        control().latest_ = *std::exchange(control().rateDeferredFrom_, std::nullopt);
        // A refused playrate move in that session is pending again: the
        // compile that cleared it never published it (review 37c F1).
        control().scalarPending_ = control().rateDeferredScalarPending_;
        control().unplayedEdit_ = loaded.error();
    }
    return loaded;
}

Status Engine::loadNow(const model::Session& session, const std::filesystem::path& projectDir) {
    if (recording()) SUPPLE_TRY(model::validateRecordingPlayrate(session));
    if (!control().midiSettingsDirty_ && !releasesStaleCurve() &&
        tryLiveEdit(session, projectDir)) {
        applyPendingHolds();
        return {};
    }
    const auto controlEpoch = shared_.xport.epoch_.load(std::memory_order_acquire);
    const auto lead = start_.options_.anticipative
                          ? start_.aheadFrames_
                          : static_cast<std::int64_t>(start_.config_.sampleRate *
                                                      start_.options_.renderAheadMs / 1000.);
    if (!control().rateSeekTarget_ && shared_.xport.wantPlaying_.load(std::memory_order_acquire) &&
        shared_.rate.rateSafeEpoch_.load(std::memory_order_acquire) == controlEpoch &&
        playedStream(controlEpoch) + lead <
            shared_.rate.rateSafeStream_.load(std::memory_order_acquire)) {
        if (!control().rateDeferredFrom_) {
            control().rateDeferredFrom_ = control().latest_;  // what keeps playing meanwhile
            control().rateDeferredScalarPending_ = control().scalarPending_;
        }
        control().latest_ = std::make_shared<const model::Session>(session);
        control().rateDeferredDir_ = projectDir;
        control().rateDeferred_ = true;
        shared_.rate.rateDeferredWake_.store(true);
        if (playedStream(controlEpoch) + lead >= shared_.rate.rateSafeStream_.load()) notifyMain();
        return {};
    }
    control().rateDeferred_ = false;
    control().scalarPending_ = false;
    shared_.rate.rateDeferredWake_.store(false);
    if (!control().notificationReload_)
        for (const auto& fx : session.fx) plugins_.resetAutomation(fx.id);
    if (!control().backend_)
        return Error("engine.stopped", "start the engine first", {},
                     "call engine.start with a valid backend before loading or recording");
    // One reading of the device for the whole compile (every build below,
    // and the sync latencies it publishes).
    takeDevice(control().backend_->status());
    // Instances the compile replaces may still play in plans up to this one.
    plugins_.setGeneration(control().publishedGen_ + 1);
    // ADR-0014: a strip that leaves the live region (monitoring off, or auto
    // and disarmed) while the transport plays stays live until it stops. The
    // renderer could take its instance only at the render horizon, while the
    // callback still plays it up to there: the track would pass through for
    // the render-ahead time, or need a fresh instance without the plugin's
    // state and editor. The callback keeps it, unmonitored, and service()
    // reloads once the transport stands still.
    std::vector<model::Id> keepLive;
    if (start_.options_.anticipative && !control().plans_.empty() &&
        (shared_.xport.wantPlaying_.load(std::memory_order_acquire) ||
         shared_.played.reportedPlaying_.load(std::memory_order_acquire)))
        for (const detail::Node& n : control().plans_.back()->nodes)
            if (n.live) keepLive.push_back(n.id);
    std::sort(keepLive.begin(), keepLive.end());
    // A preserve-pitch plan compiled at exactly 1.0 reads tape (exact at
    // unity: plan_compile.cpp), right only where the rate rests at 1.0.
    // Playing on from a plan reading by stretch with 1.0 asked of it (a
    // knob's move: applyScalarRate), it keeps stretch unless the consumed
    // clock proves that rest: the latest plan's, in this epoch, from its
    // hand on, none of its scalar edits still ahead, and no ramp, hold or
    // glide under way. The converters then carry on (configureRateTransition)
    // and the glide, its launches and later knob moves play on them; a
    // compile at rest switches to tape. Decided once for every build below.
    const bool keepStretch = [&] {
        const detail::Plan* last =
            control().plans_.empty() ? nullptr : control().plans_.back().get();
        if (!last || !last->rateEnabled || !last->rateStretch || last->requestedScalar != 1 ||
            !last->timelines[0]->points().empty() || control().rateSeekTarget_ ||
            !shared_.xport.wantPlaying_.load(std::memory_order_acquire))
            return false;
        const auto published = readRateClock();
        const auto& clock = published.clock;
        const auto consumed = published.device;
        const bool rests = published.generation == last->generation &&
                           published.epoch == controlEpoch && consumed >= last->rateHandDevice &&
                           clock.scalar == 1 && clock.target == 1 &&
                           clock.rampAt >= clock.rampFrames && clock.waitFrames == 0 &&
                           std::none_of(last->scalarHistory.begin(), last->scalarHistory.end(),
                                        [&](const auto& edit) { return edit.device >= consumed; });
        return !rests;
    }();
    auto build = [&]() -> Result<std::unique_ptr<detail::Plan>> {
        // External sync input compiles the sync plan; anticipative engines
        // run it all live (a callback-only engine already does), and the rate
        // path is on when a chase can change the rate.
        const detail::SyncOverrides overrides{control().syncScale_, start_.options_.anticipative,
                                              control().syncConfig_.chases()};
        auto compiled =
            detail::compile(session, plugins_, 0.0,
                            start_.options_.anticipative
                                ? std::max(start_.options_.renderBlock, start_.config_.blockSize)
                                : start_.config_.blockSize,
                            start_.config_.sampleRate,  // the device's rate, whatever the project's
                            &keepLive, control().recordingMasters_,
                            control().syncConfig_.listens() ? &overrides : nullptr);
        if (!compiled) return std::move(compiled).error();
        auto built = std::make_unique<detail::Plan>(std::move(*compiled));
        built->projectDir = projectDir;
        built->media = &media_;
        built->rateBackendLatency = control().device_.outputLatency;
        built->rateEnabled |= shared_.rate.rateScheduling_.load(std::memory_order_acquire);
        if (keepStretch && built->rateEnabled && built->masterPlayrate.preservePitch &&
            built->masterPlayrate.rate == 1 && built->rateEnvelope.points.empty())
            built->rateStretch = true;  // a glide's converters (keepStretch)
        built->buffers = control().bufferPool_.get();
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
            if (tries == 0 && control().betweenCompilesForTests_)
                control().betweenCompilesForTests_(control().betweenCompilesContext_);
            auto again = build();
            if (!again) return std::move(again).error();
            if (plugins_.availabilityChanges() != changes && tries < 3) {
                plan = std::move(*again);
                continue;
            }
            if (control().secondCompileForTests_) control().secondCompileForTests_(**again);
            const auto difference =
                detail::firstDifference(detail::dumpPlan(*plan), detail::dumpPlan(**again));
            if (!difference.empty())
                return Error(
                    "engine.plan_differs",
                    "a second compile of the same session gave a different plan: " + difference, {},
                    "an engine fault, not the session's: report it with the project");
            break;
        }
        ++control().verifiedPlans_;
    }
    // Bridged FX on live nodes run in the callback under its bridge deadline
    // (ADR-0081): no stage is passed through for being isolated.
    if (std::any_of(plan->nodes.begin(), plan->nodes.end(),
                    [](const detail::Node& n) { return n.midiIn.has_value() || n.rack; })) {
        const std::vector<std::string> ports = control().backend_->midiPorts();  // ADR-0016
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
        // Every ring keeps the room start() fixed (roomFrames_) in whole
        // chunks: the render-ahead time at up to 192 kHz, the slack for short
        // chunks at lower rates (no chunk crosses a loop wrap, so a loop
        // shorter than a chunk fills a ring with chunks that short, and a
        // ring sized to the lead at the device's rate would fill first: round
        // 36 F1), and the horizon of a large device period. Frontier and
        // record rings come from retired plans when their shape fits (route
        // E stage 1), so their size costs only when one is first built.
        const auto chunks = ringChunks(quantum);
        recycleRings(oldestInUse());
        if (plan->anyLive) {
            plan->split = true;
            for (std::size_t i = 0; i < plan->frontier.size(); ++i)
                plan->frontierRings.push_back(takeRing(chunks, quantum));
        } else if (plan->rateEnabled) {
            plan->rateOutput =
                std::make_unique<detail::ChunkRing>(chunks, quantum, true, start_.deviceOutputs_);
        }
        // A recorded master the renderer runs reaches the callback through a
        // record ring (ADR-0057).
        for (detail::RecordTap& tap : plan->recordTaps)
            if (!plan->split || !plan->nodes[tap.node].live) {
                tap.ring = static_cast<int>(plan->recordRings.size());
                plan->recordRings.push_back(takeRing(chunks, quantum));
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
    SUPPLE_TRY(detail::prepareHardwareMidi(*plan, *control().backend_,
                                           control().midiInputsPreferences_,
                                           control().midiOutputsPreferences_));
    if (plan->hardwareLead) start_.hardwareMidi_->ensureHistory();
    plan->rateBackendLatency += plan->hardwareLead;
    plan->rateDeviceMargin += plan->hardwareLead;
    std::optional<double> recoverySeek;
    plan->processErrors = &shared_.counters.processErrors_;
    plan->rateEpochSeekSequence = shared_.xport.seekSeq_.load(std::memory_order_relaxed) +
                                  (control().rateSeekTarget_ ? 1 : 0);
    if (plan->rateEnabled) {
        if ((start_.options_.anticipative ? shared_.handoff.ratePlanRequests_.free()
                                          : shared_.handoff.planHandoffs_.free()) == 0)
            return Error("playrate.busy", "too many changes are waiting for the audio device", {},
                         "let playback catch up and try again; if the device has stopped, "
                         "restart the engine");
        auto prepared = prepareRatePlan(*plan);
        if (!prepared && !control().rateSeekTarget_ &&
            (prepared.error().code == "playrate.history" ||
             prepared.error().code == "playrate.prepare_late")) {
            // The model edit is valid. Reuse locate's off-callback priming
            // and publish its epoch only once the new source state is ready.
            recoverySeek = transport().seconds;
            control().rateSeekTarget_ =
                double(time::samplesAt(std::max(0., *recoverySeek), start_.config_.sampleRate));
            plan->rateEpochSeekSequence =
                shared_.xport.seekSeq_.load(std::memory_order_relaxed) + 1;
            prepared = prepareRatePlan(*plan);
            control().rateSeekTarget_.reset();
        }
        SUPPLE_TRY(prepared);
    }

    // Nothing below fails: from here the plan is the engine's newest, and what
    // the engine says of itself (generation, latencies, warnings) is the plan's.
    plan->generation = ++control().publishedGen_;
    control().midiSettingsDirty_ = false;
    control().outputLatency_ = static_cast<std::uint32_t>(plan->outputLatency);
    // Audio is heard after the plan's latency and the hardware MIDI lead,
    // which every sending port's clock and MTC follow too (ADR-0073 §10).
    shared_.sync.syncOutputLatency_.store(
        plan->outputLatency + plan->hardwareLead + control().device_.outputLatency,
        std::memory_order_relaxed);
    shared_.sync.syncPlanLatency_.store(plan->outputLatency + plan->hardwareLead,
                                        std::memory_order_relaxed);
    shared_.sync.syncAudioLead_.store(plan->hardwareLead, std::memory_order_relaxed);
    control().warnings_ = plan->warnings;
    for (const detail::OutputTap& o : plan->outputs)  // ADR-0056
        if (std::max(o.left, o.right) >= static_cast<int>(start_.deviceOutputs_))
            control().warnings_.push_back(
                plan->nodes[o.node].id.str() + " plays to output " +
                std::to_string(std::max(o.left, o.right) + 1) + ", but the device has " +
                std::to_string(start_.deviceOutputs_) +
                " outputs: set its hw_output, or start the engine with more outputs");
    control().warnings_.insert(control().warnings_.end(), control().startWarnings_.begin(),
                               control().startWarnings_.end());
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
    if (plan->rateEnabled) {
        if (plan->rateSafeDevice != INT64_MIN) {
            shared_.rate.rateSafeStream_.store(
                plan->handAt + plan->rateSafeDevice - plan->rateHandDevice,
                std::memory_order_release);
            shared_.rate.rateSafeEpoch_.store(plan->handEpoch, std::memory_order_release);
        }
        shared_.rate.rateScheduling_.store(true, std::memory_order_release);
    }
    // The playing clips this plan lacks fade out from copies (ADR-0097).
    if (!control().plans_.empty()) detail::addRetiring(*plan, *control().plans_.back());
    control().latest_ = std::make_shared<const model::Session>(session);
    control().compiled_ = control().latest_;
    control().rateDeferredFrom_.reset();  // the deferred edit compiled with this one
    control().reloadOwed_ = false;        // and any reload owed meanwhile
    control().prunePending_ = true;
    if (start_.options_.anticipative)
        for (auto* instance : plan->instances)
            instance->setAudioWake(&shared_.rendered.rendererEvent_);
    // Compiled from the session: no curve is stale; seed holds and lane
    // release history from the previous plan before any handoff (ADR-0061).
    const detail::Plan* previousPlan =
        control().plans_.empty() ? nullptr : control().plans_.back().get();
    detail::seedMix(*plan, previousPlan, *control().latest_, control().writeHolds_,
                    control().releasedHolds_);
    control().releasedHolds_.clear();
    control().holdsPending_ = false;
    control().staleCurves_.clear();
    if (plan->rateEnabled) {
        // The input can alias the session snapshot replaced above.
        plan->requestedScalar = plan->masterPlayrate.rate;
        plan->scalarHistory.reserve(1024);
        for (std::size_t c = 0; c < plan->timelines.size(); ++c)
            plan->timelines[c]->bindScalarPublication(plan->scalarPublication.get(), c);
        if (start_.options_.anticipative)
            shared_.handoff.ratePlanRequests_.push(plan.get());
        else
            shared_.handoff.planHandoffs_.push(plan.get());
        control().ratePreparedTail_ = plan.get();
    }
    shared_.handoff.latestPlan_.store(plan.get(), std::memory_order_release);
    // The callback's instances: the live nodes', or all of them without the
    // renderer (ADR-0086).
    {
        const auto& callback = start_.options_.anticipative ? plan->liveInstances : plan->instances;
        control().bridgedLive_ =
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
    control().plans_.push_back(std::move(plan));
    collectPlans();
    plugins_.setGeneration(control().publishedGen_ + 1);  // later replacements: after this plan
    return okStatus();
}

template <class F>
void Engine::publishTransport(F&& change) {
    const std::uint64_t seq = shared_.xport.xportSeq_.load(std::memory_order_relaxed);
    shared_.xport.xportSeq_.store(seq + 1, std::memory_order_relaxed);  // odd: being written
    std::atomic_thread_fence(std::memory_order_release);
    change();
    shared_.xport.xportSeq_.store(seq + 2, std::memory_order_release);
    wakeRenderer();
    notifyMain();
}

template <class F>
void Engine::writeTransport(F&& change) {
    captureRelocating();  // ADR-0097 L4: a capture ends at a relocation
    publishTransport([&] {
        change();
        shared_.xport.epoch_.fetch_add(
            1, std::memory_order_release);  // anticipative: drop what is rendered
    });
}

Status Engine::preparePlay() {
    const auto* prepared = shared_.handoff.latestPlan_.load(std::memory_order_acquire);
    const bool preparedSeek =
        !control().preparedSeekStale_ && prepared && prepared->rateSeekSequence != 0 &&
        prepared->preparedRateBoundary.epoch ==
            shared_.xport.epoch_.load(std::memory_order_acquire) &&
        prepared->rateSeekSequence == shared_.xport.seekSeq_.load(std::memory_order_acquire);
    if (shared_.xport.wantPlaying_.load(std::memory_order_acquire) ||
        !shared_.rate.rateScheduling_.load(std::memory_order_acquire) || preparedSeek)
        return {};
    SUPPLE_TRY(prepareSeek(transport().seconds));
    // The seek begins a new epoch at the play position: the launches placed
    // while stopped, for the play start, are placed there again before the
    // transport runs (else service would place them once it runs, on the
    // next boundary).
    control().playStart_.emplace(shared_.xport.seekEpoch_.load(std::memory_order_acquire),
                                 shared_.xport.seekSample_.load(std::memory_order_acquire));
    takeBackUnheard();  // what the stop left unheard is placed there too
    placeLaunchesAgain();
    control().playStart_.reset();
    return {};
}

void Engine::play() { startPlay(nullptr); }

void Engine::startPlay(const CountRequest* count) {
    if (const auto ready = preparePlay(); !ready) {
        control().warnings_.push_back(ready.error().toString());
        notifyMain();
        return;
    }
    placeCapture();  // a capture armed while stopped begins at the play position
    // The play request, with its count, as one transport write in the epoch
    // it plays: the executors take neither without the other.
    publishTransport([&] {
        if (count) {
            shared_.count.countFrames_.store(count->frames, std::memory_order_relaxed);
            shared_.count.countBeat_.store(count->beat, std::memory_order_relaxed);
            shared_.count.countBar_.store(count->bar, std::memory_order_relaxed);
            shared_.count.countSeq_.fetch_add(1, std::memory_order_relaxed);
        }
        shared_.xport.wantPlaying_.store(true, std::memory_order_release);
    });
}

void Engine::pause() {
    writeTransport([&] {
        // Cancel a count even if play() follows before the next device cycle.
        shared_.count.countFrames_.store(0, std::memory_order_relaxed);
        shared_.count.countSeq_.fetch_add(1, std::memory_order_relaxed);
        shared_.xport.wantPlaying_.store(false, std::memory_order_release);
    });
}
void Engine::seek(double seconds) {
    auto ready = prepareSeek(seconds);
    if (!ready) {
        control().warnings_.push_back(ready.error().toString());
        notifyMain();
    }
}

Status Engine::prepareSeek(double seconds) {
    if (shared_.rate.rateScheduling_.load(std::memory_order_acquire) && control().latest_) {
        // The sample the transport lands on (seekSample_ below), as an
        // offline render from these seconds starts on: a fractional frame
        // seeded the rate timeline off its replay (round 229).
        control().rateSeekTarget_ =
            double(time::samplesAt(std::max(0., seconds), start_.config_.sampleRate));
        const auto dir = control().plans_.empty() ? std::filesystem::path{}
                                                  : control().plans_.back()->projectDir;
        const auto status = load(*control().latest_, dir);
        control().rateSeekTarget_.reset();
        if (!status) return status;
        control().preparedSeekStale_ = false;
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
        if (control().rateLoopTarget_) {
            shared_.xport.loopStart_.store(control().rateLoopTarget_->start,
                                           std::memory_order_relaxed);
            shared_.xport.loopEnd_.store(control().rateLoopTarget_->end, std::memory_order_relaxed);
            shared_.xport.loopOn_.store(control().rateLoopTarget_->on, std::memory_order_relaxed);
        }
    });
    return {};
}

void Engine::setLoop(double startSeconds, double endSeconds, bool on) {
    if (shared_.rate.rateScheduling_.load(std::memory_order_acquire) && control().latest_) {
        control().rateLoopTarget_ =
            LoopRange{time::samplesAt(std::max(0., startSeconds), start_.config_.sampleRate),
                      time::samplesAt(std::max(0., endSeconds), start_.config_.sampleRate), on};
        const auto ready = prepareSeek(transport().seconds);
        control().rateLoopTarget_.reset();
        if (!ready) {
            control().warnings_.push_back(ready.error().toString());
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

bool Engine::readTransport(TransportSnapshot& out, int tries) const SUPPLE_RT {
    for (int i = 0; i < tries; ++i) {
        const std::uint64_t seq = shared_.xport.xportSeq_.load(std::memory_order_acquire);
        if (seq & 1) continue;
        TransportSnapshot t;
        t.sequence = seq;
        t.epoch = shared_.xport.epoch_.load(std::memory_order_relaxed);
        t.seekSeq = shared_.xport.seekSeq_.load(std::memory_order_relaxed);
        t.seekSample = shared_.xport.seekSample_.load(std::memory_order_relaxed);
        t.loop.start = shared_.xport.loopStart_.load(std::memory_order_relaxed);
        t.loop.end = shared_.xport.loopEnd_.load(std::memory_order_relaxed);
        t.loop.on = shared_.xport.loopOn_.load(std::memory_order_relaxed);
        t.want = shared_.xport.wantPlaying_.load(std::memory_order_relaxed);
        t.countSeq = shared_.count.countSeq_.load(std::memory_order_relaxed);
        t.countFrames = shared_.count.countFrames_.load(std::memory_order_relaxed);
        t.countBeat = shared_.count.countBeat_.load(std::memory_order_relaxed);
        t.countBar = shared_.count.countBar_.load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (shared_.xport.xportSeq_.load(std::memory_order_relaxed) == seq) {
            out = t;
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
    // The device's output latency as the main thread last read it (service).
    const std::int64_t latency =
        control().backend_
            ? static_cast<std::int64_t>(control().device_.outputLatency + midiLeadFrames())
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
    if (!control().backend_) return okStatus();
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
    } else if (control().backend_->ownsThread()) {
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
    while (shared_.handoff.stoppedGen_.load(std::memory_order_acquire) < control().publishedGen_)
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
            // block and the device's period (pre-roll, ADR-0012), unless a
            // test holds the renderer short.
            std::int64_t goal = std::min(frames, start_.aheadFrames_);
            if (played == 0) goal = std::max(goal, prerollFrames(0));
            goal =
                std::min(goal, shared_.rendered.holdFrom_.load(std::memory_order_acquire) - played);
            // A renderer waiting for room has rendered all it can hold.
            // Held for its leave (round 209), unless the callback has entered
            // an epoch since the renderer decided so: that entry records the
            // end the hold waits for, and wakes it to settle and render (a
            // manual backend's test, taking the old hold for full, played its
            // pre-roll through and found the launch not yet logged: round 219
            // F3).
            // Both a launch placed again (round 227) and a longer device
            // period can free a renderer that is still armed. Only count
            // a wait decided since the last wake. Read the arm before the
            // launch flag, in reverse publication order.
            const bool armed = shared_.rendered.rendererWakeAt_.load() != INT64_MAX;
            const bool againHeld = shared_.rendered.rendererAgainHeld_.load();
            if (shared_.rendered.renderedStream_.load(std::memory_order_acquire) - played >= goal ||
                ((armed || againHeld) && shared_.rendered.rendererHeldAtEvent_.load() ==
                                             shared_.rendered.rendererEvent_.load()) ||
                (shared_.rendered.rendererLaunchHeld_.load(std::memory_order_acquire) &&
                 shared_.rendered.rendererHeldEntered_.load(std::memory_order_acquire) ==
                     shared_.played.heardEndsEntered_.load(std::memory_order_acquire)))
                return true;
        }
        if (std::chrono::steady_clock::now() > deadline) return false;
        // A renderer without work (every node live) waits for no consumption:
        // wake it, so it reports the stream position it keeps ahead. Not one
        // still relocating for `e` under the tests' patient switch (ADR-0107
        // F3): the transport write and the callback's entry wake it there,
        // and this poll would hide a missed one.
        if (!shared_.testHooks.patientRelocateForTests_.load(std::memory_order_relaxed) ||
            shared_.rendered.epochDone_.load() >= e)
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
    if (control().plans_.empty()) return;
    for (const auto& p : control().plans_) {
        // As collectPlans retires plans: no executor reaches these rings again.
        if (p->generation >= oldest || p.get() == control().plans_.back().get()) continue;
        for (auto* rings : {&p->frontierRings, &p->recordRings})
            for (auto& ring : *rings)
                if (ring) control().ringPool_.push_back(std::move(ring));
    }
    // Keep as many as the plans still in use hold: what edits at this pace
    // have needed at once.
    std::size_t keep = 0;
    for (const auto& p : control().plans_)
        if (p->generation >= oldest || p.get() == control().plans_.back().get())
            keep += p->frontierRings.size() + p->recordRings.size();
    if (control().ringPool_.size() > keep)
        control().ringPool_.erase(
            control().ringPool_.begin(),
            control().ringPool_.begin() +
                static_cast<std::ptrdiff_t>(control().ringPool_.size() - keep));
}

std::unique_ptr<detail::ChunkRing> Engine::takeRing(std::size_t capacity, std::uint32_t frames) {
    for (auto it = control().ringPool_.rbegin(); it != control().ringPool_.rend(); ++it)
        if ((*it)->fits(capacity, frames)) {
            auto ring = std::move(*it);
            control().ringPool_.erase(std::next(it).base());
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
        return p->generation < oldest && p.get() != control().plans_.back().get();
    };
    for (const auto& p : control().plans_) {
        if (retired(p) && start_.options_.anticipative)
            for (auto* instance : p->instances) {
                const bool retained = std::any_of(
                    control().plans_.begin(), control().plans_.end(), [&](const auto& q) {
                        return (q->generation >= oldest ||
                                q.get() == control().plans_.back().get()) &&
                               std::binary_search(q->instances.begin(), q->instances.end(),
                                                  instance);
                    });
                if (!retained) instance->setAudioWake(nullptr);
            }
    }
    // Their buffers serve the next compiles (as their rings, above).
    if (control().bufferPool_) {
        for (const auto& p : control().plans_)
            if (retired(p)) control().bufferPool_->harvest(*p);
        control().bufferPool_->trim();
    }
    std::erase_if(control().plans_, retired);
    if (std::none_of(control().plans_.begin(), control().plans_.end(),
                     [](const auto& p) { return p->hardwareLead; }))
        (void)start_.hardwareMidi_->releaseHistory();
    return oldest;
}

std::vector<model::Id> Engine::takeDirtyStates() {
    return std::exchange(control().dirtyStates_, {});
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
    if (serial == callback().outputWakeSeen_) return;
    const auto epoch = shared_.outputs.outputWakeEpoch_.load(std::memory_order_relaxed);
    const auto target = shared_.outputs.outputWakeAt_.load(std::memory_order_relaxed);
    if (shared_.outputs.outputWakeSerial_.load() != serial) return;  // next cycle retries
    if (target == INT64_MAX) {
        callback().outputWakeSeen_ = serial;
        return;
    }
    if (epoch == callback().rtEpoch_ && shared_.played.rtStream_.load() >= target) {
        callback().outputWakeSeen_ = serial;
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

void Engine::service(const BackendStatus* device) {
    // The device's period and latencies now: a JACK period or latency may
    // move while the engine runs (the backend wakes the main thread).
    if (control().backend_) takeDevice(device ? *device : control().backend_->status());
    reclaimAuditions();  // voices the callback has moved past (ADR-0094)
    // Sync runtimes the callback has moved past (ADR-0071).
    if (const auto* adopted = shared_.sync.syncAdopted_.load(std::memory_order_acquire)) {
        const auto at = std::find_if(control().syncRuntimes_.begin(), control().syncRuntimes_.end(),
                                     [&](const auto& rt) { return rt.get() == adopted; });
        if (at != control().syncRuntimes_.end())
            control().syncRuntimes_.erase(control().syncRuntimes_.begin(), at);
    }
    bool reload = false;
    bool scalarLate = false;
    for (const auto& p : control().plans_)
        if (p->rateEnabled)
            for (const auto& timeline : p->timelines)
                scalarLate |= timeline->scalarLate.exchange(false, std::memory_order_acq_rel);
    if (scalarLate && control().latest_) {
        const auto ready = prepareSeek(transport().seconds);
        if (!ready) control().warnings_.push_back("playrate recovery: " + ready.error().toString());
    }
    if (control().scalarPending_ && control().latest_) {
        const auto session = control().latest_;
        const auto dir = control().rateDeferredDir_;
        tryLiveEdit(*session, dir);
    }
    serviceLaunches();  // the clip launcher's acks and misses (ADR-0097)
    placeCapture();
    // ADR-0096: modulation events that had to wait are reported, not lost.
    if (const auto deferred = shared_.outputs.modDeferred_.load();
        deferred != control().modDeferredWarned_) {
        control().warnings_.push_back(
            "modulation: " + std::to_string(deferred - control().modDeferredWarned_) +
            " events waited past their grid point for room in a block "
            "(modulation.events)");
        control().modDeferredWarned_ = deferred;
    }
    const auto reseek = shared_.rate.rateReseekGeneration_.load(std::memory_order_acquire);
    if (reseek != 0 && reseek != control().rateReseekServiced_) {
        control().rateReseekServiced_ = reseek;
        const auto* requested = shared_.handoff.latestPlan_.load(std::memory_order_acquire);
        // A newer prepared locate supersedes the failed queue entry. Ordinary
        // edits remain ordered behind it, so recover with the latest model.
        if (control().latest_ && requested &&
            (requested->generation == reseek || requested->rateSeekSequence == 0)) {
            const auto ready = prepareSeek(transport().seconds);
            if (!ready)
                control().warnings_.push_back("playrate recovery: " + ready.error().toString());
        }
    }
    if (control().rateDeferred_ && control().latest_) {
        const auto e = shared_.xport.epoch_.load(std::memory_order_acquire);
        const auto lead = start_.options_.anticipative
                              ? start_.aheadFrames_
                              : static_cast<std::int64_t>(start_.config_.sampleRate *
                                                          start_.options_.renderAheadMs / 1000.);
        if (!shared_.xport.wantPlaying_.load(std::memory_order_acquire) ||
            e != shared_.rate.rateSafeEpoch_.load(std::memory_order_acquire) ||
            playedStream(e) + lead >=
                shared_.rate.rateSafeStream_.load(std::memory_order_acquire)) {
            const auto session = control().latest_;  // load() replaces latest_
            const auto dir = control().rateDeferredDir_;
            control().rateDeferred_ = false;
            const auto loaded = load(*session, dir);
            if (!loaded)
                control().warnings_.push_back(
                    "deferred playrate edit: " + loaded.error().toString() +
                    "; it never played: the engine plays the session before it");
        }
    }
    if (control().latest_) {
        const auto clock = transport();
        std::set<host::Instance*> serviced;
        auto drainIdle = [&](host::Instance& instance, model::Id fx, std::uint64_t generation) {
            auto idle = instance.takeIdleOutputs();
            control().idleOutputDrops_ += idle.dropped;
            if (idle.dropped != 0) noteDroppedFx(fx);
            for (const auto& event : idle.events) {
                if (control().idleOutputs_.size() == 4096) {
                    ++control().idleOutputDrops_;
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
                control().idleOutputs_.push_back(output);
            }
        };
        for (const auto& fx : control().latest_->fx) {
            auto* instance = plugins_.find(fx.id);
            if (!instance) continue;
            serviced.insert(instance);
            const bool active = instance->active();
            const bool restarting = plugins_.restarting(fx.id);
            const bool cleared = plugins_.automationCleared(fx.id);
            auto notes = plugins_.service(fx.id);
            if (notes.stateDirty &&
                std::find(control().dirtyStates_.begin(), control().dirtyStates_.end(), fx.id) ==
                    control().dirtyStates_.end())
                control().dirtyStates_.push_back(fx.id);
            // A restart waiting on processing takes the plug-in off the
            // executors; once restarted, its (new) latency is compensated.
            // A values rescan matters only to automation (ADR-0092): one the
            // plug-in had cleared plays again, and an envelope's values are
            // sent again over what the plug-in changed.
            const bool rescan =
                detail::rescansParamList(notes) ||
                (notes.paramsRescan && (cleared || detail::automated(*control().latest_, fx.id)));
            // A quarantined plug-in needs no compile: its stages already pass
            // through compensated dry, its owner let go of it after the block
            // (releaseQuarantined) and plugins_.service() deactivates it.
            const bool quarantined = instance->processFault() != host::Instance::ProcessFault::None;
            reload |= rescan || !notes.paramsClear.empty() || notes.restartError.has_value() ||
                      (!quarantined && active != instance->active()) || notes.latencyChanged ||
                      restarting != plugins_.restarting(fx.id);
            drainIdle(*instance, fx.id, control().publishedGen_);
        }
        // Replaced instances still belong to older executor plans. Keep their
        // callbacks/timers and idle sinks serviced until both executors retire them.
        for (auto it = control().plans_.rbegin(); it != control().plans_.rend(); ++it)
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
    if (!control().plans_.empty() && control().plans_.back()->heldLive &&
        !shared_.xport.wantPlaying_.load(std::memory_order_acquire) &&
        !shared_.played.reportedPlaying_.load(std::memory_order_acquire))
        reload = true;
    // Not while an edit is deferred: its compile takes the device as it is
    // then, and a latency latched now is lost when that compile fails.
    const bool deviceReload = !control().rateDeferred_ && deviceLatencyMoved();
    // The notifications behind `reload` are consumed: while an edit is
    // deferred they are owed (coalesced) to its compile, which carries them
    // (loadNow). One that failed leaves them to one reload here.
    if (control().rateDeferred_)
        control().reloadOwed_ |= reload;
    else if (std::exchange(control().reloadOwed_, false))
        reload = true;
    if ((reload || deviceReload) && !control().rateDeferred_ && control().backend_ &&
        control().latest_) {
        const auto session = control().latest_;  // load() replaces latest_
        const auto dir = control().plans_.empty() ? std::filesystem::path{}
                                                  : control().plans_.back()->projectDir;
        control().notificationReload_ = true;
        const auto loaded = load(*session, dir);
        control().notificationReload_ = false;
        // loadNow deferred this reload itself (a playrate span ahead).
        if (control().rateDeferred_) control().reloadOwed_ = true;
        if (!loaded)
            control().warnings_.push_back(
                (reload ? "plugin notification reload: " : "device latency reload: ") +
                loaded.error().toString());
    }
    // The pool is pruned at the generation the plans were collected at: a
    // newer reading may let an executor's adoption since then free an
    // instance that a plan kept above still names (the next service()
    // walks those plans).
    const std::uint64_t live = collectPlans();
    if (control().afterCollectForTests_)
        control().afterCollectForTests_(control().afterCollectContext_);
    if (control().prunePending_ && !control().rateDeferred_ && control().compiled_ &&
        live >= control().publishedGen_) {
        // Every executor has adopted the newest plan and stopped what it
        // dropped. Pruned against that plan's own session: latest_ may name
        // one that never compiled.
        plugins_.prune(*control().compiled_, live);
        control().prunePending_ = false;
    }
}

PluginOutputs Engine::takePluginOutputs() {
    PluginOutputs out;
    out.events = std::move(control().idleOutputs_);
    control().idleOutputs_.clear();
    control().idleOutputs_.reserve(4096);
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

// The executor's own rack modules and instances in a plan.
const std::vector<rack::Instance*>& ownModules(const detail::Plan& p, NodeClass cls) SUPPLE_RT {
    return cls == NodeClass::Live       ? p.liveModules
           : cls == NodeClass::Rendered ? p.rendererModules
                                        : p.modules;
}
const std::vector<host::Instance*>& ownInstances(const detail::Plan& p, NodeClass cls) SUPPLE_RT {
    return cls == NodeClass::Live       ? p.liveInstances
           : cls == NodeClass::Rendered ? p.rendererInstances
                                        : p.instances;
}

// Locates the class's nodes (every node: locate()).
void locateOwn(detail::Plan& p, std::int64_t pos, NodeClass cls) SUPPLE_RT {
    if (cls == NodeClass::All)
        detail::locate(p, pos);
    else
        detail::locateClass(p, pos, cls == NodeClass::Live);
}
}  // namespace

void Engine::adoptShare(std::vector<host::Instance*>& owned,
                        const std::vector<host::Instance*>* next, const void* self,
                        const std::vector<host::Instance*>* handed) SUPPLE_RT {
    // Stop what the new plan no longer gives this executor, keep the rest
    // (lists are sorted; capacity was reserved and checked in load()).
    std::size_t kept = 0;
    for (host::Instance* in : owned) {
        if (next && in->processFault() == host::Instance::ProcessFault::None &&
            std::binary_search(next->begin(), next->end(), in)) {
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
        // Ours already, quarantined, refused, or still owned by the other
        // executor. The other executor may find the same instance free at the
        // same moment (one handed into the live region while a newer plan,
        // stopped or after an fx.move, gives it back to the renderer): the
        // claim is one compare-exchange, so only one of them starts it.
        if (in->processFault() != host::Instance::ProcessFault::None || in->owner() ||
            in->processing() || !in->claimOwner(self))
            continue;
        if (!in->startProcessing()) {
            // Refused: its stage passes audio through until a plan retries
            // it. It forgets what it holds here, where this executor has just
            // tried to start it: an instance handed over unreset (the
            // renderer's held note) that the callback then restarts must not
            // resume that note when a retry succeeds, untracked, so never ended.
            in->reset();
            if (in->processFault() != host::Instance::ProcessFault::None || in->startUnanswered()) {
                // Quarantined, or a bridge that has not answered by the live
                // deadline (ADR-0081): release ownership without counting a
                // start refusal.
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

void Engine::releaseQuarantined(ExecutorState& x) SUPPLE_RT {
    // The count before the faults: a quarantine's count is published after
    // its fault, so one counted after this read is looked at next time.
    const auto errors = shared_.counters.processErrors_.load(std::memory_order_acquire);
    if (errors == x.errorsSeen_) return;
    x.errorsSeen_ = errors;
    std::size_t kept = 0;
    for (host::Instance* in : x.processing_) {
        if (in->processFault() == host::Instance::ProcessFault::None) {
            x.processing_[kept++] = in;
            continue;
        }
        in->stopProcessing();
        in->setOwner(nullptr);
    }
    if (kept == x.processing_.size()) return;
    x.processing_.resize(kept);  // shrinking never allocates
    notifyMain();                // let go: service() may deactivate it now
}

namespace {
// Small jobs have little work to amortize waking the pool.
constexpr std::size_t kPoolResetsFrom = 16;

struct PoolResets {
    const std::vector<host::Instance*>& owned;
    const std::vector<host::Instance*>* share;
    alignas(64) std::atomic<std::size_t> next{0};

    bool includes(host::Instance* in) const SUPPLE_RT {
        return !share || std::binary_search(share->begin(), share->end(), in);
    }
};
void resetInProcess(void* context, std::uint32_t) SUPPLE_RT {
    auto& job = *static_cast<PoolResets*>(context);
    detail::drainShared(job.next, job.owned.size(), [&](std::size_t i) SUPPLE_RT {
        host::Instance* in = job.owned[i];
        if (!in->isolated() && job.includes(in)) in->reset();
    });
}
}  // namespace

void Engine::resetOwned(ExecutorState& x, NodeClass cls) SUPPLE_RT {
    const auto& owned = x.processing_;
    detail::Plan* plan = x.plan_;
    PoolResets job{owned, plan && cls != NodeClass::All ? &ownInstances(*plan, cls) : nullptr};

    // Use the same graph and helper policy as the following block. Only
    // compare executor identities here. The renderer resets on its own thread.
    detail::TaskGraph* graph = nullptr;
    if (plan && owned.size() >= kPoolResetsFrom) {
        if (&x == &exec_[std::size_t(Executor::Callback)]) graph = plan->graph.get();
        if (&x == &exec_[std::size_t(Executor::Live)]) graph = plan->liveGraph.get();
    }
    auto* live = graph && graph->parallelism > 1
                     ? shared_.handoff.liveWorkersReady_.load(std::memory_order_acquire)
                     : nullptr;
    const bool pooled = live && live->helpers() > 0;
    if (pooled) {
        (void)live->run(*graph, &resetInProcess, &job);
        assert(job.next.load(std::memory_order_relaxed) >= owned.size());
    }
    // Keep bridged calls on the callback and in order under its deadline.
    for (host::Instance* in : owned)
        if ((!pooled || in->isolated()) && job.includes(in)) in->reset();
    if (!plan) return;
    auto owns = [&](host::Instance* in) {
        return in &&
               (in->owner() == &owned ||
                (!in->processing() && std::find(owned.begin(), owned.end(), in) != owned.end()));
    };
    for (auto& node : plan->nodes) {
        if (!inClass(cls, node.live)) continue;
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
#if SUPPLE_ENGINE_OWNER_CHECKS
    const CycleOwner owner(owners_);  // first, so that it ends last
#endif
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
    };
#if defined(__linux__)
    // Record the device thread for CPU placement and page fault accounting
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
            const bool bridged = now.calls != waits.calls;
            if (!bridged && period == 0) return;  // the final callback is no quantum
            const std::int64_t took = host::steadyNanoseconds() - start;
            // Every quantum against its budget, its frames over the rate.
            if (period > 0) {
                engine.shared_.counters.deadlines_->record(took, period);
                // Auto's evidence (LiveDemand), from the pool this cycle's jobs
                // acquired: published before any callback could use it, and
                // cleared only after the backend stopped every callback.
                if (detail::LiveWorkers* live =
                        engine.shared_.handoff.liveWorkersReady_.load(std::memory_order_acquire))
                    live->endCallback(took, period);
            }
            if (!bridged) return;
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
    // After bridgeCycle, so that the quantum's time includes the hardware
    // MIDI lead's delay and the wakes (~InCycle).
    InCycle inCycle(*this, out, frames);
    start_.hardwareMidi_->begin(*start_.midiSource_, frames);
    if (frames == 0) {  // the backend's final callback: stop every plugin here
        ExecutorState& lx = exec(Executor::Live);
        detail::adoptRackModules(lx.plan_ ? &lx.plan_->liveModules : nullptr, nullptr,
                                 &lx.processing_);
        if (!start_.options_.anticipative) {
            ExecutorState& cx = exec(Executor::Callback);
            detail::adoptRackModules(cx.plan_ ? &cx.plan_->modules : nullptr, nullptr,
                                     &cx.processing_);
        }
        sayFarewell();  // if no running cycle sent it
        shared_.sync.syncFarewell_.store(false, std::memory_order_relaxed);
        // Anticipative: the renderer stopped its share as it ended; the live
        // share is this thread's.
        for (host::Instance* inst : lx.processing_) {
            inst->stopProcessing();
            inst->setOwner(nullptr);
        }
        lx.processing_.clear();
        // The executor of every node or the rendered ones: in-callback, the
        // callback's, whatever it still holds, shut down or not. Anticipative,
        // the renderer's, which stopped it as it ended (shutDown_), so only a
        // renderer that never ran leaves any; it has joined by now (stop()).
        ExecutorState& whole =
            exec(start_.options_.anticipative ? Executor::Renderer : Executor::Callback);
        if (!start_.options_.anticipative || !shared_.shutdown.shutDown_.load()) {
            for (host::Instance* inst : whole.processing_) {
                inst->stopProcessing();
                inst->setOwner(nullptr);
            }
            whole.processing_.clear();
        }
        if (!shared_.shutdown.shutDown_.load()) {
            whole.playing_ = false;
            shared_.shutdown.shutDown_.store(true);
        }
        return;
    }
    callback().deviceMidi_ =
        start_.hardwareMidi_->input(start_.midiSource_->midiInput(),
                                    shared_.handoff.latestPlan_.load(std::memory_order_acquire));
    pushControlMidi();
    // External sync (ADR-0071): the runtime the main thread published, and
    // the transport as the previous cycle left it.
    if (auto* next = shared_.sync.syncNext_.load(std::memory_order_acquire);
        next != callback().syncRt_) {
        sayFarewell();  // the old runtime stops its slaves before it is dropped
        callback().syncRt_ = next;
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
    runSync(in, out, frames, timelineBefore, epochBefore, callback().syncPlayed_);
    callback().syncDevice_ += frames;
    // The last line, after the audition and LTC and before the hardware MIDI
    // lead's delay (~InCycle): a NaN or infinity reaches neither the device
    // nor that delay's history.
    if (const auto n = detail::scrubNonFinite(out, start_.deviceOutputs_, frames))
        shared_.counters.deadlines_->scrubbed(n);
}

void Engine::cycleTransport(const float* const* in, float* const* out,
                            std::uint32_t frames) SUPPLE_RT {
    // A concurrent write leaves this cycle on the last complete request.
    auto& xport = callback().xport_;
    if (shared_.xport.xportSeq_.load(std::memory_order_acquire) != xport.sequence)
        readTransport(xport, kAudioTransportTries);
    if (xport.countSeq != callback().countSeen_) {
        callback().countSeen_ = xport.countSeq;
        callback().countLeft_ = xport.countFrames;
        callback().countPos_ = 0;
    }
    shared_.count.counting_.store(callback().countLeft_ > 0, std::memory_order_relaxed);
    if (callback().countLeft_ > 0) {
        // The count holds the transport for its part of this cycle (heard as
        // stopped, plus the clicks); the rest of the cycle plays.
        const auto k =
            static_cast<std::uint32_t>(std::min<std::int64_t>(callback().countLeft_, frames));
        callback().countHold_ = true;
        cycleBody(in, out, k, 0);
        callback().countHold_ = false;
        countClicks(out, k);
        callback().countLeft_ -= k;
        if (k < frames) {
            std::array<const float*, 64> inAt{};
            for (std::uint32_t c = 0; c < start_.deviceInputs_ && c < inAt.size(); ++c)
                inAt[c] = in && in[c] ? in[c] + k : nullptr;
            const auto outAt = advanced(out, k);
            cycleBody(in ? inAt.data() : nullptr, outAt.data(), frames - k, k);
        }
        shared_.count.counting_.store(callback().countLeft_ > 0, std::memory_order_relaxed);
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
    detail::SyncRuntime* rt = callback().syncRt_;
    if (!rt) return;
    const double rate = start_.deviceRate_.load(std::memory_order_relaxed);
    const double after = shared_.played.rtTimeline_.load(std::memory_order_relaxed);
    const auto epochAfter = shared_.played.timelineEpoch_.load(std::memory_order_acquire);
    // The timeline is published only for a cycle that played.
    const bool playing =
        callback().xport_.want && !shared_.count.counting_.load(std::memory_order_relaxed) &&
        epochAfter == callback().rtEpoch_ && (after != timelineBefore || epochAfter != epochBefore);
    double before = timelineBefore;
    // A loop wrap inside the cycle: the timeline ran from `before` to the
    // loop's end, then from its start to `after`.
    const bool wrapped = playing && playingBefore && epochAfter == epochBefore && after < before &&
                         callback().loopC_.active() &&
                         before <= static_cast<double>(callback().loopC_.end) &&
                         after >= static_cast<double>(callback().loopC_.start);
    if (!wrapped && (!playingBefore || epochAfter != epochBefore || !(after >= before)))
        before = after - static_cast<double>(frames);  // a start or seek
    detail::SyncCycle c;
    c.in = in;
    c.inputs = start_.deviceInputs_;
    c.out = out;
    c.outputs = start_.deviceOutputs_;
    c.frames = frames;
    if (start_.midiSource_) c.midi = start_.midiSource_->syncMidi();
    c.device = callback().syncDevice_;
    c.playing = playing;
    c.timelineStart = playing ? before / rate : after / rate;
    c.timelineEnd = after / rate;
    c.wrapped = wrapped;
    c.loopActive = callback().loopC_.active();
    c.loopStart = static_cast<double>(callback().loopC_.start) / rate;
    c.loopEnd = static_cast<double>(callback().loopC_.end) / rate;
    c.planLatency = shared_.sync.syncPlanLatency_.load(std::memory_order_relaxed);
    c.audioLead = shared_.sync.syncAudioLead_.load(std::memory_order_relaxed);
    c.outputLatency = shared_.sync.syncOutputLatency_.load(std::memory_order_relaxed);
    c.inputLatency = shared_.sync.syncInputLatency_.load(std::memory_order_relaxed);
    const detail::Plan* p =
        start_.ring_ ? exec(Executor::Live).plan_ : exec(Executor::Callback).plan_;
    c.timeMap = p ? p->timeMap.get() : nullptr;
    c.midiOut = start_.midiSource_;
    c.outSent = shared_.sync.syncOutSent_.data();
    c.outDropped = shared_.sync.syncOutDropped_.data();
    callback().syncPlayed_ = playing;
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
    if (!control().backend_ || !shared_.sync.syncAdopted_.load(std::memory_order_acquire))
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
    auto rt = detail::SyncRuntime::create(control().syncConfig_, start_.config_.sampleRate,
                                          ++control().syncRuntimeIds_);
    if (!rt) return std::move(rt).error();
    shared_.sync.syncNext_.store(rt->get(), std::memory_order_release);
    control().syncRuntimes_.push_back(std::move(*rt));
    return {};
}

Status Engine::setSync(const SyncConfig& config) {
    if (config == control().syncConfig_) return {};
    // The plan changes when listening starts or stops, or the rate path does.
    const bool planChanged = config.listens() != control().syncConfig_.listens() ||
                             config.chases() != control().syncConfig_.chases();
    const bool sameRuntime = config.sameRuntime(control().syncConfig_);
    control().syncConfig_ = config;
    if (!config.chases()) control().syncScale_ = 1.0;
    if (!control().backend_) return {};
    if (sameRuntime && !control().syncRuntimes_.empty() &&
        control().syncRuntimes_.back().get() ==
            shared_.sync.syncNext_.load(std::memory_order_acquire))
        control().syncRuntimes_.back()->adjust(config);  // the receivers keep what they know
    else
        SUPPLE_TRY(startSync());
    if (planChanged && control().latest_) {
        const auto dir = control().plans_.empty() ? std::filesystem::path{}
                                                  : control().plans_.back()->projectDir;
        const auto session = control().latest_;
        SUPPLE_TRY(load(*session, dir));
    }
    return {};
}

// Each callback's device control messages, once, for MIDI learn (ADR-0027).
void Engine::pushControlMidi() SUPPLE_RT {
    if (!start_.midiSource_) return;
    bool changed = false;
    for (const MidiInputEvent& e : callback().deviceMidi_) {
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
    ExecutorState& cx = exec(Executor::Callback);  // in-callback: every node
    if (shared_.shutdown.shutdownRequested_.load(std::memory_order_acquire)) {
        // Stopping: this executor starts no plug-in again, neither a refused
        // one's retry nor a newer plan's, which the final callback and stop()
        // would then leave processing with no owner, so that an engine
        // restarted on this pool could never claim it.
        if (!shared_.shutdown.shutDown_.load()) {
            detail::adoptRackModules(cx.plan_ ? &cx.plan_->modules : nullptr, nullptr,
                                     &cx.processing_);
            for (host::Instance* inst : cx.processing_) {
                inst->stopProcessing();
                inst->setOwner(nullptr);
            }
            cx.processing_.clear();
            cx.playing_ = false;
            shared_.shutdown.shutDown_.store(true);
        }
        silence(out, 0, frames);
        shared_.played.reportedPlaying_.store(false);
        shared_.played.cycles_.fetch_add(1, std::memory_order_release);
        return;
    }
    const TransportSnapshot& xport = callback().xport_;
    const auto handEpoch = xport.epoch;
    detail::Plan* plan = cx.plan_;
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
    if (plan != cx.plan_)
        adopt(cx, plan,
              {.executor = Executor::Callback,
               .epoch = callback().rtEpoch_,
               .stream = shared_.played.rtStream_.load(std::memory_order_relaxed)});
    const bool newEpoch = xport.epoch != callback().rtEpoch_;
    callback().loopC_ = xport.loop;
    if (newEpoch) {
        // A new epoch (a seek always is one: writeTransport moves the epoch
        // with every seek sequence). A seek goes to its sample; one without
        // (a pause, a loop change) starts afresh where it is, as the
        // anticipative engine's executors start every epoch (the renderer's
        // relocate, liveRender) and as its replay does: the racks restart
        // their modules and the modulation its run, held voices end, a live
        // Notes feed's gate starts over (review round 215 F-B1: the
        // in-callback executor once kept them across a loop change while
        // playing, and across a pause and play with no block between,
        // classes C, G and H of the launch sequence test).
        if (xport.seekSeq != cx.seekSeen_) callback().clickAge_ = -1;
        smoothCut();  // what it plays next does not continue what it played
        // (a) Where the epoch it leaves stopped being heard (ADR-0097, dated
        // 2026-11-26): everything it processed there was handed to the
        // device. It runs every node, so it leaves for both classes.
        const std::int64_t heard =
            shared_.played.rtPosEpoch_.load(std::memory_order_relaxed) == callback().rtEpoch_
                ? shared_.played.rtStream_.load()
                : 0;
        leaveEpoch(cx, xport,
                   {.executor = Executor::Callback,
                    .left = callback().rtEpoch_,
                    .heard = heard,
                    .heardAt = cx.pos_});
    }
    if (const bool want = wantNow(); want != cx.playing_) {
        // A pause always resets at the epoch boundary. Only starting a
        // count-in during playback can stop this executor without one.
        if (!newEpoch && callback().countHold_) resetOwned(cx);
        transition(cx, want);
    }
    if (plan) {
        startFree(cx.processing_, &plan->instances, &cx.processing_);  // any refused, retried
        // For monitored inputs (audio and MIDI).
        plan->deviceIn = in;
        plan->deviceInChannels = start_.deviceInputs_;
        plan->deviceRecording = shared_.recording.recorder_.load() != nullptr;
        plan->deviceMidi = callback().deviceMidi_;
        plan->deviceMidiOffset = midiBase;
    }
    // A callback longer than the plan's block does not fit its buffers: it
    // plays silent, counted apart from process errors.
    const bool fits = !plan || frames <= plan->block;
    if (!fits) shared_.counters.deadlines_->oversize();
    if (plan && !cx.playing_ && !shared_.shutdown.shutDown_.load() && fits) {
        // Stopped: plugins keep running (monitored input is heard, editors
        // answer, a sampler loads what its editor picked: it does so only in
        // process()), nothing plays.
        const auto patchSequence = shared_.handoff.patchSeq_.load(std::memory_order_acquire);
        if (detail::processCallbackBlock(
                shared_.handoff.liveWorkersReady_.load(std::memory_order_acquire), *plan, cx.pos_,
                frames, false, false, &cx.processing_)) {
            start_.hardwareMidi_->collect(*plan, cx.pos_, frames, midiBase, false,
                                          callback().rtEpoch_);
            publishPluginOutputs(*plan, false, callback().rtEpoch_, cx.pos_,
                                 shared_.played.rtStream_.load(), patchSequence);
            writeDevice(*plan, out, 0, frames);
            smoothDevice(plan, out, 0, frames, 0);  // stopped: no program plays
            // Metering (P5.3c): monitored input is heard as it is produced —
            // there is no play position ahead of it to wait for.
            if (shared_.outputs.meters_)
                pushMeters(*shared_.outputs.meters_, *plan, plan->meterNodes, callback().rtEpoch_,
                           shared_.played.rtStream_.load(std::memory_order_relaxed), frames, false);
        } else {
            shared_.counters.processErrors_.fetch_add(1);
            silence(out, 0, frames);
            smoothDrop();
        }
        releaseQuarantined(cx);
        shared_.played.reportedPos_.store(cx.pos_);
        shared_.played.reportedPlaying_.store(false);
        shared_.played.cycles_.fetch_add(1, std::memory_order_release);
        return;
    }
    const bool run = plan && cx.playing_ && !shared_.shutdown.shutDown_.load() && fits;
    bool ok = run;
    std::array<const float*, 64> inAt{};
    // The callback's meter stream (P5.3c): the frames it has played in
    // rtEpoch_. It is the only writer here, so a plain local then one store.
    std::int64_t meterStream = shared_.played.rtStream_.load(std::memory_order_relaxed);
    for (std::uint32_t done = 0; ok && done < frames;) {
        std::uint32_t k = detail::rateUntil(*plan, cx.pos_, frames - done, callback().loopC_,
                                            NodeClass::All);  // split at a loop wrap
        k = launchesAt(*plan, NodeClass::All, callback().rtEpoch_, meterStream, k,
                       Side::Callback);  // and at a launch
        for (std::uint32_t c = 0; c < start_.deviceInputs_ && c < inAt.size(); ++c)
            inAt[c] = in && in[c] ? in[c] + done : nullptr;
        const float* const* ins = in ? inAt.data() : nullptr;
        plan->deviceIn = ins;  // monitored input for this part of the cycle
        plan->deviceMidiOffset = midiBase + done;
        const auto patchSequence = shared_.handoff.patchSeq_.load(std::memory_order_acquire);
        if (!detail::processCallbackBlock(
                shared_.handoff.liveWorkersReady_.load(std::memory_order_acquire), *plan, cx.pos_,
                k, true, false, &cx.processing_, &callback().loopC_)) {
            ok = false;
            break;
        }
        start_.hardwareMidi_->collect(*plan, cx.pos_, k, midiBase + done, true,
                                      callback().rtEpoch_);
        publishPluginOutputs(*plan, false, callback().rtEpoch_, cx.pos_, meterStream,
                             patchSequence);
        writeDevice(*plan, out, done, k);
        smoothDevice(plan, out, done, k, k);  // before the clicks
        addClicks(*plan, out, done, cx.pos_, k);
        if (detail::Recorder* r = shared_.recording.recorder_.load()) {
            const auto timeline =
                static_cast<std::int64_t>(std::llround(plan->rateSample(cx.pos_)));
            r->capture(ins, start_.deviceInputs_, k, timeline, plan->processedInputs);
            r->captureMidi(plan->deviceMidi, midiBase + done, k, timeline);
            captureRoutedMidi(*r, *plan, k);
        }
        // Metering (P5.3c): no anticipation here, so the callback renders and
        // plays in step; its own stream is the position a reader aligns to.
        if (shared_.outputs.meters_)
            pushMeters(*shared_.outputs.meters_, *plan, plan->meterNodes, callback().rtEpoch_,
                       meterStream, k, false);
        meterStream += k;
        const auto next =
            plan->rateEnabled ? cx.pos_ + k : callback().loopC_.next(cx.pos_, cx.pos_ + k);
        if (detail::rateWrapped(*plan, cx.pos_, cx.pos_ + k, callback().loopC_, false))
            detail::wrapTo(*plan, next, NodeClass::All);
        cx.pos_ = next;
        done += k;
    }
    if (!ok) {
        if (run) shared_.counters.processErrors_.fetch_add(1);
        silence(out, 0, frames);
        smoothDrop();  // the parts it shaped before the failure are silent too
    }
    if (run) releaseQuarantined(cx);
    if (ok && run) {
        shared_.played.rtPos_.store(cx.pos_, std::memory_order_relaxed);
        shared_.played.rtStream_.store(meterStream);
        shared_.played.rtPosEpoch_.store(callback().rtEpoch_, std::memory_order_release);
    }
    if (plan && ok && run) {
        shared_.played.rtTimeline_.store(plan->rateSample(cx.pos_), std::memory_order_relaxed);
        shared_.played.effectivePlayrate_.store(
            plan->rateEnabled ? plan->timelines[0]->rate(cx.pos_ - 1 - plan->outputLatency -
                                                         plan->rateBackendLatency)
                              : 1.,
            std::memory_order_relaxed);
        shared_.played.timelineEpoch_.store(callback().rtEpoch_, std::memory_order_release);
        publishRateClock(*plan, cx.pos_, meterStream, callback().rtEpoch_, false);
    }
    shared_.played.reportedPos_.store(cx.pos_);
    shared_.played.reportedPlaying_.store(cx.playing_);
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

void Engine::smoothDevice(const detail::Plan* p, float* const* out, std::uint32_t offset,
                          std::uint32_t k, std::uint32_t valid) SUPPLE_RT {
    callback().smoother_->apply(out, start_.deviceOutputs_, offset, k, valid,
                                p ? p->monitoredOutputs : 0,
                                start_.deviceRate_.load(std::memory_order_relaxed));
}

void Engine::smoothCut() SUPPLE_RT { callback().smoother_->cut(); }

void Engine::smoothDrop() SUPPLE_RT {
    callback().smoother_->drop(start_.deviceOutputs_,
                               start_.deviceRate_.load(std::memory_order_relaxed));
}

std::array<float*, 64> Engine::advanced(float* const* out, std::uint32_t by) const SUPPLE_RT {
    std::array<float*, 64> at{};
    for (std::uint32_t c = 0; c < start_.deviceOutputs_; ++c) at[c] = out[c] + by;
    return at;
}

Engine::Pulled Engine::pullAhead(float* const* out, std::uint32_t frames) SUPPLE_RT {
    ExecutorState& lx = exec(Executor::Live);
    std::int64_t first = kNothingPlayed, firstStream = 0;
    const std::uint64_t e = callback().rtEpoch_;  // anticipativeCycle took it with its loop
    if (start_.options_.benchProbe && callback().rtPrimed_ && wantNow() &&
        shared_.rendered.epochDone_.load(std::memory_order_acquire) == e)
        start_.options_.benchProbe->observeAhead(
            shared_.rendered.renderedStream_.load(std::memory_order_acquire) - playedStream(e));
    detail::ChunkRing& ring =
        lx.plan_ && lx.plan_->rateOutput ? *lx.plan_->rateOutput : *start_.ring_;
    while (const detail::Chunk* c = ring.front()) {  // flushed by a seek or pause
        if (c->epoch >= e) break;
        ring.pop();
        callback().rtOffset_ = 0;
    }
    if (lx.plan_)  // a recorded master's ring flushes with it (ADR-0057)
        for (const auto& record : lx.plan_->recordRings) record->dropBefore(e);
    // Pre-roll: time holds still. After a miss it holds again until the
    // renderer is a pre-roll ahead (rtReprime_), so that playback does not
    // resume a few frames at a time, and each cycle it holds is a miss too.
    // That hold is bounded (a pre-roll's worth of device frames, then it
    // plays what there is): the renderer may be waiting for what it has
    // rendered to be played.
    const bool reprime = callback().rtPrimed_ && callback().rtReprime_ > 0;
    if ((!callback().rtPrimed_ || reprime) && !primeReady(e, frames)) {
        silence(out, 0, frames);
        if (reprime) {
            callback().rtReprime_ = std::max<std::int64_t>(0, callback().rtReprime_ - frames);
            if (callback().xport_.want)  // the play request with this cycle's epoch
                shared_.counters.misses_.fetch_add(1, std::memory_order_relaxed);
        }
        return {kNothingPlayed, 0, 0, false};
    }
    callback().rtReprime_ = 0;
    std::uint32_t done = 0;
    while (done < frames) {
        const detail::Chunk* c = ring.front();
        if (!c || c->epoch != e) break;
        bool wrapped = c->start + callback().rtOffset_ != first + done;
        if (done > 0 && lx.plan_ && lx.plan_->rateEnabled) {
            const auto& clock = *lx.plan_->timelines[1];
            wrapped |= clock.cycle(clock.phase(c->start + callback().rtOffset_)) !=
                       clock.cycle(clock.phase(first));
        }
        if (done > 0 && wrapped) {
            // Primed: the cycle's rest after the wrap is not pre-roll again
            // (review round 96, S1).
            callback().rtPrimed_ = true;
            return {first, done, firstStream, true};
        }
        const std::uint32_t take = std::min(frames - done, c->frames - callback().rtOffset_);
        if (first == kNothingPlayed) {
            first = c->start + callback().rtOffset_;
            firstStream = c->stream + callback().rtOffset_;
        }
        for (std::uint32_t ch = 0; ch < start_.deviceOutputs_; ++ch) {
            if (ch < c->width())
                std::copy_n(c->channel(ch) + callback().rtOffset_, take, out[ch] + done);
            else
                std::fill_n(out[ch] + done, take, 0.0f);
        }
        done += take;
        callback().rtOffset_ += take;
        const auto pos = c->start + callback().rtOffset_;
        const auto stream = c->stream + callback().rtOffset_;
        const double timeline =
            c->timeline.empty() ? double(pos) : c->timeline[callback().rtOffset_];
        double rate = c->rates.empty() ? 1. : c->rates[callback().rtOffset_ - 1];
        if (c->stream == 0) callback().rateEpochStart_ = double(c->start);
        if (lx.plan_ && lx.plan_->rateEnabled) {
            detail::prepareRateWindow(*lx.plan_, pos, 1, NodeClass::Live, &callback().loopC_);
            rate = lx.plan_->timelines[1]->rate(pos - 1 - lx.plan_->outputLatency -
                                                lx.plan_->rateBackendLatency);
        }
        if (lx.plan_) publishRateClock(*lx.plan_, pos, stream, e, true);
        if (callback().rtOffset_ == c->frames) {
            ring.pop();
            callback().rtOffset_ = 0;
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
    if (done > 0) callback().rtPrimed_ = true;
    if (done < frames) {
        silence(out, done, frames - done);
        if (callback().rtPrimed_ && callback().xport_.want) {
            shared_.counters.misses_.fetch_add(1, std::memory_order_relaxed);
            callback().rtReprime_ = prerollFrames(frames);  // re-prime before playing on
        }
    }
    return {first, done, firstStream, false};
}

bool Engine::primeReady(std::uint64_t epoch, std::uint32_t frames) const SUPPLE_RT {
    const ExecutorState& lx = exec(Executor::Live);
    if (shared_.rendered.epochDone_.load(std::memory_order_acquire) != epoch) return false;
    if (shared_.rendered.renderedStream_.load(std::memory_order_acquire) - playedStream(epoch) >=
        prerollFrames(frames))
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
    const detail::Plan* p = lx.plan_;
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

std::int64_t Engine::prerollFrames(std::uint32_t frames) const SUPPLE_RT {
    const std::int64_t want =
        std::max<std::int64_t>({start_.options_.renderBlock, frames,
                                shared_.rendered.primePeriod_.load(std::memory_order_relaxed)});
    return std::min(want, shared_.rendered.primeAhead_.load(std::memory_order_acquire));
}

// --- device timing (main thread) -----------------------------------------------------------

void Engine::takeDevice(const BackendStatus& device, bool starting) {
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

bool Engine::deviceLatencyMoved() {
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

std::int64_t Engine::horizonFor(std::uint32_t period) const {
    const auto block = static_cast<std::int64_t>(start_.options_.renderBlock);
    // A backend may run a period's blocks back to back (JACK splits a period
    // larger than the engine's block into callbacks that come at once): the
    // period must be rendered as it begins, and the block in progress.
    const auto burst = static_cast<std::int64_t>(std::max(period, start_.config_.blockSize));
    return std::max({2 * block, burst + block,
                     static_cast<std::int64_t>(start_.options_.renderAheadMs / 1000.0 *
                                               start_.config_.sampleRate)});
}

std::size_t Engine::ringChunks(std::uint32_t quantum) const {
    // Two more than the room: the chunk the callback is part way through,
    // and the one the renderer may start while just short of the horizon.
    return static_cast<std::size_t>((start_.roomFrames_ + quantum - 1) / quantum) + 2;
}

void Engine::setHorizon(std::uint32_t period) {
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

void Engine::adopt(ExecutorState& x, detail::Plan* next, const AdoptArgs& args) SUPPLE_RT {
    detail::Plan* const previous = adoptSwap(x, next, args);
    if (next) adoptSettle(x, *next, previous, args);
}

detail::Plan* Engine::adoptSwap(ExecutorState& x, detail::Plan* next,
                                const AdoptArgs& args) SUPPLE_RT {
    assert(&x == &exec_[static_cast<std::size_t>(args.executor)]);
    const NodeClass cls = nodeClass(args.executor);
    detail::Plan* const previous = x.plan_;
    // The renderer's carry continues into the live share only while playing,
    // from a plan of the same kind: two unity plans, or two rate plans
    // adopted at their prepared boundary without a seek (rateAdoption is
    // Ready only at stream == handAt, where rateHandDevice is this renderer's
    // own device position, so x.pos_ below stays put). Between unity and rate
    // the device coordinate changes.
    const bool continuable =
        args.handsOff() && previous && next && previous->rateEnabled == next->rateEnabled &&
        x.playing_ &&
        (!next->rateEnabled || (next->rateSeekSequence == 0 && x.stream_ == next->handAt &&
                                x.pos_ == next->rateHandDevice));
    // (a) Carry what this executor ran of the old plan.
    if (previous && next && (!args.splitOnly() || next->split)) {
        if (args.hearsDevice()) detail::carryLiveNotes(*previous, *next, cls == NodeClass::Live);
        // Only this executor knows the loop it will apply at the first
        // window. A different transport epoch invalidates that prediction.
        const LoopRange* loop = nullptr;
        if (args.epoch == next->handEpoch)
            loop = args.executor == Executor::Renderer ? &x.loop_ : &callback().loopC_;
        detail::carryRateSources(*previous, *next, cls, loop);
        detail::carryMix(*previous, *next, cls);
        // A node moving into the live region: the callback may continue it
        // from the handoff, where this renderer stopped, with its voices,
        // delay lines, console state and plug-in state (not reset). Its share
        // of `next` is untouched until the handoff is published (adoptSettle).
        if (continuable) detail::carryMix(*previous, *next, NodeClass::Live, NodeClass::Rendered);
    }
    if (next && args.handsOff()) next->handContinuable = next->liveCarried = continuable;
    // (b) Its rack modules, then its share of the instances.
    detail::adoptRackModules(previous ? &ownModules(*previous, cls) : nullptr,
                             next ? &ownModules(*next, cls) : nullptr, &x.processing_);
    adoptShare(x.processing_, next ? &ownInstances(*next, cls) : nullptr, &x.processing_,
               continuable ? &next->liveInstances : nullptr);
    // (c) The swap and the rate hand position.
    x.plan_ = next;
    if (next && args.takesRateHand() && next->rateEnabled) x.pos_ = next->rateHandDevice;
    if (next && args.executor == Executor::Live)
        start_.hardwareMidi_->collect(*next, x.pos_, 0, 0, wantNow(), callback().rtEpoch_);
    return previous;
}

void Engine::adoptSettle(ExecutorState& x, detail::Plan& next, detail::Plan* previous,
                         const AdoptArgs& args) SUPPLE_RT {
    // (d) Locate at the continuation, or leave it to the region's first block.
    if (args.executor == Executor::Callback) {
        detail::locate(next, x.pos_, false);  // every node
    } else if (args.handsOff()) {
        detail::locateClass(next, x.pos_, false, false);
        // The plan's hand position: a rate plan's was prepared (handAt);
        // a unity plan hands over where this renderer is.
        if (next.rateEnabled) {
            if (!x.playing_) x.stream_ = next.handAt;
        } else {
            next.handAt = x.stream_;  // unity handoff, renderer -> callback only
            next.handEpoch = args.epoch;
        }
        if (args.queuedRate) shared_.handoff.ratePlanRequests_.consume();
    } else if (next.split) {
        if (previous && previous->split && x.ready_) {
            detail::locateClass(next, x.pos_, true, false);  // continue at the switch position
            // Nodes joining the live region continue only from an exact
            // handoff; otherwise what the renderer carried (or left in the
            // instance) belongs elsewhere in time: they start afresh.
            if (!args.continuous)
                for (detail::Node& n : next.nodes) {
                    if (!n.live) continue;
                    const bool joined = std::none_of(
                        previous->nodes.begin(), previous->nodes.end(),
                        [&](const detail::Node& old) { return old.id == n.id && old.live; });
                    if (joined) restartJoined(next, n, x.pos_, &x.processing_);
                }
        } else {
            x.ready_ = false;  // entering the live mode: liveRender takes the position
            // Taken over at the handoff while playing, the renderer's nodes
            // continue with the state it carried (adoptSwap): held notes play
            // on. Otherwise (the first plan, stopped, a seek) the live nodes
            // start afresh.
            x.entered_ = args.continuous;
            if (!args.continuous) {
                for (detail::Node& n : next.nodes)  // (not continuous: carry no dry signal)
                    if (n.live)
                        detail::forEachStage(
                            n, [](detail::Stage& st) { st.preserveDryOnLocate = false; });
                // Let liveRender monitor at the old position while placement
                // is pending. Reset only when the new position is known.
                if (shared_.rendered.epochDone_.load(std::memory_order_acquire) <
                    callback().rtEpoch_)
                    detail::locateClass(next, x.pos_, true, false);
            }
        }
    }
    // (e) Its acknowledgements: the live region's class moves, judged on its
    // old plan (the nodes it carried are the callback's own), then the
    // returns; the renderer's before the callback can see the plan. (Only a
    // carry marks a return, carryLaunch, so a first plan has none.)
    if (args.executor == Executor::Live && previous)
        ackClassMoves(*previous, args.skipped, next, next.liveCarried, args.epoch, args.stream);
    ackReturns(next, args.returnsOf(), args.handsOff() ? Side::Renderer : Side::Callback,
               args.epoch, args.handsOff() ? x.stream_ : args.stream);
    // (f) Publish its generation. The renderer queues the plan for the
    // callback before it reports the adoption, so a caller of awaitPlan()
    // knows the callback's next cycle takes it.
    if (args.handsOff()) {
        shared_.handoff.planHandoffs_.push(&next);  // space checked before adoption
        shared_.handoff.stoppedGen_.store(next.generation, std::memory_order_release);
        shared_.handoff.handPlan_.store(&next, std::memory_order_release);
        notifyMain();
    } else if (args.executor == Executor::Callback) {
        shared_.handoff.stoppedGen_.store(next.generation, std::memory_order_release);
    } else {
        shared_.handoff.callbackGen_.store(next.generation, std::memory_order_release);
    }
}

void Engine::leaveEpoch(ExecutorState& x, const TransportSnapshot& t,
                        const LeaveArgs& args) SUPPLE_RT {
    assert(&x == &exec_[static_cast<std::size_t>(args.executor)]);
    const NodeClass cls = nodeClass(args.executor);
    // (b) The leave bookkeeping.
    if (args.executor == Executor::Renderer && render().launchLeavePending_ != UINT64_MAX) {
        // Still waiting for an earlier leave's verdicts: it applied nothing
        // since, so its records are that epoch's (settled first). It left
        // this one too, having applied nothing there (round 205 F3); the
        // late span moves on to the epoch it goes on in, once it renders
        // there before the leave settles (launchesAt; round 209).
        markLeft(kRendererBit, args.left, t.epoch);
        render().launchLeaveUndos_ = true;  // marked as before, whatever it left behind
    } else if (args.heard) {
        // The slots' verdicts (the callback's), written before the end is
        // published (a renderer settling by it reads them), then what it
        // applied there and was not heard goes back, here at the leave
        // (round 203 F1).
        leaveLaunchEpoch(args.mask(), x.plan_, args.left, *args.heard, args.judges(), t.epoch);
        if (args.judges()) noteHeardEnd(args.left, t.epoch, *args.heard);
        shared_.launch.launchLeftEpoch_[args.side()] = args.left;
        shared_.launch.launchLeftEnd_[args.side()] = *args.heard;
        if (x.plan_) takeBackNodes(*x.plan_, cls, args.left, *args.heard);
        markLeft(args.mask(), args.left, t.epoch);
    } else {
        render().launchLeavePending_ = args.left;
        // What it renders before the leave settles may still hold a switch
        // that was not heard: a capture over those frames is not as heard
        // (marked as it renders them, launchesAt: a leave that settles first,
        // as at a play start the renderer holds for, renders none; round 209).
        render().launchLeaveUndos_ = args.undos;
        shared_.testHooks.rendererLeavePendingForTests_.store(true, std::memory_order_release);
    }
    // (c) Relocate: to the seek's sample, or where the listener is. The
    // live region places itself once the renderer has placed the epoch
    // (liveRender, afresh: locateClass and resetOwned at the heard
    // position); until then its position is the old epoch's.
    if (args.defersRelocation()) {
        x.ready_ = x.entered_ = false;  // a new epoch: the live region starts afresh
    } else {
        if (t.seekSeq != x.seekSeen_) {
            x.seekSeen_ = t.seekSeq;
            x.pos_ = t.seekSample;
        } else {
            x.pos_ = args.heardAt;
        }
        if (x.plan_) {
            locateOwn(*x.plan_, x.pos_, cls);
            resetOwned(x);
        }
    }
    // (d) Publish the epoch it entered.
    if (args.executor == Executor::Renderer) {
        shared_.rendered.rendererLaunchHeld_.store(
            false, std::memory_order_release);  // re-decided from here
        x.epochStart_ = x.pos_;
        shared_.rendered.epochStart_.store(x.pos_);
        x.stream_ = 0;
        shared_.rendered.renderedStream_.store(0, std::memory_order_release);
        x.loop_ = t.loop;
        shared_.rendered.epochDone_.store(t.epoch, std::memory_order_release);
    } else if (args.executor == Executor::Callback) {
        // Its meter coordinates (P5.3c). With no anticipation it is both
        // renderer and player, so what it processes is what is heard; the
        // anticipative path keeps these in pullAhead/liveRender.
        callback().rtEpoch_ = t.epoch;
        callback().rateEpochStart_ = double(x.pos_);
        shared_.played.rtStream_.store(0, std::memory_order_relaxed);
        // Its position with it: stopped, nothing else stores it, so a play
        // start's launch clock (launchClock) read the last position played
        // before the stop, and a capture switched on before the first cycle
        // began there (fault E, seed 4); and the reported one, which
        // transport() reads once the epoch is taken (callbackPosition), so a
        // launch or capture made during this cycle does not take the position
        // before a stopped seek (round 216 F-C1).
        shared_.played.rtPos_.store(x.pos_, std::memory_order_relaxed);
        shared_.played.reportedPos_.store(x.pos_);
        shared_.played.rtPosEpoch_.store(callback().rtEpoch_, std::memory_order_release);
        if (auto* const hook = shared_.testHooks.epochTakenForTests_) {
#if SUPPLE_ENGINE_OWNER_CHECKS
            // A main thread acting during this cycle: none is inside cycle().
            const std::thread::id self = owners_.cycle.exchange({}, std::memory_order_relaxed);
            hook(shared_.testHooks.epochTakenContext_);
            owners_.cycle.store(self, std::memory_order_relaxed);
#else
            hook(shared_.testHooks.epochTakenContext_);
#endif
        }
    } else {
        callback().rtEpoch_ = t.epoch;
        callback().rtOffset_ = 0;
        callback().rtPrimed_ = false;
        callback().rtReprime_ = 0;   // its pre-roll is no miss
        callback().loopC_ = t.loop;  // the renderer takes the loop with the epoch too
        shared_.played.rtEpochSeen_.store(callback().rtEpoch_, std::memory_order_release);
        wakeRenderer();
        notifyMain();
    }
}

void Engine::transition(ExecutorState& x, bool want) SUPPLE_RT {
    x.playing_ = want;
    // Its non-live nodes: on the in-callback executor, which runs every
    // node, the rendered class (monitored strips play on); the renderer owns
    // nothing else.
    if (want && x.plan_) {
        detail::locateClass(*x.plan_, x.pos_, false);
        resetOwned(x, &x == &exec_[std::size_t(Executor::Callback)] ? NodeClass::Rendered
                                                                    : NodeClass::All);
    }
}

void Engine::anticipativeCycle(const float* const* in, float* const* out, std::uint32_t frames,
                               std::uint32_t midiBase) SUPPLE_RT {
    ExecutorState& lx = exec(Executor::Live);
    // The epoch cycleTransport read with the play request (a write in
    // progress: the one before, until a later cycle reads it whole).
    if (const TransportSnapshot& xport = callback().xport_; xport.epoch != callback().rtEpoch_) {
        if (callback().clickSeekSeen_ != xport.seekSeq) {
            callback().clickAge_ = -1;
            callback().clickSeekSeen_ = xport.seekSeq;
        }
        smoothCut();  // what it plays next does not continue what it played
        // (a) Where the epoch it leaves stopped being heard: what it
        // consumed of it (ADR-0097, dated 2026-11-26), before it plays
        // anything newer. The live region has no start/stop of its own: it
        // plays on through a start, and a pause's new epoch resets it once,
        // where liveRender relocates it.
        leaveEpoch(lx, xport,
                   {.executor = Executor::Live,
                    .left = callback().rtEpoch_,
                    .heard = playedStream(callback().rtEpoch_)});
    }
    const std::uint64_t e = callback().rtEpoch_;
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
                callback().classBase_ = hand;
                shared_.handoff.planHandoffs_.consume();
                continue;
            }
            if (hand->handEpoch > e) break;
            const auto here =
                lx.plan_ && lx.plan_->split && lx.ready_ ? lx.stream_ : playedStream(e);
            if (oldEpoch || !playing || here >= hand->handAt) {
                // Exactly at the handoff, playing, in its epoch: the renderer's
                // carried state is the callback's here (adopt()).
                const AdoptArgs args{
                    .executor = Executor::Live,
                    .epoch = e,
                    .stream = here,
                    .skipped = callback().classBase_,
                    .continuous =
                        !oldEpoch && playing && hand->handContinuable && here == hand->handAt,
                };
                callback().classBase_ = nullptr;
                adopt(lx, hand, args);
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
        if (lx.plan_ && lx.plan_->split) {
            k = liveRender(ins, outAt.data(), k, midiBase + done);
        } else if (callback().countHold_) {  // counting in: the rendered audio waits
            silence(outAt.data(), 0, k);
            smoothDevice(lx.plan_, outAt.data(), 0, k, 0);
        } else {
            // Nothing runs here, but the launch queue still hears from the
            // callback: its horizon, and that it has nothing of an applied
            // launch (else the slot would never be free again).
            if (playing && lx.plan_)
                (void)launchesAt(*lx.plan_, NodeClass::Live, e, playedStream(e), k, Side::Callback);
            const Pulled played = pullAhead(outAt.data(), k);
            if (played.wrapped) k = played.frames;  // the rest continues at the loop start
            // What it played is program audio, the rest pre-roll or a gap.
            smoothDevice(lx.plan_, outAt.data(), 0, k, played.frames);
            if (played.first != kNothingPlayed && lx.plan_)
                addClicks(*lx.plan_, outAt.data(), 0, played.first, played.frames);
            if (lx.plan_ && played.first != kNothingPlayed)
                pullRecordTaps(*lx.plan_, e, played.stream, played.frames);
            // Only input that went with played audio is recorded; what came
            // during a dropout had no timeline position and counts as lost.
            if (detail::Recorder* r = shared_.recording.recorder_.load()) {
                if (played.first != kNothingPlayed) {
                    const auto timeline = lx.plan_ ? static_cast<std::int64_t>(std::llround(
                                                         lx.plan_->rateSample(played.first, true)))
                                                   : played.first;
                    r->capture(ins, inputs, played.frames, timeline,
                               lx.plan_ ? std::span<const detail::ProcessedInput>(
                                              lx.plan_->processedInputs)
                                        : std::span<const detail::ProcessedInput>());
                    r->captureMidi(callback().deviceMidi_, midiBase + done, played.frames,
                                   timeline);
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
    ExecutorState& lx = exec(Executor::Live);
    detail::Plan& p = *lx.plan_;
    if (k > p.block) {  // as in the in-callback executor (cycleBody): silent, time holds
        shared_.counters.deadlines_->oversize();
        silence(out, 0, k);
        smoothDrop();
        return k;
    }
    callback().rtReprime_ = 0;  // pullAhead's alone: the split clock never holds for it
    const void* self = &lx.processing_;
    // While the renderer places a seek or pause, process monitored input
    // as on a stopped transport. Hold position and leave playback, capture
    // and clicks idle. An exact handoff must preserve the renderer's state.
    bool placing = false;
    if (!lx.ready_ &&
        shared_.rendered.epochDone_.load(std::memory_order_acquire) < callback().rtEpoch_) {
        if (lx.entered_) {
            silence(out, 0, k);
            smoothDevice(&p, out, 0, k, 0);
            return k;
        }
        placing = true;
        lx.stream_ = playedStream(callback().rtEpoch_);  // none of it played yet
    } else if (!lx.ready_) {
        lx.pos_ = playedPosition(callback().rtEpoch_, shared_.rendered.epochStart_.load());
        lx.stream_ = playedStream(callback().rtEpoch_);
        // The heard clock's count from the epoch's start (publishRateClock,
        // unity): set here too, as the consumed first chunk sets it, which
        // may come after this cycle's publish (F5, round 209: a capture
        // placed meanwhile began at the previous epoch's count).
        if (lx.stream_ == 0) callback().rateEpochStart_ = double(lx.pos_);
        // The first plan, or a new epoch, starts afresh; a plan taking over
        // from the renderer mid-epoch continues (adopt()).
        detail::locateClass(p, lx.pos_, true, !lx.entered_);
        if (!lx.entered_) resetOwned(lx);
        lx.ready_ = true;
        lx.entered_ = false;
    }
    detail::claimRackModules(p.liveModules, self);
    startFree(lx.processing_, &p.liveInstances, self);  // let go by the renderer
    // The frontier: what the renderer made for this position. Before its
    // first chunk (pre-roll) time holds still; the monitored input is heard.
    bool playing = wantNow() && !placing;
    if (start_.options_.benchProbe && playing && callback().rtPrimed_ && p.feedsCallback() &&
        shared_.rendered.epochDone_.load(std::memory_order_acquire) == callback().rtEpoch_)
        start_.options_.benchProbe->observeAhead(
            shared_.rendered.renderedStream_.load(std::memory_order_acquire) - lx.stream_);
    if (playing)
        k = detail::rateUntil(p, lx.pos_, k, callback().loopC_,
                              NodeClass::Live);  // stop at a loop wrap
    if (playing)
        k = launchesAt(p, NodeClass::Live, callback().rtEpoch_, lx.stream_, k,
                       Side::Callback);  // or a launch
    // Pre-roll until a whole render block of the epoch is rendered (ADR-0012).
    // Its rings let go of older epochs' chunks meanwhile: the renderer may
    // be waiting for that room.
    if (playing && p.feedsCallback() && !callback().rtPrimed_) {
        for (const auto& ring : p.frontierRings) ring->dropBefore(callback().rtEpoch_);
        for (const auto& ring : p.recordRings) ring->dropBefore(callback().rtEpoch_);
        if (!primeReady(callback().rtEpoch_, k)) playing = false;
    }
    std::uint32_t found = k;
    std::uint32_t heard = k;  // the frontier's alone: a record ring's gap is never heard
    for (std::size_t j = 0; j < p.frontier.size(); ++j) {
        detail::Edge& e = p.edges[p.frontier[j]];
        const std::uint32_t got =
            playing ? p.frontierRings[j]->pullAt(callback().rtEpoch_, lx.stream_,
                                                 e.frontierBuf.l.data(), e.frontierBuf.r.data(), k)
                    : 0;
        if (!playing) e.frontierBuf.clear(k);
        found = std::min(found, got);
        heard = std::min(heard, got);
    }
    for (detail::RecordTap& tap : p.recordTaps) {  // recorded masters (ADR-0057)
        if (tap.ring < 0) continue;
        const std::uint32_t got =
            playing
                ? p.recordRings[static_cast<std::size_t>(tap.ring)]->pullAt(
                      callback().rtEpoch_, lx.stream_, tap.pulled.l.data(), tap.pulled.r.data(), k)
                : 0;
        if (!playing) tap.pulled.clear(k);
        found = std::min(found, got);
    }
    if (playing && p.feedsCallback()) {
        if (found > 0) {
            callback().rtPrimed_ = true;
        } else if (!callback().rtPrimed_) {
            playing = false;  // pre-roll
        }
        if (callback().rtPrimed_ && found < k)
            shared_.counters.misses_.fetch_add(1, std::memory_order_relaxed);
    }
    p.deviceIn = in;
    p.deviceInChannels = start_.deviceInputs_;
    p.deviceRecording = shared_.recording.recorder_.load() != nullptr;
    p.deviceMidi = callback().deviceMidi_;
    p.deviceMidiOffset = offset;
    const auto patchSequence = shared_.handoff.patchSeq_.load(std::memory_order_acquire);
    const bool ok = detail::processCallbackBlock(
        shared_.handoff.liveWorkersReady_.load(std::memory_order_acquire), p, lx.pos_, k, playing,
        true, self, &callback().loopC_);
    if (!ok) {
        shared_.counters.processErrors_.fetch_add(1);
        notifyMain();
    }
    releaseQuarantined(lx);
    if (ok) start_.hardwareMidi_->collect(p, lx.pos_, k, offset, playing, callback().rtEpoch_);
    publishPluginOutputs(p, false, callback().rtEpoch_, lx.pos_, lx.stream_, patchSequence);
    // Metering (P5.3c): the callback measures the live nodes it just played, at
    // the position it played them from. While the transport is stopped nothing
    // is rendered ahead, so a monitored input is heard as it is produced.
    if (ok && shared_.outputs.meters_ && (playing || !wantNow()))
        pushMeters(*shared_.outputs.meters_, p, p.liveMeterNodes, callback().rtEpoch_, lx.stream_,
                   k, false);
    if (ok) {
        writeDevice(p, out, 0, k);
        // Program audio where the transport plays and the frontier delivered;
        // the live nodes themselves are never cut (monitoredOutputs).
        smoothDevice(&p, out, 0, k, playing ? heard : 0);
    } else {
        silence(out, 0, k);
        smoothDrop();
    }
    if (playing) addClicks(p, out, 0, lx.pos_, k);
    if (playing) {
        if (detail::Recorder* r = shared_.recording.recorder_.load()) {
            const auto timeline =
                static_cast<std::int64_t>(std::llround(p.rateSample(lx.pos_, true)));
            r->capture(in, start_.deviceInputs_, k, timeline, p.processedInputs);
            r->captureMidi(p.deviceMidi, offset, k, timeline);
            captureRoutedMidi(*r, p, k);
        }
        const auto next =
            p.rateEnabled ? lx.pos_ + k : callback().loopC_.next(lx.pos_, lx.pos_ + k);
        if (detail::rateWrapped(p, lx.pos_, lx.pos_ + k, callback().loopC_, true))
            detail::wrapTo(p, next, NodeClass::Live);
        lx.pos_ = next;
        lx.stream_ += k;
        shared_.played.rtPos_.store(lx.pos_, std::memory_order_relaxed);
        shared_.played.rtTimeline_.store(p.rateSample(lx.pos_, true), std::memory_order_relaxed);
        shared_.played.effectivePlayrate_.store(
            p.rateEnabled
                ? p.timelines[1]->rate(lx.pos_ - 1 - p.outputLatency - p.rateBackendLatency)
                : 1.,
            std::memory_order_relaxed);
        shared_.played.timelineEpoch_.store(callback().rtEpoch_, std::memory_order_release);
        publishRateClock(p, lx.pos_, lx.stream_, callback().rtEpoch_, true);
        shared_.played.rtStream_.store(lx.stream_);
        shared_.played.rtPosEpoch_.store(callback().rtEpoch_);
    }
    return k;
}

}  // namespace supple::engine

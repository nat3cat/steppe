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
    : rendererOutputs_(std::make_unique<OutputQueue>()),
      callbackOutputs_(std::make_unique<OutputQueue>()),
      plugins_(plugins),
      media_(media),
      options_(options) {
    idleOutputs_.reserve(4096);
    options_.renderBlock = std::clamp<std::uint32_t>(options_.renderBlock, 64, 8192);
    options_.renderAheadMs = std::clamp(options_.renderAheadMs, 10.0, 2000.0);
    processing_.reserve(kMaxInstances);
    liveProcessing_.reserve(kMaxInstances);
    if (options_.recycleBuffers) {
        bufferPool_ = std::make_unique<detail::BufferPool>();
        bufferPool_->poisonForTests = options_.poisonRecycledBuffers;
    }
}

Engine::~Engine() { stop(); }

std::uint64_t Engine::buffersReused() const { return bufferPool_ ? bufferPool_->reused() : 0; }
std::uint64_t Engine::buffersMade() const { return bufferPool_ ? bufferPool_->made() : 0; }

void Engine::setMidiPreferences(MidiPortPreferences inputs, MidiPortPreferences outputs) {
    midiInputsPreferences_ = std::move(inputs);
    midiOutputsPreferences_ = std::move(outputs);
    midiSettingsDirty_ = true;
}
std::uint32_t Engine::midiLeadFrames() const { return hardwareMidi_ ? hardwareMidi_->lead() : 0; }
std::uint32_t Engine::midiLeadForOffset(std::size_t port, double offsetMs) const {
    const auto* plan = latestPlan_.load(std::memory_order_acquire);
    return plan ? static_cast<std::uint32_t>(detail::hardwareMidiLead(*plan, port, offsetMs)) : 0;
}
std::uint32_t Engine::outputLatency() const { return outputLatency_ + midiLeadFrames(); }
std::uint64_t Engine::midiPortDropped(bool output, std::size_t port) const {
    return hardwareMidi_ ? hardwareMidi_->dropped(output, port) : 0;
}

unsigned Engine::liveHelpers() const { return liveWorkers_ ? liveWorkers_->helpers() : 0; }

std::vector<std::thread::native_handle_type> Engine::deadlineThreads() {
    std::vector<std::thread::native_handle_type> out;
    if (liveWorkers_) out = liveWorkers_->handles();
    const auto callback = callbackThread_.load(std::memory_order_relaxed);
    if (callback != std::thread::native_handle_type{}) out.insert(out.begin(), callback);
    return out;
}

Status Engine::start(Backend& backend, const BackendConfig& config) {
    if (backend_)
        return Error("engine.running", "the engine is already running", {},
                     "use engine.stop before changing the backend or starting another engine");
    if (config.outputs < 2 || config.blockSize == 0)
        return Error("engine.config", "the engine needs a block size and two outputs", {},
                     "provide a positive block_size and at least two output channels");
    hardwareMidi_ = std::make_unique<detail::HardwareMidiRuntime>();
    resetAuditions();  // the callback starts with nothing to play (ADR-0094)
    shutDown_ = false;
    shutdownRequested_ = false;
    // Before the backend starts: its callbacks push meter entries at once.
    // Kept across plan swaps; slots for a plan's strips are assigned in load().
    meters_ = std::make_shared<MeterBank>();
    if (mainWake_) meters_->setMainThreadWake(*mainWake_);
    if (options_.anticipative) {
        // Allocated before the backend starts: its callbacks read the ring at
        // once. Room for the render-ahead amount at up to 192 kHz.
        const auto chunks = static_cast<std::size_t>(
            std::ceil(options_.renderAheadMs / 1000.0 * 192000.0 / options_.renderBlock));
        deviceOutputs_ = std::min<std::uint32_t>(config.outputs, 64);
        ring_ = std::make_unique<detail::ChunkRing>(chunks + 2, options_.renderBlock, false,
                                                    deviceOutputs_);
        const TransportSnapshot t = transportSnapshot();  // the main thread writes it
        rtEpoch_ = t.epoch;
        loopC_ = t.loop;
        rtOffset_ = 0;
        rtPrimed_ = false;
        primeAhead_.store(INT64_MAX, std::memory_order_relaxed);
        livePlan_ = nullptr;
        classBase_ = nullptr;
        liveReady_ = liveEntered_ = false;
        callbackGen_.store(0);
    }
    deviceInputs_ =
        std::min<std::uint32_t>(config.inputs, 64);  // the callback's copy, set before it runs
    deviceOutputs_ = std::min<std::uint32_t>(config.outputs, 64);
    outputWakeAt_.store(INT64_MAX);
    outputWakeSerial_.fetch_add(1);
    outputWakeSeen_ = 0;
    midiSource_ = &backend;  // before any callback (backend_ is set after start returns)
    deviceRate_.store(config.sampleRate, std::memory_order_relaxed);
    syncDevice_ = 0;
    syncRt_ = nullptr;
    for (auto& n : syncOutSent_) n.store(0, std::memory_order_relaxed);
    for (auto& n : syncOutDropped_) n.store(0, std::memory_order_relaxed);
    syncSeq_.store(0, std::memory_order_relaxed);
    auto started = backend.start(config, [this](const float* const* in, float* const* out,
                                                std::uint32_t n) { cycle(in, out, n); });
    if (!started) {
        ring_.reset();
        return started;
    }
    config_ = backend.config();  // what the device granted (e.g. its rate)
    // Before any plan or sync runtime is published, so their release orders
    // it for every reader that loads it after acquiring one. BridgeCycle
    // loads it at the top of a cycle, before the plan: see there.
    deviceRate_.store(config_.sampleRate, std::memory_order_relaxed);
    hardwareMidi_->prepare(config_.sampleRate, config_.outputs);
    backend_ = &backend;
    startWarnings_.clear();
    syncInputLatency_.store(backend.status().inputLatency, std::memory_order_relaxed);
    if (auto synced = startSync(); !synced)
        startWarnings_.push_back("sync: " + synced.error().toString());
    scheduling_ = {};
    const unsigned requested = options_.workers < 0
                                   ? detail::Workers::defaultHelpers()
                                   : static_cast<unsigned>(std::min(options_.workers, 64));
    const unsigned helpers =
        std::min({requested, detail::LiveWorkers::maxHelpers(), backend.liveThreadCapacity()});
    if (helpers > 0) {
        try {
            liveWorkers_ = std::make_unique<detail::LiveWorkers>(
                helpers, detail::LiveWorkers::Hooks{},
                backend.nativeThreadPolicy() ? &backend : nullptr);
        } catch (const std::system_error& error) {
            startWarnings_.push_back(
                "live helper creation failed: " + std::string(error.what()) +
                "; using serial processing; lower Audio processing threads and restart the engine");
        }
        if (liveWorkers_)
            if (auto configured = liveWorkers_->configure(backend); !configured) {
                startWarnings_.push_back(configured.error().message + "; " +
                                         configured.error().hint);
                liveWorkers_.reset();
            }
    } else if (requested > 0) {
        startWarnings_.push_back(
            "live multiprocessing unavailable: fewer than two usable CPUs or "
            "backend scheduling information unavailable; using serial processing; "
            "check the backend and process CPU allowance, then restart the engine");
    }
    // Callbacks already exist, but cannot see a partially configured pool.
    liveWorkersReady_.store(liveWorkers_.get(), std::memory_order_release);
    scheduling_.callback = backend.callbackPolicy();
    if (liveWorkers_) scheduling_.live = liveWorkers_->policy();
    // A bridged plug-in on a live node runs in the callback's class (ADR-0081).
    host::setLiveBridgeAudioPolicy(scheduling_.callback.kind == ThreadPolicy::Kind::None
                                       ? ThreadPolicy{ThreadPolicy::Kind::Normal, 0}
                                       : scheduling_.callback,
                                   config_.blockSize, config_.sampleRate);
    if (options_.anticipative) {
        aheadFrames_ = std::max<std::int64_t>(
            2 * options_.renderBlock,
            static_cast<std::int64_t>(options_.renderAheadMs / 1000.0 * config_.sampleRate));
        aheadFrames_ = std::min<std::int64_t>(
            aheadFrames_, static_cast<std::int64_t>(ring_->mask - 1) * options_.renderBlock);
        primeAhead_.store(aheadFrames_, std::memory_order_release);
        const auto backgroundHelpers = options_.workers < 0
                                           ? detail::Workers::defaultHelpers()
                                           : static_cast<unsigned>(std::min(options_.workers, 64));
        Backend* native =
            backend.nativeThreadPolicy() && options_.background != EngineOptions::Background::Normal
                ? &backend
                : nullptr;
        if (native && backgroundHelpers + 3 > allowedCpuCount()) {
            native = nullptr;
            startWarnings_.push_back(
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
        workers_ = std::make_unique<detail::Workers>(backgroundHelpers, detail::Workers::Hooks{},
                                                     native, self, self ? 1u : 0u);
        if (auto policy = workers_->startupStatus(); !policy && native)
            startWarnings_.push_back(policy.error().toString());
        if (!workers_->startupStatus()) native = nullptr;
        std::shared_ptr<detail::ThreadStartup> rendererStartup;
        if (native) rendererStartup = std::make_shared<detail::ThreadStartup>(1, native, false);
        // The renderer's starting epoch is taken here, not on its thread: a
        // seek or pause issued before the thread runs must still be seen.
        const TransportSnapshot t = transportSnapshot();
        const std::uint64_t first = t.epoch;
        epochStartLocal_ = pos_;
        epochStart_.store(pos_);
        streamLocal_ = 0;
        renderedStream_.store(0);
        loopR_ = t.loop;
        epochDone_.store(first, std::memory_order_release);
        rendererQuit_ = false;
        rendererWakeAt_.store(INT64_MAX);
        const bool rendererSelf = self.has_value();
        try {
            renderer_ = std::thread([this, first, rendererStartup, rendererSelf, native] {
                nameThread("audio-render");
                (void)diagctx::registerThread(diagctx::ThreadRole::AudioRender);
                rt::prefaultStack();  // ADR-0025
                if (rendererSelf) (void)workers_->enterStartup(workers_->helpers());
                const bool elevated = rendererStartup && rendererStartup->enter(0);
                detail::ThreadStartup::Cleanup cleanup{elevated ? native : nullptr};
                rendererLoop(first);
            });
        } catch (...) {
            if (rendererSelf) workers_->cancelStartup();  // the helpers wait for it
            throw;
        }
        auto rendererPolicy = rendererStartup ? rendererStartup->finish() : okStatus();
#if defined(__APPLE__)
        if (self) selfApplied_ = workers_->finishStartup();
#endif
        scheduling_.renderer = {
            native && rendererPolicy ? ThreadPolicy::Kind::High : ThreadPolicy::Kind::Normal, 0};
        if (!rendererPolicy) startWarnings_.push_back(rendererPolicy.error().toString());
        // No plan exists before start() returns, so no bridged instance has
        // started processing with an older policy.
        scheduleBackground();
    }
    // Every helper has joined or refused by now (the startup barriers returned).
    if (const WorkgroupStatus group = backend.workgroup();
        group.state == "failed" || group.state == "partial")
        startWarnings_.push_back("audio workgroup " + group.state + ": " + group.message + "; " +
                                 group.hint);
    warnings_ = startWarnings_;
    return okStatus();
}

Engine::BackgroundRequest Engine::backgroundRequest(unsigned helpers) const {
    using Kind = ThreadPolicy::Kind;
    using Background = EngineOptions::Background;
    const ThreadPolicy callback = scheduling_.callback;
    BackgroundRequest request;
    ThreadPolicy& want = request.want;
    std::string& refused = request.refused;
    if (options_.background == Background::Auto ? callback.realtime()
                                                : options_.background != Background::Normal) {
        int priority = options_.background != Background::Auto && options_.backgroundPriority > 0
                           ? options_.backgroundPriority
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
    if (backend_->nativeThreadPolicy()) {
        scheduling_.background = workers_->policy();
        host::setBridgeAudioPolicy(scheduling_.renderer);
        return;
    }
    const ThreadPolicy normal{Kind::Normal, 0};
    auto [want, refused] = backgroundRequest(workers_->helpers());  // why none, if so
    if (want != normal) {
#if defined(__APPLE__)
        // Set by each thread on itself as it started (start()), all or none
        // across the pool, the renderer only after it.
        const Status applied = selfApplied_;
        if (!applied) refused = applied.error().message + "; " + applied.error().hint;
#else
        Status applied = workers_->setPolicy(want);
        if (applied) applied = setThreadPolicy(renderer_.native_handle(), want);
        if (!applied) {  // all or nothing: a slower straggler would delay every job
            (void)workers_->setPolicy(normal);
            (void)setThreadPolicy(renderer_.native_handle(), normal);
            refused = applied.error().message + "; " + applied.error().hint;
        }
#endif
    }
    if (!refused.empty())
        startWarnings_.push_back("background audio threads run at normal priority: " + refused);
    scheduling_.renderer = threadPolicy(renderer_.native_handle());
    scheduling_.background = workers_->policy();
    host::setBridgeAudioPolicy(scheduling_.renderer);
}

void Engine::sayFarewell() SUPPLE_RT {
    if (!syncRt_) return;
    syncRt_->farewell(midiSource_, syncOutSent_.data(), syncOutDropped_.data());
    syncTransportRunning_.store(false, std::memory_order_relaxed);
}

void Engine::stop() {
    if (!backend_) return;
    // A MIDI output's slave is playing: Stop goes out in a running cycle,
    // then has the device's latency to leave (bounded like the native
    // sender's close). The next, silenced cycle releases routed notes, so
    // each port gets its Stop before the note-offs; the final callback is
    // the fallback for a device that runs no more cycles (ADR-0073 §9).
    if (syncTransportRunning_.load(std::memory_order_acquire)) {
        const auto acked = syncFarewells_.load(std::memory_order_acquire);
        syncFarewell_.store(true, std::memory_order_release);
        const double period = config_.sampleRate > 0 ? config_.blockSize / config_.sampleRate : 0;
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                  std::chrono::duration<double>(std::max(0.05, 4 * period)));
        while (syncFarewells_.load(std::memory_order_acquire) == acked &&
               std::chrono::steady_clock::now() < deadline)
            supple::sleepFor(std::chrono::milliseconds(1));
        if (syncFarewells_.load(std::memory_order_acquire) != acked && config_.sampleRate > 0) {
            const double leave =
                static_cast<double>(syncOutputLatency_.load(std::memory_order_relaxed)) /
                    config_.sampleRate +
                0.005;
            std::this_thread::sleep_for(std::chrono::duration<double>(
                std::min(leave, detail::kMidiOutputCloseWaitSeconds)));
        }
    }
    // Silence from the next cycle on, then stop the backend: its final
    // zero-frame callback stops every plugin on the audio thread.
    shutdownRequested_.store(true, std::memory_order_release);
    stoppedOnAudioThread_ = false;
    if (renderer_.joinable()) {  // the renderer stops every plugin as it ends
        rendererQuit_.store(true, std::memory_order_release);
        wakeRenderer();
        notifyMain();
        renderer_.join();
    }
    recorder_.store(nullptr, std::memory_order_release);
    backend_->stop();
    liveWorkersReady_.store(nullptr, std::memory_order_release);
    liveWorkers_.reset();
    if (recorderOwned_) {  // no callback now: retain MIDI as well as the closed audio files
        auto takes = recorderOwned_->finish(readLoop());
        for (auto& take : takes) stoppedTakes_.push_back(std::move(take));
    }
    recorderOwned_.reset();
    // Every audio thread has joined, so nothing else touches the plugins: stop
    // any the audio thread left processing (a backend that broke its stop()
    // contract, or that ran a cycle after the request) here.
    for (host::Instance* in : processing_)
        if (in->processing()) {
            stoppedOnAudioThread_ = false;
            in->stopProcessing();
        }
    if (!liveProcessing_.empty()) stoppedOnAudioThread_ = false;
    for (host::Instance* in : liveProcessing_) in->stopProcessing();
    for (auto* list : {&processing_, &liveProcessing_}) {
        for (host::Instance* in : *list) in->setOwner(nullptr);
        list->clear();
    }
    // Both executors and their helpers have joined, including a backend
    // that omitted its final callback. Recover any retained module owners.
    for (const auto& plan : plans_)
        for (auto* in : plan->modules)
            if (in->owner() == &processing_ || in->owner() == &liveProcessing_) in->releaseOwner();
    backend_ = nullptr;
    plan_ = nullptr;
    livePlan_ = nullptr;
    classBase_ = nullptr;  // freed with plans_ below
    syncRt_ = nullptr;     // no callback runs now
    resetAuditions();      // a voice playing is dropped (ADR-0094)
    syncNext_.store(nullptr);
    syncAdopted_.store(nullptr);
    syncRuntimes_.clear();
    handPlan_.store(nullptr);
    detail::Plan* discarded = nullptr;
    while (planHandoffs_.pop(discarded)) {
    }
    while (ratePlanRequests_.pop(discarded)) {
    }
    latestPlan_.store(nullptr);
    bridgedLive_ = false;
    for (const auto& plan : plans_)
        for (auto* instance : plan->instances) instance->setAudioWake(nullptr);
    ratePreparedTail_ = nullptr;
    rateReseekGeneration_.store(0);
    rateReseekServiced_ = 0;
    rateDeferred_ = false;
    // A deferred edit dropped here never played either; the engine is
    // stopped, so the app's next start loads its head anyway.
    if (rateDeferredFrom_) latest_ = *std::exchange(rateDeferredFrom_, std::nullopt);
    scalarPending_ = false;
    scalarHeardEpoch_ = UINT64_MAX;
    ratePreparationSeconds_ = 0;
    rateDeferredWake_.store(false);
    rateSafeStream_.store(0);
    rateSafeEpoch_.store(0);
    rateScheduling_.store(false);
    staleCurves_.clear();  // no plan left to be stale
    effectivePlayrate_.store(1);
    rtTimeline_.store(0);
    timelineEpoch_.store(0);
    rateClockSequence_.store(0);
    for (auto& word : rateClockWords_) word.store(0);
    plans_.clear();     // nothing runs a plan now
    ringPool_.clear();  // nor holds a ring for the next edit
    hardwareMidi_->releaseHistory(true);
    callbackGen_.store(0);
    workers_.reset();
    ring_.reset();  // no callbacks after backend_->stop()
    scheduling_ = {};
    host::setBridgeAudioPolicy({ThreadPolicy::Kind::Normal, 0});
    host::setLiveBridgeAudioPolicy({ThreadPolicy::Kind::Normal, 0});
}

Status Engine::load(const model::Session& session, const std::filesystem::path& projectDir) {
    const std::shared_ptr<const model::Session> before = latest_;
    auto loaded = loadNow(session, projectDir);
    if (loaded && before) captureEdit(*before, session);  // a render's as_heard
    // A deferred edit compiles in the first load() past its deferral, whoever
    // calls it. If that failed, the edit never played: latest_ goes back to
    // the session that did, so the prune, the mix and scalar shortcuts and
    // later reloads do not act on it, and the app learns it (review 37 F1).
    // A failure before the deferral is decided leaves the edit deferred.
    if (!loaded && rateDeferredFrom_ && !rateDeferred_) {
        latest_ = *std::exchange(rateDeferredFrom_, std::nullopt);
        // A refused playrate move in that session is pending again: the
        // compile that cleared it never published it (review 37c F1).
        scalarPending_ = rateDeferredScalarPending_;
        unplayedEdit_ = loaded.error();
    }
    return loaded;
}

Status Engine::loadNow(const model::Session& session, const std::filesystem::path& projectDir) {
    if (recording()) SUPPLE_TRY(model::validateRecordingPlayrate(session));
    // Neither shortcut may release a hold whose compiled curve is stale; the
    // scalar one publishes no mix values, so it carries pending holds after.
    const bool compile = midiSettingsDirty_ || releasesStaleCurve();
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
    const auto controlEpoch = epoch_.load(std::memory_order_acquire);
    const auto lead =
        options_.anticipative
            ? aheadFrames_
            : static_cast<std::int64_t>(config_.sampleRate * options_.renderAheadMs / 1000.);
    if (!rateSeekTarget_ && wantPlaying_.load(std::memory_order_acquire) &&
        rateSafeEpoch_.load(std::memory_order_acquire) == controlEpoch &&
        playedStream(controlEpoch) + lead < rateSafeStream_.load(std::memory_order_acquire)) {
        if (!rateDeferredFrom_) {
            rateDeferredFrom_ = latest_;  // what keeps playing meanwhile
            rateDeferredScalarPending_ = scalarPending_;
        }
        latest_ = std::make_shared<const model::Session>(session);
        rateDeferredDir_ = projectDir;
        rateDeferred_ = true;
        rateDeferredWake_.store(true);
        if (playedStream(controlEpoch) + lead >= rateSafeStream_.load()) notifyMain();
        return {};
    }
    rateDeferred_ = false;
    scalarPending_ = false;
    rateDeferredWake_.store(false);
    if (!notificationReload_)
        for (const auto& fx : session.fx) plugins_.resetAutomation(fx.id);
    if (!backend_)
        return Error("engine.stopped", "start the engine first", {},
                     "call engine.start with a valid backend before loading or recording");
    // Instances the compile replaces may still play in plans up to this one.
    plugins_.setGeneration(publishedGen_ + 1);
    // ADR-0014: a strip that leaves the live region (monitoring off, or auto
    // and disarmed) while the transport plays stays live until it stops. The
    // renderer could take its instance only at the render horizon, while the
    // callback still plays it up to there: the track would pass through for
    // the render-ahead time, or need a fresh instance without the plugin's
    // state and editor. The callback keeps it, unmonitored, and service()
    // reloads once the transport stands still.
    std::vector<model::Id> keepLive;
    if (options_.anticipative && !plans_.empty() &&
        (wantPlaying_.load(std::memory_order_acquire) ||
         reportedPlaying_.load(std::memory_order_acquire)))
        for (const detail::Node& n : plans_.back()->nodes)
            if (n.live) keepLive.push_back(n.id);
    std::sort(keepLive.begin(), keepLive.end());
    auto build = [&]() -> Result<std::unique_ptr<detail::Plan>> {
        // External sync input compiles the sync plan; anticipative engines
        // run it all live (a callback-only engine already does), and the rate
        // path is on when a chase can change the rate.
        const detail::SyncOverrides overrides{syncScale_, options_.anticipative,
                                              syncConfig_.chases()};
        auto compiled = detail::compile(
            session, plugins_, 0.0,
            options_.anticipative ? std::max(options_.renderBlock, config_.blockSize)
                                  : config_.blockSize,
            config_.sampleRate,  // the device's rate, whatever the project's
            &keepLive, recordingMasters_, syncConfig_.listens() ? &overrides : nullptr);
        if (!compiled) return std::move(compiled).error();
        auto built = std::make_unique<detail::Plan>(std::move(*compiled));
        built->projectDir = projectDir;
        built->media = &media_;
        built->rateBackendLatency = backend_->status().outputLatency;
        built->rateEnabled |= rateScheduling_.load(std::memory_order_acquire);
        built->buffers = bufferPool_.get();
        built->gestureHolds = true;  // ADR-0061, amended: the hand holds its lanes
        auto sources = media_.prepareSources(session, projectDir, config_.sampleRate);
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
    if (options_.verifyPlans) {
        // Route E stage 5: the same session compiled again gives the same
        // plan. A compile services each instance it takes, so a plug-in
        // that asked for a restart, or one the executors have since stopped,
        // can change the second (round 46 F1): then the later compile is
        // the plan, checked against another, a few times at most.
        for (int tries = 0;; ++tries) {
            const auto changes = plugins_.availabilityChanges();
            if (tries == 0 && betweenCompilesForTests_)
                betweenCompilesForTests_(betweenCompilesContext_);
            auto again = build();
            if (!again) return std::move(again).error();
            if (plugins_.availabilityChanges() != changes && tries < 3) {
                plan = std::move(*again);
                continue;
            }
            if (secondCompileForTests_) secondCompileForTests_(**again);
            const auto difference =
                detail::firstDifference(detail::dumpPlan(*plan), detail::dumpPlan(**again));
            if (!difference.empty())
                return Error(
                    "engine.plan_differs",
                    "a second compile of the same session gave a different plan: " + difference, {},
                    "an engine fault, not the session's: report it with the project");
            break;
        }
        ++verifiedPlans_;
    }
    // Bridged FX on live nodes run in the callback under its bridge deadline
    // (ADR-0081): no stage is passed through for being isolated.
    if (std::any_of(plan->nodes.begin(), plan->nodes.end(),
                    [](const detail::Node& n) { return n.midiIn.has_value() || n.rack; })) {
        const std::vector<std::string> ports = backend_->midiPorts();  // ADR-0016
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
    if (options_.anticipative) {
        const auto quantum = plan->rateEnabled ? 64u : options_.renderBlock;
        // Every ring keeps room for the render-ahead time in whole chunks at
        // up to 192 kHz. At lower rates that is the slack for short chunks:
        // no chunk crosses a loop wrap, so a loop shorter than a chunk fills
        // a ring with chunks that short, and a ring sized to the lead at the
        // device's rate would fill first (round 36 F1). Frontier and record
        // rings come from retired plans when their shape fits (route E
        // stage 1), so their size costs only when one is first built.
        const auto chunks =
            static_cast<std::size_t>(std::ceil(options_.renderAheadMs / 1000. * 192000. / quantum));
        recycleRings(oldestInUse());
        if (plan->anyLive) {
            plan->split = true;
            for (std::size_t i = 0; i < plan->frontier.size(); ++i)
                plan->frontierRings.push_back(takeRing(chunks + 2, quantum));
        } else if (plan->rateEnabled) {
            plan->rateOutput =
                std::make_unique<detail::ChunkRing>(chunks + 2, quantum, true, deviceOutputs_);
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
    SUPPLE_TRY(detail::prepareHardwareMidi(*plan, *backend_, midiInputsPreferences_,
                                           midiOutputsPreferences_));
    if (plan->hardwareLead) hardwareMidi_->ensureHistory();
    plan->rateBackendLatency += plan->hardwareLead;
    plan->rateDeviceMargin += plan->hardwareLead;
    midiSettingsDirty_ = false;
    outputLatency_ = static_cast<std::uint32_t>(plan->outputLatency);
    // Audio is heard after the plan's latency and the hardware MIDI lead,
    // which every sending port's clock and MTC follow too (ADR-0073 §10).
    syncOutputLatency_.store(
        plan->outputLatency + plan->hardwareLead + backend_->status().outputLatency,
        std::memory_order_relaxed);
    syncPlanLatency_.store(plan->outputLatency + plan->hardwareLead, std::memory_order_relaxed);
    syncAudioLead_.store(plan->hardwareLead, std::memory_order_relaxed);
    warnings_ = plan->warnings;
    for (const detail::OutputTap& o : plan->outputs)  // ADR-0056
        if (std::max(o.left, o.right) >= static_cast<int>(deviceOutputs_))
            warnings_.push_back(
                plan->nodes[o.node].id.str() + " plays to output " +
                std::to_string(std::max(o.left, o.right) + 1) + ", but the device has " +
                std::to_string(deviceOutputs_) +
                " outputs: set its hw_output, or start the engine with more outputs");
    warnings_.insert(warnings_.end(), startWarnings_.begin(), startWarnings_.end());
    // Metering (P5.3c): every strip of this plan gets its bank slot here, on
    // the main thread — never while an audio side reads it — and the lists the
    // executors iterate are built from the slots.
    if (meters_) {
        meters_->beginPlan();
        for (detail::Node& node : plan->nodes) {
            node.meterSlot = meters_->slotFor(node.id);
            node.meterGeneration = meters_->generationFor(node.meterSlot);
        }
        meters_->endPlan();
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
    plan->generation = ++publishedGen_;
    plan->rateEpochSeekSequence =
        seekSeq_.load(std::memory_order_relaxed) + (rateSeekTarget_ ? 1 : 0);
    if (plan->rateEnabled) {
        {
            if ((options_.anticipative ? ratePlanRequests_.free() : planHandoffs_.free()) == 0)
                return Error("playrate.busy", "the prepared-plan queue is full", {},
                             "let audio consume pending edits before retrying");
            auto prepared = prepareRatePlan(*plan);
            if (!prepared && !rateSeekTarget_ &&
                (prepared.error().code == "playrate.history" ||
                 prepared.error().code == "playrate.prepare_late")) {
                // The model edit is valid. Reuse locate's off-callback priming
                // and publish its epoch only once the new source state is ready.
                recoverySeek = transport().seconds;
                rateSeekTarget_ =
                    double(time::samplesAt(std::max(0., *recoverySeek), config_.sampleRate));
                plan->rateEpochSeekSequence = seekSeq_.load(std::memory_order_relaxed) + 1;
                prepared = prepareRatePlan(*plan);
                rateSeekTarget_.reset();
            }
            SUPPLE_TRY(prepared);
        }
        if (plan->rateSafeDevice != INT64_MIN) {
            rateSafeStream_.store(plan->handAt + plan->rateSafeDevice - plan->rateHandDevice,
                                  std::memory_order_release);
            rateSafeEpoch_.store(plan->handEpoch, std::memory_order_release);
        }
        rateScheduling_.store(true, std::memory_order_release);
    }
    // The playing clips this plan lacks fade out from copies (ADR-0097).
    if (!plans_.empty()) detail::addRetiring(*plan, *plans_.back());
    latest_ = std::make_shared<const model::Session>(session);
    compiled_ = latest_;
    rateDeferredFrom_.reset();  // the deferred edit compiled with this one
    prunePending_ = true;
    if (options_.anticipative)
        for (auto* instance : plan->instances) instance->setAudioWake(&rendererEvent_);
    if (plan->rateEnabled) {
        // The input can alias the session snapshot replaced above.
        plan->requestedScalar = plan->masterPlayrate.rate;
        plan->scalarHistory.reserve(1024);
        for (auto& timeline : plan->timelines)
            timeline->bindScalarPublication(plan->scalarPublication.get());
        if (options_.anticipative)
            ratePlanRequests_.push(plan.get());
        else
            planHandoffs_.push(plan.get());
        ratePreparedTail_ = plan.get();
    }
    // Compiled from the session: no curve is stale; holds carry over (ADR-0061).
    if (!writeHolds_.empty()) detail::publishMix(*plan, session, writeHolds_);
    holdsPending_ = false;
    staleCurves_.clear();
    latestPlan_.store(plan.get(), std::memory_order_release);
    // The callback's instances: the live nodes', or all of them without the
    // renderer (ADR-0086).
    {
        const auto& callback = options_.anticipative ? plan->liveInstances : plan->instances;
        bridgedLive_ = std::any_of(callback.begin(), callback.end(),
                                   [](const host::Instance* in) { return in->isolated(); });
    }
    // Launches waiting in the epoch the recovery seek ends, placed again in
    // the one it begins, from the plan it prepared (round 227).
    if (recoverySeek)
        placeForRelocation(epoch_.load(std::memory_order_acquire) + 1,
                           time::samplesAt(*recoverySeek, config_.sampleRate));
    if (recoverySeek)
        writeTransport([&] {
            seekSample_.store(time::samplesAt(*recoverySeek, config_.sampleRate),
                              std::memory_order_relaxed);
            seekSeq_.fetch_add(1, std::memory_order_relaxed);
            seekEpoch_.store(epoch_.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
        });
    wakeRenderer();
    notifyMain();
    plans_.push_back(std::move(plan));
    collectPlans();
    plugins_.setGeneration(publishedGen_ + 1);  // later replacements: after this plan
    return okStatus();
}

template <class F>
void Engine::writeTransport(F&& change) {
    captureRelocating();  // ADR-0097 L4: a capture ends at a relocation
    const std::uint64_t seq = xportSeq_.load(std::memory_order_relaxed);
    xportSeq_.store(seq + 1, std::memory_order_relaxed);  // odd: being written
    std::atomic_thread_fence(std::memory_order_release);
    change();
    epoch_.fetch_add(1, std::memory_order_release);  // anticipative: drop what is rendered
    xportSeq_.store(seq + 2, std::memory_order_release);
    wakeRenderer();
    notifyMain();
}

bool Engine::seekToPlayStart() {
    const auto* prepared = latestPlan_.load(std::memory_order_acquire);
    const bool preparedSeek =
        !preparedSeekStale_ && prepared && prepared->rateSeekSequence != 0 &&
        prepared->preparedRateBoundary.epoch == epoch_.load(std::memory_order_acquire) &&
        prepared->rateSeekSequence == seekSeq_.load(std::memory_order_acquire);
    if (wantPlaying_.load(std::memory_order_acquire) ||
        !rateScheduling_.load(std::memory_order_acquire) || preparedSeek)
        return true;
    auto ready = prepareSeek(transport().seconds);
    if (!ready) {
        warnings_.push_back(ready.error().toString());
        notifyMain();
        return false;
    }
    // The seek begins a new epoch at the play position: the launches placed
    // while stopped, for the play start, are placed there again before the
    // transport runs (else service would place them once it runs, on the
    // next boundary).
    playStart_.emplace(seekEpoch_.load(std::memory_order_acquire),
                       seekSample_.load(std::memory_order_acquire));
    takeBackUnheard();  // what the stop left unheard is placed there too
    placeLaunchesAgain();
    playStart_.reset();
    return true;
}

void Engine::play() {
    if (!seekToPlayStart()) return;
    placeCapture();  // a capture armed while stopped begins at the play position
    wantPlaying_.store(true, std::memory_order_release);
    wakeRenderer();
    notifyMain();
}
void Engine::pause() {
    wantPlaying_.store(false, std::memory_order_release);
    writeTransport([] {});
}
void Engine::seek(double seconds) {
    auto ready = prepareSeek(seconds);
    if (!ready) {
        warnings_.push_back(ready.error().toString());
        notifyMain();
    }
}

Status Engine::prepareSeek(double seconds) {
    if (rateScheduling_.load(std::memory_order_acquire) && latest_) {
        // The sample the transport lands on (seekSample_ below), as an
        // offline render from these seconds starts on: a fractional frame
        // seeded the rate timeline off its replay (round 229).
        rateSeekTarget_ = double(time::samplesAt(std::max(0., seconds), config_.sampleRate));
        const auto dir = plans_.empty() ? std::filesystem::path{} : plans_.back()->projectDir;
        const auto status = load(*latest_, dir);
        rateSeekTarget_.reset();
        if (!status) return status;
        preparedSeekStale_ = false;
    }
    // Launches waiting in the epoch the seek ends, placed again in the one
    // it begins before any executor runs that (round 227).
    placeForRelocation(epoch_.load(std::memory_order_acquire) + 1,
                       time::samplesAt(std::max(0., seconds), config_.sampleRate));
    writeTransport([&] {
        seekSample_.store(time::samplesAt(std::max(0., seconds), config_.sampleRate),
                          std::memory_order_relaxed);
        seekSeq_.fetch_add(1, std::memory_order_relaxed);
        seekEpoch_.store(epoch_.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
        if (rateLoopTarget_) {
            loopStart_.store(rateLoopTarget_->start, std::memory_order_relaxed);
            loopEnd_.store(rateLoopTarget_->end, std::memory_order_relaxed);
            loopOn_.store(rateLoopTarget_->on, std::memory_order_relaxed);
        }
    });
    return {};
}

void Engine::setLoop(double startSeconds, double endSeconds, bool on) {
    if (rateScheduling_.load(std::memory_order_acquire) && latest_) {
        rateLoopTarget_ =
            LoopRange{time::samplesAt(std::max(0., startSeconds), config_.sampleRate),
                      time::samplesAt(std::max(0., endSeconds), config_.sampleRate), on};
        const auto ready = prepareSeek(transport().seconds);
        rateLoopTarget_.reset();
        if (!ready) {
            warnings_.push_back(ready.error().toString());
            notifyMain();
        }
        return;
    }
    markNoFrame();  // where the epoch begins is the callback's (round 227)
    writeTransport([&] {
        loopStart_.store(time::samplesAt(std::max(0.0, startSeconds), config_.sampleRate),
                         std::memory_order_relaxed);
        loopEnd_.store(time::samplesAt(std::max(0.0, endSeconds), config_.sampleRate),
                       std::memory_order_relaxed);
        loopOn_.store(on, std::memory_order_relaxed);
    });
}

bool Engine::readTransport(TransportSnapshot& t, int tries, std::uint64_t* seqOut) const SUPPLE_RT {
    for (int i = 0; i < tries; ++i) {
        const std::uint64_t seq = xportSeq_.load(std::memory_order_acquire);
        if (seq & 1) continue;
        t.epoch = epoch_.load(std::memory_order_relaxed);
        t.seekSeq = seekSeq_.load(std::memory_order_relaxed);
        t.seekSample = seekSample_.load(std::memory_order_relaxed);
        t.loop.start = loopStart_.load(std::memory_order_relaxed);
        t.loop.end = loopEnd_.load(std::memory_order_relaxed);
        t.loop.on = loopOn_.load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (xportSeq_.load(std::memory_order_relaxed) == seq) {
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
    return rtPosEpoch_.load(std::memory_order_acquire) == epoch ? rtPos_.load() : epochStart;
}

std::int64_t Engine::anticipativePosition(std::uint64_t epoch) const {
    // Until the renderer has relocated for `epoch` (review round 70 P3: a
    // pause and a launch or capture in one main-thread turn), the position
    // relocate() will take: a seek's sample when a seek opened an epoch it
    // has not relocated for, else where the epoch it last relocated for was
    // heard (a pause or a loop change resumes there). Not that epoch's start.
    const auto done = epochDone_.load(std::memory_order_acquire);
    if (done < epoch) {
        if (seekEpoch_.load(std::memory_order_acquire) > done) return seekSample_.load();
        return playedPosition(done, epochStart_.load());
    }
    return playedPosition(epoch, epochStart_.load());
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
    const auto taken = rtPosEpoch_.load(std::memory_order_acquire);
    if (taken < epoch && seekEpoch_.load(std::memory_order_acquire) > taken)
        return seekSample_.load();
    return reportedPos_.load();
}

std::int64_t Engine::playedStream(std::uint64_t epoch) const {
    const auto stream = rtStream_.load();  // consumption/renderer-arm handshake
    return rtPosEpoch_.load(std::memory_order_acquire) == epoch ? stream : 0;
}

TransportState Engine::transport() const {
    TransportState t;
    t.playing = reportedPlaying_.load();
    t.countingIn = counting_.load(std::memory_order_relaxed);
    const auto epoch = epoch_.load(std::memory_order_acquire);
    if (rateScheduling_.load(std::memory_order_acquire) &&
        timelineEpoch_.load(std::memory_order_acquire) == epoch) {
        const double sample = rtTimeline_.load(std::memory_order_relaxed);
        t.sample = static_cast<std::int64_t>(std::llround(sample));
        t.seconds = sample / config_.sampleRate;
    } else {
        t.sample = options_.anticipative ? anticipativePosition(epoch) : callbackPosition(epoch);
        const auto* prepared = latestPlan_.load(std::memory_order_acquire);
        if (prepared && prepared->rateSeekSequence != 0 &&
            prepared->preparedRateBoundary.epoch == epoch)
            t.sample =
                static_cast<std::int64_t>(std::llround(prepared->rateControl[0].clock.timeline));
        t.seconds = double(t.sample) / config_.sampleRate;
    }
    t.loop = readLoop();
    return t;
}

Engine::MeterClock Engine::meterClock() const {
    MeterClock clock;
    clock.epoch = epoch_.load(std::memory_order_acquire);
    if (!wantPlaying_.load(std::memory_order_acquire) ||
        counting_.load(std::memory_order_relaxed)) {
        // Stopped (or counting in): the renderer renders nothing ahead, and what the callback
        // plays is monitored input, heard as it is produced.
        clock.heardStream = std::numeric_limits<std::int64_t>::max();
        return clock;
    }
    const std::int64_t played = playedStream(clock.epoch);
    const std::int64_t latency =
        backend_ ? static_cast<std::int64_t>(backend_->status().outputLatency + midiLeadFrames())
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
    if (!backend_) return okStatus();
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
    if (options_.anticipative) {
        const std::uint64_t e = epoch_.load();
        const bool want = wantPlaying_.load();
        done = waitUntil([&] { return epochDone_.load() >= e && reportedPlaying_.load() == want; });
    } else if (backend_->ownsThread()) {
        const std::uint64_t before = cycles_.load();  // the first may have begun before
        done = waitUntil([&] { return cycles_.load() >= before + 2; });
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
    if (!ring_) return true;
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::duration<double>(timeoutSeconds);
    while (stoppedGen_.load(std::memory_order_acquire) < publishedGen_)
        if (std::chrono::steady_clock::now() > deadline)
            return false;
        else
            supple::sleepFor(std::chrono::microseconds(200));
    return true;
}

bool Engine::awaitRendered(std::int64_t frames, double timeoutSeconds) {
    if (!ring_) return true;
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::duration<double>(timeoutSeconds);
    const std::uint64_t e = epoch_.load();
    const bool want = wantPlaying_.load();
    for (;;) {
        if (epochDone_.load() >= e && reportedPlaying_.load() == want) {
            if (!want) return true;
            const std::int64_t played = playedStream(e);
            // Before the epoch is heard the callback waits for a whole render
            // block (pre-roll, ADR-0012), unless a test holds the renderer short.
            std::int64_t goal = std::min(frames, aheadFrames_);
            if (played == 0)
                goal = std::max(goal, std::min<std::int64_t>(options_.renderBlock, aheadFrames_));
            goal = std::min(goal, holdFrom_.load(std::memory_order_acquire) - played);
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
            const bool armed = rendererWakeAt_.load() != INT64_MAX;
            const bool againHeld = rendererAgainHeld_.load();
            if (renderedStream_.load(std::memory_order_acquire) - played >= goal ||
                (armed && !againHeld) ||
                (againHeld && rendererAgainHeldAt_.load() == rendererEvent_.load()) ||
                (rendererLaunchHeld_.load(std::memory_order_acquire) &&
                 rendererHeldEntered_.load(std::memory_order_acquire) ==
                     heardEndsEntered_.load(std::memory_order_acquire)))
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
    if (!ring_) return INT64_MAX;
    const std::uint64_t e = epoch_.load();
    if (epochDone_.load() != e) return 0;  // relocate stores the stream before the epoch
    return std::max<std::int64_t>(
        0, renderedStream_.load(std::memory_order_acquire) - playedStream(e));
}

bool Engine::awaitRendererHeld(double timeoutSeconds) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::duration<double>(timeoutSeconds);
    while (!holdSeen_.load(std::memory_order_acquire)) {
        if (std::chrono::steady_clock::now() > deadline) return false;
        supple::sleepFor(std::chrono::microseconds(200));
    }
    return true;
}

std::uint64_t Engine::oldestInUse() const {
    const std::uint64_t rendered = stoppedGen_.load(std::memory_order_acquire);
    return options_.anticipative ? std::min(rendered, callbackGen_.load(std::memory_order_acquire))
                                 : rendered;
}

void Engine::recycleRings(std::uint64_t oldest) {
    if (plans_.empty()) return;
    for (const auto& p : plans_) {
        // As collectPlans retires plans: no executor reaches these rings again.
        if (p->generation >= oldest || p.get() == plans_.back().get()) continue;
        for (auto* rings : {&p->frontierRings, &p->recordRings})
            for (auto& ring : *rings)
                if (ring) ringPool_.push_back(std::move(ring));
    }
    // Keep as many as the plans still in use hold: what edits at this pace
    // have needed at once.
    std::size_t keep = 0;
    for (const auto& p : plans_)
        if (p->generation >= oldest || p.get() == plans_.back().get())
            keep += p->frontierRings.size() + p->recordRings.size();
    if (ringPool_.size() > keep)
        ringPool_.erase(ringPool_.begin(),
                        ringPool_.begin() + static_cast<std::ptrdiff_t>(ringPool_.size() - keep));
}

std::unique_ptr<detail::ChunkRing> Engine::takeRing(std::size_t capacity, std::uint32_t frames) {
    for (auto it = ringPool_.rbegin(); it != ringPool_.rend(); ++it)
        if ((*it)->fits(capacity, frames)) {
            auto ring = std::move(*it);
            ringPool_.erase(std::next(it).base());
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
        return p->generation < oldest && p.get() != plans_.back().get();
    };
    for (const auto& p : plans_) {
        if (retired(p) && options_.anticipative)
            for (auto* instance : p->instances) {
                const bool retained = std::any_of(plans_.begin(), plans_.end(), [&](const auto& q) {
                    return (q->generation >= oldest || q.get() == plans_.back().get()) &&
                           std::binary_search(q->instances.begin(), q->instances.end(), instance);
                });
                if (!retained) instance->setAudioWake(nullptr);
            }
    }
    // Their buffers serve the next compiles (as their rings, above).
    if (bufferPool_) {
        for (const auto& p : plans_)
            if (retired(p)) bufferPool_->harvest(*p);
        bufferPool_->trim();
    }
    std::erase_if(plans_, retired);
    if (std::none_of(plans_.begin(), plans_.end(), [](const auto& p) { return p->hardwareLead; }))
        (void)hardwareMidi_->releaseHistory();
    return oldest;
}

std::vector<model::Id> Engine::takeDirtyStates() { return std::exchange(dirtyStates_, {}); }

void Engine::armOutputWake(std::uint64_t epoch, std::int64_t stream) {
    outputWakeEpoch_.store(epoch, std::memory_order_relaxed);
    outputWakeAt_.store(stream, std::memory_order_relaxed);
    // Paired SC operations with the callback's stream store and serial load:
    // either it sees this arm, or our following recheck sees its consumption.
    outputWakeSerial_.fetch_add(1);
    if (stream != INT64_MAX && playedStream(epoch) >= stream) notifyMain();
}
void Engine::wakeOutputConsumed() SUPPLE_RT {
    const auto serial = outputWakeSerial_.load();
    if (serial == outputWakeSeen_) return;
    const auto epoch = outputWakeEpoch_.load(std::memory_order_relaxed);
    const auto target = outputWakeAt_.load(std::memory_order_relaxed);
    if (outputWakeSerial_.load() != serial) return;  // next cycle retries
    if (target == INT64_MAX) {
        outputWakeSeen_ = serial;
        return;
    }
    if (epoch == rtEpoch_ && rtStream_.load() >= target) {
        outputWakeSeen_ = serial;
        notifyMain();
    }
}

std::optional<RackLatencyInfo> Engine::rackLatencies(model::Id id, std::uint64_t version) const {
    const auto* plan = latestPlan_.load(std::memory_order_acquire);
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
    if (const auto* adopted = syncAdopted_.load(std::memory_order_acquire)) {
        const auto at = std::find_if(syncRuntimes_.begin(), syncRuntimes_.end(),
                                     [&](const auto& rt) { return rt.get() == adopted; });
        if (at != syncRuntimes_.end()) syncRuntimes_.erase(syncRuntimes_.begin(), at);
    }
    bool reload = false;
    bool scalarLate = false;
    for (const auto& p : plans_)
        if (p->rateEnabled)
            for (const auto& timeline : p->timelines)
                scalarLate |= timeline->scalarLate.exchange(false, std::memory_order_acq_rel);
    if (scalarLate && latest_) {
        const auto ready = prepareSeek(transport().seconds);
        if (!ready) warnings_.push_back("playrate recovery: " + ready.error().toString());
    }
    if (scalarPending_ && latest_) {
        const auto session = latest_;
        const auto dir = rateDeferredDir_;
        loadScalarRate(*session, dir);
    }
    serviceLaunches();  // the clip launcher's acks and misses (ADR-0097)
    placeCapture();
    // ADR-0096: modulation events that had to wait are reported, not lost.
    if (const auto deferred = modDeferred_.load(); deferred != modDeferredWarned_) {
        warnings_.push_back("modulation: " + std::to_string(deferred - modDeferredWarned_) +
                            " events waited past their grid point for room in a block "
                            "(modulation.events)");
        modDeferredWarned_ = deferred;
    }
    const auto reseek = rateReseekGeneration_.load(std::memory_order_acquire);
    if (reseek != 0 && reseek != rateReseekServiced_) {
        rateReseekServiced_ = reseek;
        const auto* requested = latestPlan_.load(std::memory_order_acquire);
        // A newer prepared locate supersedes the failed queue entry. Ordinary
        // edits remain ordered behind it, so recover with the latest model.
        if (latest_ && requested &&
            (requested->generation == reseek || requested->rateSeekSequence == 0)) {
            const auto ready = prepareSeek(transport().seconds);
            if (!ready) warnings_.push_back("playrate recovery: " + ready.error().toString());
        }
    }
    if (rateDeferred_ && latest_) {
        const auto e = epoch_.load(std::memory_order_acquire);
        const auto lead =
            options_.anticipative
                ? aheadFrames_
                : static_cast<std::int64_t>(config_.sampleRate * options_.renderAheadMs / 1000.);
        if (!wantPlaying_.load(std::memory_order_acquire) ||
            e != rateSafeEpoch_.load(std::memory_order_acquire) ||
            playedStream(e) + lead >= rateSafeStream_.load(std::memory_order_acquire)) {
            const auto session = *latest_;
            const auto dir = rateDeferredDir_;
            rateDeferred_ = false;
            const auto loaded = load(session, dir);
            if (!loaded)
                warnings_.push_back("deferred playrate edit: " + loaded.error().toString() +
                                    "; it never played: the engine plays the session before it");
        }
    }
    if (latest_) {
        const auto clock = transport();
        std::set<host::Instance*> serviced;
        auto drainIdle = [&](host::Instance& instance, model::Id fx, std::uint64_t generation) {
            auto idle = instance.takeIdleOutputs();
            idleOutputDrops_ += idle.dropped;
            if (idle.dropped != 0) noteDroppedFx(fx);
            for (const auto& event : idle.events) {
                if (idleOutputs_.size() == 4096) {
                    ++idleOutputDrops_;
                    noteDroppedFx(fx);
                    continue;
                }
                PluginOutput output;
                output.fx = fx;
                output.planGeneration = generation;
                output.epoch = epoch_.load(std::memory_order_acquire);
                output.patchSequence = patchSeq_.load(std::memory_order_relaxed);
                output.timelineSample = clock.sample;
                output.event = event;
                output.idle = true;
                idleOutputs_.push_back(output);
            }
        };
        for (const auto& fx : latest_->fx) {
            auto* instance = plugins_.find(fx.id);
            if (!instance) continue;
            serviced.insert(instance);
            const bool active = instance->active();
            const bool restarting = plugins_.restarting(fx.id);
            const bool cleared = plugins_.automationCleared(fx.id);
            auto notes = plugins_.service(fx.id);
            if (notes.stateDirty &&
                std::find(dirtyStates_.begin(), dirtyStates_.end(), fx.id) == dirtyStates_.end())
                dirtyStates_.push_back(fx.id);
            // A restart waiting on processing takes the plug-in off the
            // executors; once restarted, its (new) latency is compensated.
            // A values rescan matters only to automation (ADR-0092): one the
            // plug-in had cleared plays again, and an envelope's values are
            // sent again over what the plug-in changed.
            const bool rescan =
                detail::rescansParamList(notes) ||
                (notes.paramsRescan && (cleared || detail::automated(*latest_, fx.id)));
            reload |= rescan || !notes.paramsClear.empty() || notes.restartError.has_value() ||
                      active != instance->active() || notes.latencyChanged ||
                      restarting != plugins_.restarting(fx.id);
            drainIdle(*instance, fx.id, publishedGen_);
        }
        // Replaced instances still belong to older executor plans. Keep their
        // callbacks/timers and idle sinks serviced until both executors retire them.
        for (auto it = plans_.rbegin(); it != plans_.rend(); ++it)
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
    if (!plans_.empty() && plans_.back()->heldLive &&
        !wantPlaying_.load(std::memory_order_acquire) &&
        !reportedPlaying_.load(std::memory_order_acquire))
        reload = true;
    if (reload && backend_ && latest_) {
        const auto session = *latest_;
        const auto dir = plans_.empty() ? std::filesystem::path{} : plans_.back()->projectDir;
        notificationReload_ = true;
        const auto loaded = load(session, dir);
        notificationReload_ = false;
        if (!loaded)
            warnings_.push_back("plugin notification reload: " + loaded.error().toString());
    }
    // The pool is pruned at the generation the plans were collected at: a
    // newer reading may let an executor's adoption since then free an
    // instance that a plan kept above still names (the next service()
    // walks those plans).
    const std::uint64_t live = collectPlans();
    if (afterCollectForTests_) afterCollectForTests_(afterCollectContext_);
    if (prunePending_ && !rateDeferred_ && compiled_ && live >= publishedGen_) {
        // Every executor has adopted the newest plan and stopped what it
        // dropped. Pruned against that plan's own session: latest_ may name
        // one that never compiled.
        plugins_.prune(*compiled_, live);
        prunePending_ = false;
    }
}

PluginOutputs Engine::takePluginOutputs() {
    PluginOutputs out;
    out.events = std::move(idleOutputs_);
    idleOutputs_.clear();
    idleOutputs_.reserve(4096);
    for (auto* queue : {rendererOutputs_.get(), callbackOutputs_.get()}) {
        const auto count = queue->size();
        PluginOutput event;
        for (std::size_t i = 0; i < count && queue->pop(event); ++i) out.events.push_back(event);
    }
    out.dropped = pluginOutputDrops();
    out.voiceDropped = voiceDrops_.load();
    // A slot not yet written (a drop racing this take) or a full table: all.
    const auto count = droppedFxCount_.exchange(0, std::memory_order_acq_rel);
    out.droppedAll = droppedFxAll_.exchange(false, std::memory_order_acq_rel) || count > kDroppedFx;
    for (std::uint32_t i = 0; i < std::min<std::uint32_t>(count, kDroppedFx); ++i) {
        const auto v = droppedFx_[i].exchange(0, std::memory_order_acq_rel);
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
    const auto known = std::min<std::uint32_t>(droppedFxCount_.load(std::memory_order_acquire),
                                               static_cast<std::uint32_t>(kDroppedFx));
    for (std::uint32_t i = 0; i < known; ++i)
        if (droppedFx_[i].load(std::memory_order_relaxed) == v) return;
    const auto slot = droppedFxCount_.fetch_add(1, std::memory_order_acq_rel);
    if (slot < kDroppedFx)
        droppedFx_[slot].store(v, std::memory_order_release);
    else
        droppedFxAll_.store(true, std::memory_order_release);
}

void Engine::publishPluginOutputs(detail::Plan& p, bool renderer, std::uint64_t epoch,
                                  std::int64_t pos, std::int64_t stream,
                                  std::uint64_t patchSequence) SUPPLE_RT {
    auto& queue = renderer ? *rendererOutputs_ : *callbackOutputs_;
    bool changed = false;
    for (auto& node : p.nodes) {
        if (options_.anticipative && node.live == renderer) continue;
        // A MIDI send's notes or events past its prepared capacity (ADR-0067)
        // count with the voices an instrument could not track.
        changed |= node.midiDropped != 0;
        voiceDrops_.fetch_add(node.midiDropped, std::memory_order_relaxed);
        node.midiDropped = 0;
        detail::forEachStage(node, [&](detail::Stage& st) {
            changed |= st.voiceDropped != 0 || st.outEvents.dropped != 0;
            voiceDrops_.fetch_add(st.voiceDropped, std::memory_order_relaxed);
            st.voiceDropped = 0;
            modDeferred_.fetch_add(st.modDeferred, std::memory_order_relaxed);
            st.modDeferred = 0;
            // The FX before its count, so a drain that sees the count can name it.
            if (st.outEvents.dropped != 0) noteDroppedFx(st.fx);
            outputDrops_.fetch_add(st.outEvents.dropped, std::memory_order_release);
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
                    outputDrops_.fetch_add(1, std::memory_order_release);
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
            processErrors_.fetch_add(1);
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
              errors(e.processErrors_.load()),
              misses(e.misses_.load()),
              generation(e.callbackGen_.load()),
              stopped(e.stoppedGen_.load()),
              epoch(e.rtPosEpoch_.load()),
              playing(e.reportedPlaying_.load()),
              out(output),
              frames(count) {
            e.cycleSeq_.fetch_add(1);
        }
        ~InCycle() {
            auto& e = engine;
            if (e.hardwareMidi_)
                e.hardwareMidi_->finish(
                    out, e.deviceOutputs_, frames,
                    frames == 0 || e.shutdownRequested_.load(std::memory_order_relaxed));
            e.cycleSeq_.fetch_add(1, std::memory_order_release);
            e.wakeOutputConsumed();
            if (errors != e.processErrors_.load() || misses != e.misses_.load() ||
                generation != e.callbackGen_.load() || stopped != e.stoppedGen_.load() ||
                epoch != e.rtPosEpoch_.load() || playing != e.reportedPlaying_.load())
                e.notifyMain();
        }
    } inCycle(*this, out, frames);
#if defined(__linux__)
    // The thread the device calls on, so its page faults can be counted
    // (deadlineThreads()). pthread_self() only reads thread-local storage.
    if (const auto self = currentThreadHandle();
        callbackThread_.load(std::memory_order_relaxed) != self)
        callbackThread_.store(self, std::memory_order_relaxed);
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
              period(static_cast<std::int64_t>(count * 1e9 /
                                               e.deviceRate_.load(std::memory_order_relaxed))),
              deadline(start + std::max<std::int64_t>(
                                   static_cast<std::int64_t>(e.options_.liveBridgeDeadlineMs * 1e6),
                                   period)) {}
        ~BridgeCycle() {
            const bool lateCall = host::bridgeLateCalls() != late;
            if (lateCall) {
                engine.bridgeLate_.fetch_add(1, std::memory_order_relaxed);
                engine.notifyMain();
            }
            // Why a cycle with bridged calls ran past its period (ADR-0081
            // diagnostics). The waits are summed over this cycle's threads.
            const host::BridgeWaits now = host::bridgeLiveWaits();
            if (now.calls == waits.calls) return;
            const std::int64_t took = host::steadyNanoseconds() - start;
            std::int64_t longest = engine.longestBridgedCycle_.load(std::memory_order_relaxed);
            while (took > longest && !engine.longestBridgedCycle_.compare_exchange_weak(
                                         longest, took, std::memory_order_relaxed)) {
            }
            if (took <= period) return;
            // The bridge is to blame only when its waits cover the overrun:
            // a call posted after the deadline had passed is late, but the
            // time went before it.
            if (now.waitNs - waits.waitNs < took - period)
                engine.overrunNotWaiting_.fetch_add(1, std::memory_order_relaxed);
            else if (lateCall)
                engine.overrunLateWait_.fetch_add(1, std::memory_order_relaxed);
            else
                engine.overrunSlowBridge_.fetch_add(1, std::memory_order_relaxed);
        }
    } bridgeCycle(*this, frames);
    hardwareMidi_->begin(*midiSource_, frames);
    if (frames == 0) {  // the backend's final callback: stop every plugin here
        detail::adoptRackModules(livePlan_ ? &livePlan_->liveModules : nullptr, nullptr,
                                 &liveProcessing_);
        if (!options_.anticipative)
            detail::adoptRackModules(plan_ ? &plan_->modules : nullptr, nullptr, &processing_);
        sayFarewell();  // if no running cycle sent it
        syncFarewell_.store(false, std::memory_order_relaxed);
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
        if (!options_.anticipative || !shutDown_.load()) {
            for (host::Instance* inst : processing_) {
                inst->stopProcessing();
                inst->setOwner(nullptr);
            }
            processing_.clear();
        }
        if (!shutDown_.load()) {
            playing_ = false;
            stoppedOnAudioThread_ = true;
            shutDown_.store(true);
        }
        return;
    }
    deviceMidi_ =
        hardwareMidi_->input(midiSource_->midiInput(), latestPlan_.load(std::memory_order_acquire));
    pushControlMidi();
    // External sync (ADR-0071): the runtime the main thread published, and
    // the transport as the previous cycle left it.
    if (auto* next = syncNext_.load(std::memory_order_acquire); next != syncRt_) {
        sayFarewell();  // the old runtime stops its slaves before it is dropped
        syncRt_ = next;
        syncAdopted_.store(next, std::memory_order_release);
    }
    if (syncFarewell_.load(std::memory_order_acquire)) {  // the engine stops
        sayFarewell();
        syncFarewell_.store(false, std::memory_order_relaxed);
        syncFarewells_.fetch_add(1, std::memory_order_release);
    }
    const double timelineBefore = rtTimeline_.load(std::memory_order_relaxed);
    const auto epochBefore = timelineEpoch_.load(std::memory_order_acquire);
    cycleTransport(in, out, frames);
    // After the project's output, before LTC (runSync) and the hardware
    // MIDI lead's delay (~InCycle), which apply to every channel.
    mixAudition(out, frames);
    runSync(in, out, frames, timelineBefore, epochBefore, syncPlayed_);
    syncDevice_ += frames;
}

void Engine::cycleTransport(const float* const* in, float* const* out,
                            std::uint32_t frames) SUPPLE_RT {
    // The play request first, then a count-in request (playCountIn stores them
    // in the other order), so this cycle cannot play past a count it missed.
    want_ = wantPlaying_.load(std::memory_order_acquire);
    if (const std::uint64_t seq = countSeq_.load(std::memory_order_acquire); seq != countSeen_) {
        countSeen_ = seq;
        countLeft_ = countFrames_.load(std::memory_order_relaxed);
        countBeatA_ = countBeat_.load(std::memory_order_relaxed);
        countBarA_ = countBar_.load(std::memory_order_relaxed);
        countPos_ = 0;
    }
    if (!want_) countLeft_ = 0;  // a stop cancels the count
    if (countLeft_ > 0) {
        // The count holds the transport for its part of this cycle (heard as
        // stopped, plus the clicks); the rest of the cycle plays.
        counting_.store(true, std::memory_order_relaxed);
        const auto k = static_cast<std::uint32_t>(std::min<std::int64_t>(countLeft_, frames));
        countHold_ = true;
        cycleBody(in, out, k, 0);
        countHold_ = false;
        countClicks(out, k);
        countLeft_ -= k;
        if (k < frames) {
            std::array<const float*, 64> inAt{};
            for (std::uint32_t c = 0; c < deviceInputs_ && c < inAt.size(); ++c)
                inAt[c] = in && in[c] ? in[c] + k : nullptr;
            const auto outAt = advanced(out, k);
            cycleBody(in ? inAt.data() : nullptr, outAt.data(), frames - k, k);
        }
        counting_.store(countLeft_ > 0, std::memory_order_relaxed);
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
    detail::SyncRuntime* rt = syncRt_;
    if (!rt) return;
    const double rate = deviceRate_.load(std::memory_order_relaxed);
    const double after = rtTimeline_.load(std::memory_order_relaxed);
    const auto epochAfter = timelineEpoch_.load(std::memory_order_acquire);
    // The timeline is published only for a cycle that played.
    const bool playing = want_ && !counting_.load(std::memory_order_relaxed) &&
                         epochAfter == rtEpoch_ &&
                         (after != timelineBefore || epochAfter != epochBefore);
    double before = timelineBefore;
    // A loop wrap inside the cycle: the timeline ran from `before` to the
    // loop's end, then from its start to `after`.
    const bool wrapped = playing && playingBefore && epochAfter == epochBefore && after < before &&
                         loopC_.active() && before <= static_cast<double>(loopC_.end) &&
                         after >= static_cast<double>(loopC_.start);
    if (!wrapped && (!playingBefore || epochAfter != epochBefore || !(after >= before)))
        before = after - static_cast<double>(frames);  // a start or seek
    detail::SyncCycle c;
    c.in = in;
    c.inputs = deviceInputs_;
    c.out = out;
    c.outputs = deviceOutputs_;
    c.frames = frames;
    if (midiSource_) c.midi = midiSource_->syncMidi();
    c.device = syncDevice_;
    c.playing = playing;
    c.timelineStart = playing ? before / rate : after / rate;
    c.timelineEnd = after / rate;
    c.wrapped = wrapped;
    c.loopActive = loopC_.active();
    c.loopStart = static_cast<double>(loopC_.start) / rate;
    c.loopEnd = static_cast<double>(loopC_.end) / rate;
    c.planLatency = syncPlanLatency_.load(std::memory_order_relaxed);
    c.audioLead = syncAudioLead_.load(std::memory_order_relaxed);
    c.outputLatency = syncOutputLatency_.load(std::memory_order_relaxed);
    c.inputLatency = syncInputLatency_.load(std::memory_order_relaxed);
    const detail::Plan* p = ring_ ? livePlan_ : plan_;
    c.timeMap = p ? p->timeMap.get() : nullptr;
    c.midiOut = midiSource_;
    c.outSent = syncOutSent_.data();
    c.outDropped = syncOutDropped_.data();
    syncPlayed_ = playing;
    if (rt->process(c)) notifyMain();
    syncTransportRunning_.store(rt->transportRunning(), std::memory_order_release);
    publishSyncStatus(rt->status());
}

// The status travels as words; copying it bytewise is sound.
static_assert(std::is_trivially_copyable_v<SyncStatus>);
static_assert(std::atomic<double>::is_always_lock_free);  // deviceRate_, read by the callback

void Engine::publishSyncStatus(const SyncStatus& status) SUPPLE_RT {
    std::array<std::uint64_t, kSyncWords> words{};
    std::memcpy(words.data(), &status, sizeof status);
    const auto seq = syncSeq_.load(std::memory_order_relaxed);
    syncSeq_.store(seq + 1, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    for (std::size_t i = 0; i < words.size(); ++i)
        syncWords_[i].store(words[i], std::memory_order_relaxed);
    syncSeq_.store(seq + 2, std::memory_order_release);
}

SyncStatus Engine::syncStatus() const {
    SyncStatus status;
    if (!backend_ || !syncAdopted_.load(std::memory_order_acquire)) return status;
    std::array<std::uint64_t, kSyncWords> words{};
    for (;;) {
        const auto seq = syncSeq_.load(std::memory_order_acquire);
        if (seq & 1) {
            std::this_thread::yield();
            continue;
        }
        for (std::size_t i = 0; i < words.size(); ++i)
            words[i] = syncWords_[i].load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (seq == syncSeq_.load(std::memory_order_relaxed)) break;
    }
    if (syncSeq_.load(std::memory_order_acquire) == 0) return status;
    std::memcpy(static_cast<void*>(&status), words.data(), sizeof status);
    return status;
}

Status Engine::startSync() {
    // Always a runtime, "off" included: the callback adopts in publication
    // order, so service() frees those before the adopted one.
    auto rt = detail::SyncRuntime::create(syncConfig_, config_.sampleRate, ++syncRuntimeIds_);
    if (!rt) return std::move(rt).error();
    syncNext_.store(rt->get(), std::memory_order_release);
    syncRuntimes_.push_back(std::move(*rt));
    return {};
}

Status Engine::setSync(const SyncConfig& config) {
    if (config == syncConfig_) return {};
    // The plan changes when listening starts or stops, or the rate path does.
    const bool planChanged =
        config.listens() != syncConfig_.listens() || config.chases() != syncConfig_.chases();
    const bool sameRuntime = config.sameRuntime(syncConfig_);
    syncConfig_ = config;
    if (!config.chases()) syncScale_ = 1.0;
    if (!backend_) return {};
    if (sameRuntime && !syncRuntimes_.empty() &&
        syncRuntimes_.back().get() == syncNext_.load(std::memory_order_acquire))
        syncRuntimes_.back()->adjust(config);  // the receivers keep what they know
    else
        SUPPLE_TRY(startSync());
    if (planChanged && latest_) {
        const auto dir = plans_.empty() ? std::filesystem::path{} : plans_.back()->projectDir;
        const auto session = latest_;
        SUPPLE_TRY(load(*session, dir));
    }
    return {};
}

// Each callback's device control messages, once, for MIDI learn (ADR-0027).
void Engine::pushControlMidi() SUPPLE_RT {
    if (!midiSource_) return;
    bool changed = false;
    for (const MidiInputEvent& e : deviceMidi_) {
        if (e.size == 0 || !isControlMidi(e.bytes[0])) continue;
        changed = true;
        ControlMidiEvent c;
        c.port = e.port;
        c.bytes[0] = e.bytes[0];
        c.bytes[1] = e.size > 1 ? e.bytes[1] : 0;
        c.bytes[2] = e.size > 2 ? e.bytes[2] : 0;
        if (!controlMidi_->push(c)) controlDrops_.fetch_add(1, std::memory_order_relaxed);
    }
    if (changed) notifyMain();
}

void Engine::takeControlMidi(std::vector<ControlMidiEvent>& out) {
    ControlMidiEvent e;
    while (controlMidi_->pop(e)) out.push_back(e);
}

void Engine::cycleBody(const float* const* in, float* const* out, std::uint32_t frames,
                       std::uint32_t midiBase) SUPPLE_RT {
    if (ring_) {  // anticipative: the renderer has done most of the work
        anticipativeCycle(in, out, frames, midiBase);
        wakeRendererConsumed();
        cycles_.fetch_add(1, std::memory_order_release);
        return;
    }
    if (shutdownRequested_.load(std::memory_order_acquire)) {
        // Stopping: this executor starts no plug-in again, neither a refused
        // one's retry nor a newer plan's, which the final callback and stop()
        // would then leave processing with no owner, so that an engine
        // restarted on this pool could never claim it.
        if (!shutDown_.load()) {
            detail::adoptRackModules(plan_ ? &plan_->modules : nullptr, nullptr, &processing_);
            for (host::Instance* inst : processing_) {
                inst->stopProcessing();
                inst->setOwner(nullptr);
            }
            processing_.clear();
            playing_ = false;
            stoppedOnAudioThread_ = true;
            shutDown_.store(true);
        }
        silence(out, 0, frames);
        reportedPlaying_.store(false);
        cycles_.fetch_add(1, std::memory_order_release);
        return;
    }
    TransportSnapshot xport;
    std::uint64_t xportSeq = 0;
    const bool xportNew = xportSeq_.load(std::memory_order_acquire) != xportSeen_ &&
                          readTransport(xport, kAudioTransportTries, &xportSeq);
    const auto handEpoch = xportNew ? xport.epoch : rtEpoch_;
    detail::Plan* plan = plan_;
    if (rateScheduling_.load(std::memory_order_acquire)) {
        for (detail::Plan* candidate = nullptr; planHandoffs_.peek(candidate);) {
            if (candidate->handEpoch < handEpoch) {
                planHandoffs_.consume();
                continue;
            }
            if (candidate->handEpoch > handEpoch) break;
            const auto stream = rtStream_.load(std::memory_order_relaxed);
            const bool immediate = !wantNow() || candidate->rateSeekSequence != 0;
            if (!immediate && candidate->handAt > stream) {
                if (candidate->handAt - stream < frames) {
                    const auto first = static_cast<std::uint32_t>(candidate->handAt - stream);
                    cycleBody(in, out, first, midiBase);
                    std::array<const float*, 64> input{};
                    for (std::uint32_t c = 0; c < deviceInputs_ && c < input.size(); ++c)
                        input[c] = in && in[c] ? in[c] + first : nullptr;
                    const auto rest = advanced(out, first);
                    cycleBody(in ? input.data() : nullptr, rest.data(), frames - first,
                              midiBase + first);
                    return;
                }
                break;
            }
            plan = candidate;
            planHandoffs_.consume();
            // Each trajectory is prepared against the preceding queued plan;
            // never skip a ready plan and its source transition.
            break;
        }
    } else
        plan = latestPlan_.load(std::memory_order_acquire);
    if (plan != plan_) {
        if (plan_ && plan) {
            detail::carryLiveNotes(*plan_, *plan, false);
            detail::carryRateSources(*plan_, *plan, NodeClass::All);
            detail::carryMix(*plan_, *plan, NodeClass::All);
            ackReturns(*plan, NodeClass::All, Side::Callback, rtEpoch_,
                       rtStream_.load(std::memory_order_relaxed));
        }
        detail::adoptRackModules(plan_ ? &plan_->modules : nullptr, plan ? &plan->modules : nullptr,
                                 &processing_);
        adoptShare(processing_, plan ? &plan->instances : nullptr, &processing_);
        plan_ = plan;
        if (plan) {
            if (plan->rateEnabled) pos_ = plan->rateHandDevice;
            detail::locate(*plan, pos_, false);
            stoppedGen_.store(plan->generation, std::memory_order_release);
        }
    }
    bool restarted = false;  // this cycle reset every instance it owns
    if (xportNew && xport.seekSeq != seekSeen_) {
        seekSeen_ = xport.seekSeq;
        clickAge_ = -1;
        pos_ = xport.seekSample;
        if (plan) {
            detail::locate(*plan, pos_);
            resetOwned(processing_, plan);
            restarted = true;
        }
    } else if (xportNew && xport.epoch != rtEpoch_ && plan) {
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
        loopC_ = xport.loop;
    }
    if (xportNew && xport.epoch != rtEpoch_) {
        // Where the epoch it leaves stopped being heard (ADR-0097, dated
        // 2026-11-26): everything it processed there was handed to the device.
        const std::int64_t heard =
            rtPosEpoch_.load(std::memory_order_relaxed) == rtEpoch_ ? rtStream_.load() : 0;
        // Both classes (it runs every node): the slots' verdicts, written
        // before the end is published (a renderer settling by it reads
        // them), then what it applied there and was not heard goes back,
        // here at the leave (round 203 F1).
        leaveLaunchEpoch(kBothBits, plan, rtEpoch_, heard, true, xport.epoch);
        noteHeardEnd(rtEpoch_, xport.epoch, heard);
        launchLeftEpoch_[Side::Callback] = rtEpoch_;
        launchLeftEnd_[Side::Callback] = heard;
        if (plan) takeBackNodes(*plan, NodeClass::All, rtEpoch_, heard);
        markLeft(kBothBits, rtEpoch_, xport.epoch);
        // The callback's own meter coordinates (P5.3c). With no anticipation it
        // is both renderer and player, so what it processes is what is heard;
        // the anticipative path keeps these in pullAhead/liveRender.
        rtEpoch_ = xport.epoch;
        rateEpochStart_ = double(pos_);
        rtStream_.store(0, std::memory_order_relaxed);
        // Its position with it: stopped, nothing else stores it, so a play
        // start's launch clock (launchClock) read the last position played
        // before the stop, and a capture switched on before the first cycle
        // began there (fault E, seed 4); and the reported one, which
        // transport() reads once the epoch is taken (callbackPosition), so a
        // launch or capture made during this cycle does not take the position
        // before a stopped seek (round 216 F-C1).
        rtPos_.store(pos_, std::memory_order_relaxed);
        reportedPos_.store(pos_);
        rtPosEpoch_.store(rtEpoch_, std::memory_order_release);
        if (epochTakenForTests_) epochTakenForTests_(epochTakenContext_);
    }
    if (plan) {
        startFree(processing_, &plan->instances, &processing_);  // any refused, retried
        // For monitored inputs (audio and MIDI).
        plan->deviceIn = in;
        plan->deviceInChannels = deviceInputs_;
        plan->deviceRecording = recorder_.load() != nullptr;
        plan->deviceMidi = deviceMidi_;
        plan->deviceMidiOffset = midiBase;
    }
    if (plan && !playing_ && !shutDown_.load() && frames <= plan->block) {
        // Stopped: plugins keep running (monitored input is heard, editors
        // answer, a sampler loads what its editor picked: it does so only in
        // process()), nothing plays.
        const auto patchSequence = patchSeq_.load(std::memory_order_acquire);
        if (detail::processCallbackBlock(liveWorkersReady_.load(std::memory_order_acquire), *plan,
                                         pos_, frames, false, false, &processing_)) {
            hardwareMidi_->collect(*plan, pos_, frames, midiBase, false, rtEpoch_);
            publishPluginOutputs(*plan, false, rtEpoch_, pos_, rtStream_.load(), patchSequence);
            writeDevice(*plan, out, 0, frames);
            // Metering (P5.3c): monitored input is heard as it is produced —
            // there is no play position ahead of it to wait for.
            if (meters_)
                pushMeters(*meters_, *plan, plan->meterNodes, rtEpoch_,
                           rtStream_.load(std::memory_order_relaxed), frames, false);
        } else {
            processErrors_.fetch_add(1);
            silence(out, 0, frames);
        }
        reportedPos_.store(pos_);
        reportedPlaying_.store(false);
        cycles_.fetch_add(1, std::memory_order_release);
        return;
    }
    const bool run = plan && playing_ && !shutDown_.load() && frames <= plan->block;
    bool ok = run;
    std::array<const float*, 64> inAt{};
    // The callback's meter stream (P5.3c): the frames it has played in
    // rtEpoch_. It is the only writer here, so a plain local then one store.
    std::int64_t meterStream = rtStream_.load(std::memory_order_relaxed);
    for (std::uint32_t done = 0; ok && done < frames;) {
        std::uint32_t k = detail::rateUntil(*plan, pos_, frames - done, loopC_,
                                            NodeClass::All);  // split at a loop wrap
        k = launchesAt(*plan, NodeClass::All, rtEpoch_, meterStream, k,
                       Side::Callback);  // and at a launch
        for (std::uint32_t c = 0; c < deviceInputs_ && c < inAt.size(); ++c)
            inAt[c] = in && in[c] ? in[c] + done : nullptr;
        const float* const* ins = in ? inAt.data() : nullptr;
        plan->deviceIn = ins;  // monitored input for this part of the cycle
        plan->deviceMidiOffset = midiBase + done;
        const auto patchSequence = patchSeq_.load(std::memory_order_acquire);
        if (!detail::processCallbackBlock(liveWorkersReady_.load(std::memory_order_acquire), *plan,
                                          pos_, k, true, false, &processing_, &loopC_)) {
            ok = false;
            break;
        }
        hardwareMidi_->collect(*plan, pos_, k, midiBase + done, true, rtEpoch_);
        publishPluginOutputs(*plan, false, rtEpoch_, pos_, meterStream, patchSequence);
        writeDevice(*plan, out, done, k);
        addClicks(*plan, out, done, pos_, k);
        if (detail::Recorder* r = recorder_.load()) {
            const auto timeline = static_cast<std::int64_t>(std::llround(plan->rateSample(pos_)));
            r->capture(ins, deviceInputs_, k, timeline, plan->processedInputs);
            r->captureMidi(plan->deviceMidi, midiBase + done, k, timeline);
            captureRoutedMidi(*r, *plan, k);
        }
        // Metering (P5.3c): no anticipation here, so the callback renders and
        // plays in step; its own stream is the position a reader aligns to.
        if (meters_) pushMeters(*meters_, *plan, plan->meterNodes, rtEpoch_, meterStream, k, false);
        meterStream += k;
        const auto next = plan->rateEnabled ? pos_ + k : loopC_.next(pos_, pos_ + k);
        if (detail::rateWrapped(*plan, pos_, pos_ + k, loopC_, false))
            detail::wrapTo(*plan, next, NodeClass::All);
        pos_ = next;
        done += k;
    }
    if (!ok) {
        if (run) processErrors_.fetch_add(1);
        silence(out, 0, frames);
    }
    if (ok && run) {
        rtPos_.store(pos_, std::memory_order_relaxed);
        rtStream_.store(meterStream);
        rtPosEpoch_.store(rtEpoch_, std::memory_order_release);
    }
    if (plan && ok && run) {
        rtTimeline_.store(plan->rateSample(pos_), std::memory_order_relaxed);
        effectivePlayrate_.store(plan->rateEnabled
                                     ? plan->timelines[0]->rate(pos_ - 1 - plan->outputLatency -
                                                                plan->rateBackendLatency)
                                     : 1.,
                                 std::memory_order_relaxed);
        timelineEpoch_.store(rtEpoch_, std::memory_order_release);
        publishRateClock(*plan, pos_, meterStream, rtEpoch_, false);
    }
    reportedPos_.store(pos_);
    reportedPlaying_.store(playing_);
    cycles_.fetch_add(1, std::memory_order_release);
}

// --- anticipation (ADR-0012) -----------------------------------------------------------------

void Engine::silence(float* const* out, std::uint32_t offset, std::uint32_t k) const SUPPLE_RT {
    for (std::uint32_t c = 0; c < deviceOutputs_; ++c) std::fill_n(out[c] + offset, k, 0.0f);
}

void Engine::writeDevice(const detail::Plan& p, float* const* out, std::uint32_t offset,
                         std::uint32_t k) const SUPPLE_RT {
    detail::writeOutputs(p, out, deviceOutputs_, offset, k);
}

std::array<float*, 64> Engine::advanced(float* const* out, std::uint32_t by) const SUPPLE_RT {
    std::array<float*, 64> at{};
    for (std::uint32_t c = 0; c < deviceOutputs_; ++c) at[c] = out[c] + by;
    return at;
}

Engine::Pulled Engine::pullAhead(float* const* out, std::uint32_t frames) SUPPLE_RT {
    std::int64_t first = kNothingPlayed, firstStream = 0;
    const std::uint64_t e = rtEpoch_;  // anticipativeCycle took it with its loop
    if (options_.benchProbe && rtPrimed_ && wantNow() &&
        epochDone_.load(std::memory_order_acquire) == e)
        options_.benchProbe->observeAhead(renderedStream_.load(std::memory_order_acquire) -
                                          playedStream(e));
    detail::ChunkRing& ring = livePlan_ && livePlan_->rateOutput ? *livePlan_->rateOutput : *ring_;
    while (const detail::Chunk* c = ring.front()) {  // flushed by a seek or pause
        if (c->epoch >= e) break;
        ring.pop();
        rtOffset_ = 0;
    }
    if (livePlan_)  // a recorded master's ring flushes with it (ADR-0057)
        for (const auto& record : livePlan_->recordRings) record->dropBefore(e);
    if (!rtPrimed_ && !primeReady(e, frames)) {  // pre-roll: time holds still
        silence(out, 0, frames);
        return {kNothingPlayed, 0, 0, false};
    }
    std::uint32_t done = 0;
    while (done < frames) {
        const detail::Chunk* c = ring.front();
        if (!c || c->epoch != e) break;
        bool wrapped = c->start + rtOffset_ != first + done;
        if (done > 0 && livePlan_ && livePlan_->rateEnabled) {
            const auto& clock = *livePlan_->timelines[1];
            wrapped |=
                clock.cycle(clock.phase(c->start + rtOffset_)) != clock.cycle(clock.phase(first));
        }
        if (done > 0 && wrapped) {
            // Primed: the cycle's rest after the wrap is not pre-roll again
            // (review round 96, S1).
            rtPrimed_ = true;
            return {first, done, firstStream, true};
        }
        const std::uint32_t take = std::min(frames - done, c->frames - rtOffset_);
        if (first == kNothingPlayed) {
            first = c->start + rtOffset_;
            firstStream = c->stream + rtOffset_;
        }
        for (std::uint32_t ch = 0; ch < deviceOutputs_; ++ch) {
            if (ch < c->width())
                std::copy_n(c->channel(ch) + rtOffset_, take, out[ch] + done);
            else
                std::fill_n(out[ch] + done, take, 0.0f);
        }
        done += take;
        rtOffset_ += take;
        const auto pos = c->start + rtOffset_;
        const auto stream = c->stream + rtOffset_;
        const double timeline = c->timeline.empty() ? double(pos) : c->timeline[rtOffset_];
        double rate = c->rates.empty() ? 1. : c->rates[rtOffset_ - 1];
        if (c->stream == 0) rateEpochStart_ = double(c->start);
        if (livePlan_ && livePlan_->rateEnabled) {
            detail::prepareRateWindow(*livePlan_, pos, 1, NodeClass::Live, &loopC_);
            rate = livePlan_->timelines[1]->rate(pos - 1 - livePlan_->outputLatency -
                                                 livePlan_->rateBackendLatency);
        }
        if (livePlan_) publishRateClock(*livePlan_, pos, stream, e, true);
        if (rtOffset_ == c->frames) {
            ring.pop();
            rtOffset_ = 0;
        }
        // Publish freed slots before consumption, for the renderer arm/recheck
        // handshake. The chunk may be reused as soon as pop returns.
        rtPos_.store(pos, std::memory_order_relaxed);
        rtTimeline_.store(timeline, std::memory_order_relaxed);
        effectivePlayrate_.store(rate, std::memory_order_relaxed);
        timelineEpoch_.store(e, std::memory_order_release);
        rtStream_.store(stream);
        rtPosEpoch_.store(e);
    }
    // Primed first: a cycle that played audio and then ran short is a gap,
    // also the cycle that started the epoch.
    if (done > 0) rtPrimed_ = true;
    if (done < frames) {
        silence(out, done, frames - done);
        if (rtPrimed_ && wantPlaying_.load(std::memory_order_relaxed))
            misses_.fetch_add(1, std::memory_order_relaxed);
    }
    return {first, done, firstStream, false};
}

bool Engine::primeReady(std::uint64_t epoch, std::uint32_t frames) const SUPPLE_RT {
    if (epochDone_.load(std::memory_order_acquire) != epoch) return false;
    const std::int64_t need =
        std::min<std::int64_t>(std::max<std::int64_t>(options_.renderBlock, frames),
                               primeAhead_.load(std::memory_order_acquire));
    if (renderedStream_.load(std::memory_order_acquire) - playedStream(epoch) >= need) return true;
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
    return full(p && p->rateOutput ? *p->rateOutput : *ring_);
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
    hardwareMidi_->collect(*next, livePos_, 0, 0, wantNow(), rtEpoch_);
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
    callbackGen_.store(next->generation, std::memory_order_release);
}

void Engine::anticipativeCycle(const float* const* in, float* const* out, std::uint32_t frames,
                               std::uint32_t midiBase) SUPPLE_RT {
    TransportSnapshot xport;
    if (epoch_.load(std::memory_order_acquire) != rtEpoch_ &&
        readTransport(xport,
                      kAudioTransportTries)) {  // else: the main thread is writing, next cycle
        if (clickSeekSeen_ != xport.seekSeq) {
            clickAge_ = -1;
            clickSeekSeen_ = xport.seekSeq;
        }
        // Where the epoch it leaves stopped being heard: what it consumed of
        // it (ADR-0097, dated 2026-11-26), before it plays anything newer.
        const std::int64_t heard = playedStream(rtEpoch_);
        leaveLaunchEpoch(kLiveBit, livePlan_, rtEpoch_, heard, true, xport.epoch);  // first (above)
        noteHeardEnd(rtEpoch_, xport.epoch, heard);
        launchLeftEpoch_[Side::Callback] = rtEpoch_;
        launchLeftEnd_[Side::Callback] = heard;
        if (livePlan_) takeBackNodes(*livePlan_, NodeClass::Live, rtEpoch_, heard);
        markLeft(kLiveBit, rtEpoch_, xport.epoch);
        rtEpoch_ = xport.epoch;
        rtOffset_ = 0;
        rtPrimed_ = false;
        liveReady_ = liveEntered_ = false;  // a new epoch: the live region starts afresh
        loopC_ = xport.loop;                // the renderer takes the loop with the epoch too
        rtEpochSeen_.store(rtEpoch_, std::memory_order_release);
        wakeRenderer();
        notifyMain();
    }
    const std::uint64_t e = rtEpoch_;
    const bool playing = wantNow();
    std::array<const float*, 64> inAt{};
    const std::uint32_t inputs = deviceInputs_;
    for (std::uint32_t done = 0; done < frames;) {
        std::uint32_t k = frames - done;
        // Adopt every rendered trajectory at its stream boundary. Replacing
        // this queue with a latest pointer would skip an intermediate rate on
        // live sources while its frontier audio was already audible.
        for (detail::Plan* hand = nullptr; planHandoffs_.peek(hand);) {
            const bool oldEpoch = hand->handEpoch < e;
            // Unity plans have no epoch-specific prepared source state. A
            // seek/loop between renderer adoption and the first callback must
            // not discard the only graph for live monitoring. Rate plans keep
            // the strict epoch check: their converter state belongs to a seek.
            if (oldEpoch && hand->rateEnabled) {
                // Skipped, never adopted: a node it took into the live region
                // is lost there (round 178 F2, round 180 F1).
                ackSkipped(*hand);
                classBase_ = hand;
                planHandoffs_.consume();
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
                    ackClassMoves(*livePlan_, classBase_, *hand, hand->liveCarried, e, here);
                classBase_ = nullptr;
                adoptLive(hand, continuous);
                ackReturns(*hand, NodeClass::Live, Side::Callback, e,
                           here);  // the live region's own
                planHandoffs_.consume();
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
        } else if (countHold_) {  // counting in: the rendered audio waits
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
            if (detail::Recorder* r = recorder_.load()) {
                if (played.first != kNothingPlayed) {
                    const auto timeline =
                        livePlan_ ? static_cast<std::int64_t>(
                                        std::llround(livePlan_->rateSample(played.first, true)))
                                  : played.first;
                    r->capture(ins, inputs, played.frames, timeline,
                               livePlan_ ? std::span<const detail::ProcessedInput>(
                                               livePlan_->processedInputs)
                                         : std::span<const detail::ProcessedInput>());
                    r->captureMidi(deviceMidi_, midiBase + done, played.frames, timeline);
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
        if (epochDone_.load(std::memory_order_acquire) < rtEpoch_) {  // not placed yet
            silence(out, 0, k);
            return k;
        }
        livePos_ = playedPosition(rtEpoch_, epochStart_.load());
        liveStream_ = playedStream(rtEpoch_);
        // The heard clock's count from the epoch's start (publishRateClock,
        // unity): set here too, as the consumed first chunk sets it, which
        // may come after this cycle's publish (F5, round 209: a capture
        // placed meanwhile began at the previous epoch's count).
        if (liveStream_ == 0) rateEpochStart_ = double(livePos_);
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
    if (options_.benchProbe && playing && rtPrimed_ && p.feedsCallback() &&
        epochDone_.load(std::memory_order_acquire) == rtEpoch_)
        options_.benchProbe->observeAhead(renderedStream_.load(std::memory_order_acquire) -
                                          liveStream_);
    if (playing)
        k = detail::rateUntil(p, livePos_, k, loopC_, NodeClass::Live);  // stop at a loop wrap
    if (playing)
        k = launchesAt(p, NodeClass::Live, rtEpoch_, liveStream_, k,
                       Side::Callback);  // or a launch
    // Pre-roll until a whole render block of the epoch is rendered (ADR-0012).
    // Its rings let go of older epochs' chunks meanwhile: the renderer may
    // be waiting for that room.
    if (playing && p.feedsCallback() && !rtPrimed_) {
        for (const auto& ring : p.frontierRings) ring->dropBefore(rtEpoch_);
        for (const auto& ring : p.recordRings) ring->dropBefore(rtEpoch_);
        if (!primeReady(rtEpoch_, k)) playing = false;
    }
    std::uint32_t found = k;
    for (std::size_t j = 0; j < p.frontier.size(); ++j) {
        detail::Edge& e = p.edges[p.frontier[j]];
        const std::uint32_t got =
            playing ? p.frontierRings[j]->pullAt(rtEpoch_, liveStream_, e.frontierBuf.l.data(),
                                                 e.frontierBuf.r.data(), k)
                    : 0;
        if (!playing) e.frontierBuf.clear(k);
        found = std::min(found, got);
    }
    for (detail::RecordTap& tap : p.recordTaps) {  // recorded masters (ADR-0057)
        if (tap.ring < 0) continue;
        const std::uint32_t got =
            playing ? p.recordRings[static_cast<std::size_t>(tap.ring)]->pullAt(
                          rtEpoch_, liveStream_, tap.pulled.l.data(), tap.pulled.r.data(), k)
                    : 0;
        if (!playing) tap.pulled.clear(k);
        found = std::min(found, got);
    }
    if (playing && p.feedsCallback()) {
        if (found > 0) {
            rtPrimed_ = true;
        } else if (!rtPrimed_) {
            playing = false;  // pre-roll
        }
        if (rtPrimed_ && found < k) misses_.fetch_add(1, std::memory_order_relaxed);
    }
    p.deviceIn = in;
    p.deviceInChannels = deviceInputs_;
    p.deviceRecording = recorder_.load() != nullptr;
    p.deviceMidi = deviceMidi_;
    p.deviceMidiOffset = offset;
    const auto patchSequence = patchSeq_.load(std::memory_order_acquire);
    const bool ok = detail::processCallbackBlock(liveWorkersReady_.load(std::memory_order_acquire),
                                                 p, livePos_, k, playing, true, self, &loopC_);
    if (!ok) {
        processErrors_.fetch_add(1);
        notifyMain();
    }
    if (ok) hardwareMidi_->collect(p, livePos_, k, offset, playing, rtEpoch_);
    publishPluginOutputs(p, false, rtEpoch_, livePos_, liveStream_, patchSequence);
    // Metering (P5.3c): the callback measures the live nodes it just played, at
    // the position it played them from. While the transport is stopped nothing
    // is rendered ahead, so a monitored input is heard as it is produced.
    if (ok && meters_ && (playing || !wantNow()))
        pushMeters(*meters_, p, p.liveMeterNodes, rtEpoch_, liveStream_, k, false);
    if (ok)
        writeDevice(p, out, 0, k);
    else
        silence(out, 0, k);
    if (playing) addClicks(p, out, 0, livePos_, k);
    if (playing) {
        if (detail::Recorder* r = recorder_.load()) {
            const auto timeline =
                static_cast<std::int64_t>(std::llround(p.rateSample(livePos_, true)));
            r->capture(in, deviceInputs_, k, timeline, p.processedInputs);
            r->captureMidi(p.deviceMidi, offset, k, timeline);
            captureRoutedMidi(*r, p, k);
        }
        const auto next = p.rateEnabled ? livePos_ + k : loopC_.next(livePos_, livePos_ + k);
        if (detail::rateWrapped(p, livePos_, livePos_ + k, loopC_, true))
            detail::wrapTo(p, next, NodeClass::Live);
        livePos_ = next;
        liveStream_ += k;
        rtPos_.store(livePos_, std::memory_order_relaxed);
        rtTimeline_.store(p.rateSample(livePos_, true), std::memory_order_relaxed);
        effectivePlayrate_.store(
            p.rateEnabled
                ? p.timelines[1]->rate(livePos_ - 1 - p.outputLatency - p.rateBackendLatency)
                : 1.,
            std::memory_order_relaxed);
        timelineEpoch_.store(rtEpoch_, std::memory_order_release);
        publishRateClock(p, livePos_, liveStream_, rtEpoch_, true);
        rtStream_.store(liveStream_);
        rtPosEpoch_.store(rtEpoch_);
    }
    return k;
}

}  // namespace supple::engine

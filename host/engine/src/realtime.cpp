// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The engine as the main thread keeps it running (supple/engine/realtime.h):
// construction, the owner checks and the periodic service. The rest by subject
// in realtime_*.cpp.
#include "engine_impl.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <set>

#include "deadline_stats.h"
#include "device_smoothing.h"
#include "hardware_midi.h"
#include "live_workers.h"
#include "plan.h"
#include "plan_compile.h"
#include "recording.h"
#include "sync_runtime.h"
#include "workers.h"

namespace supple::engine {

// --- engine --------------------------------------------------------------------------

Engine::Impl::Impl(InstancePool& plugins, MediaCache& media, EngineOptions options)
    : plugins_(plugins), media_(media), start_{.options_ = options} {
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

Engine::Impl::~Impl() { stop(); }

DeadlineReport Engine::Impl::deadlines() const { return shared_.counters.deadlines_->snapshot(); }

#if SUPPLE_ENGINE_OWNER_CHECKS
void Engine::Impl::checkOwner(Owner owner) const noexcept {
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

Engine::Impl::CycleOwner::CycleOwner(OwnerThreads& o) noexcept
    : owners(o), previous(o.cycle.load(std::memory_order_relaxed)) {
    owners.cycle.store(std::this_thread::get_id(), std::memory_order_relaxed);
}

Engine::Impl::CycleOwner::~CycleOwner() { owners.cycle.store(previous, std::memory_order_relaxed); }
#endif

void Engine::Impl::setMidiPreferences(MidiPortPreferences inputs, MidiPortPreferences outputs) {
    control().midiInputsPreferences_ = std::move(inputs);
    control().midiOutputsPreferences_ = std::move(outputs);
    control().midiSettingsDirty_ = true;
}

std::uint32_t Engine::Impl::midiLeadFrames() const {
    return start_.hardwareMidi_ ? start_.hardwareMidi_->lead() : 0;
}

std::uint32_t Engine::Impl::midiLeadForOffset(std::size_t port, double offsetMs) const {
    const auto* plan = shared_.handoff.latestPlan_.load(std::memory_order_acquire);
    return plan ? static_cast<std::uint32_t>(detail::hardwareMidiLead(*plan, port, offsetMs)) : 0;
}

std::uint32_t Engine::Impl::outputLatency() const {
    return control().outputLatency_ + midiLeadFrames();
}

std::uint64_t Engine::Impl::midiPortDropped(bool output, std::size_t port) const {
    return start_.hardwareMidi_ ? start_.hardwareMidi_->dropped(output, port) : 0;
}

std::vector<model::Id> Engine::Impl::takeDirtyStates() {
    return std::exchange(control().dirtyStates_, {});
}

void Engine::Impl::armOutputWake(std::uint64_t epoch, std::int64_t stream) {
    outputAlarm_.set(epoch, stream);
    if (stream != INT64_MAX && playedStream(epoch) >= stream) notifyMain();
}

void Engine::Impl::service(const BackendStatus* device) {
    // The device's period and latencies now: a JACK period or latency may
    // move while the engine runs (the backend wakes the main thread).
    if (control().backend_) takeDevice(device ? *device : control().backend_->status());
    audition_.reclaim();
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
    launcher().service();
    // ADR-0096: modulation events that had to wait are reported, not lost.
    if (const auto deferred = pluginOutputs_.takeModulationDeferred())
        control().warnings_.push_back("modulation: " + std::to_string(deferred) +
                                      " events waited past their grid point for room in a block "
                                      "(modulation.events)");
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
            pluginOutputs_.dropIdle(fx, idle.dropped);
            for (const auto& event : idle.events) {
                PluginOutput output;
                output.fx = fx;
                output.planGeneration = generation;
                output.epoch = shared_.xport.epoch_.load(std::memory_order_acquire);
                output.patchSequence = shared_.handoff.patchSeq_.load(std::memory_order_relaxed);
                output.timelineSample = clock.sample;
                output.event = event;
                output.idle = true;
                pluginOutputs_.addIdle(output);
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

}  // namespace supple::engine

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// EngineApp's real-time engine: start and stop, the main-thread service, status and transport.
#include "app/plan_media.h"
#include "app_internal.h"
#include "launch_commit.h"
#include "rack_runtime.h"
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

namespace supple::engine {

namespace fs = std::filesystem;
using model::Id;

// --- real-time engine -----------------------------------------------------------------------

// --- EngineHost::Client -----------------------------------------------------------------------

std::unique_ptr<Engine> EngineApp::makeEngine(const EngineOptions& options) {
    auto engine = std::make_unique<Engine>(*pool_, media_, options);
    engine->setMidiPreferences(midiInputsPreferences_, midiOutputsPreferences_);
    return engine;
}

Status EngineApp::engineStarted(Engine& engine) {
    // The project's times in the device's frames.
    model::Session atRate = head();
    auto project = *atRate.project;
    project.sampleRate = engine.config().sampleRate;
    atRate.project = std::make_shared<const model::Project>(std::move(project));
    SUPPLE_TRY(model::validateNumeric(atRate));
    SUPPLE_TRY(transport_.engineStarted(engine, atRate));
    automation_.engineStarted(engine);
    captures_.engineStarted(engine);
    audition_.engineStarted(engine);
    applySync();  // before the first plan: a sync plan from the start (ADR-0071)
    SUPPLE_TRY(engine.load(head(), projectDir()));
    loadedHead_ = versions().head();
    return okStatus();
}

void EngineApp::engineStopping(CaptureEnd why) {
    captures_.engineStopping(why);
    automation_.engineStopping();
    audition_.engineStopping();
    planMedia_->reset();
}

void EngineApp::engineStopped(Result<std::vector<RecordedTake>> takes) {
    transport_.engineStopped(std::move(takes));
    pool_->prune(head());  // nothing processes now: replaced instances can go
    outputGestures_.clear();
    pendingOutputs_.clear();
    outputGeneration_ = outputPatches_ = outputEpoch_ = 0;
    outputDrops_ = voiceDrops_ = consumerDrops_ = 0;
    outputOverflow_ = overflowAll_ = false;
    overflowFx_.clear();
}

// --- main-thread service ------------------------------------------------------------

void EngineApp::tick() {
    mainWake_.drain();  // re-arm before inspecting producer queues
    audition_.service();
    std::erase_if(jobs_,
                  [](const auto& job) { return job.finished->load(std::memory_order_acquire); });
    if (planMedia_->service()) headChanged();
    if (clearScripts_ && scripts_ && !scripts_->active()) {
        scripts_->clear();
        clearScripts_ = false;
    }
    host_.service();
    const auto stateDirty = [this](Id fx) {
        if (std::find(pendingDirtyStates_.begin(), pendingDirtyStates_.end(), fx) ==
            pendingDirtyStates_.end())
            pendingDirtyStates_.push_back(fx);
    };
    if (engine()) {
        noteUnplayedEdit();
        transport_.service();
        serviceSync();  // what the sync master did, to the transport (ADR-0071)
        if (!history_.open() && automation_.updateHolds()) headChanged();  // a touch hold ended
    } else {
        for (const auto& fx : head().fx)
            if (pool_->service(fx.id).stateDirty) stateDirty(fx.id);
    }
    consumePluginOutputs();
    pollControl();  // a control's action may stop or replace the engine
    if (engine())
        for (const Id fx : engine()->takeDirtyStates()) stateDirty(fx);
    // Probes too own callback, FD and timer subscriptions. Their idle outputs describe the probe
    // only and never edit an FX.
    for (const auto& [id, instance] : scratch_) {
        instance->serviceMainThread();
        instance->takeNotifications();
        instance->takeIdleOutputs();
    }
    checkFailures();  // reaches subscribers without a client asking
    host_.followDevice();
    if (!history_.open()) captureFxStates(std::exchange(pendingDirtyStates_, {}));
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
    if (!autosaveDir().empty() && versions().heads() != autosaveHeads_)
        at(autosaveMs_ + kAutosaveIntervalMs);
    if (const auto retry = host_.nextRetry()) at(*retry);
    if (!history_.open())
        for (const auto& [key, commit] : learnCommits_) at(commit.lastMs + 300);
    if (!history_.open())
        if (const auto release = automation_.nextRelease()) at(*release);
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
        autosaveHeads_ = versions().heads();
        return;
    }
    // Autosave when the project (any branch) changed and an interval passed
    // since the last one.
    if (versions().heads() == autosaveHeads_ || now < autosaveMs_ + kAutosaveIntervalMs) return;
    autosave();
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

EngineStatus EngineApp::engineStatus() {
    EngineStatus st;
    checkFailures(&st);
    host_.report(st);
    st.midiInputs = midiPortsState(false);
    st.midiOutputs = midiPortsState(true);
    st.preparingAudio = planMedia_->preparing();
    st.preparationVersion = st.preparingAudio ? head().version : 0;
    st.preparedVersion = loadedHead_ ? loadedHead_->version : 0;
    st.preparationError = planMedia_->error();
    for (const auto& entry : head().fx)
        if (loadModeOf(entry.value->plugin) == LoadMode::Disable)
            st.disabledFx.push_back(entry.id.str());
    for (model::Id id : pool_->isolationFallbacks()) {
        const model::FxInstance* fx = head().fx.find(id);
        st.warnings.push_back((fx ? fx->plugin.name : id.str()) + " (" + id.str() +
                              ") runs in process: no plug-in bridge was found for the plug-in "
                              "isolation preference; reinstall, or choose In the app");
    }
    for (const model::Id& id : pool_->bridgeThreadsRefused())
        st.bridgeThreadsRefused.push_back(id.str());
    st.dropped = static_cast<std::int64_t>(outputDrops_ + consumerDrops_);
    st.voiceDropped = static_cast<std::int64_t>(voiceDrops_);
    st.sync = syncReport();
    return st;
}

std::vector<MeterReading> EngineApp::meters() {
    if (!engine()) return {};
    const std::shared_ptr<MeterBank> bank = engine()->meterBank();
    if (!bank) return {};
    const Engine::MeterClock clock = engine()->meterClock();
    return bank->read(clock.epoch, clock.heardStream);
}

std::uint64_t EngineApp::meterActivitySequence() const {
    const auto bank = engine() ? engine()->meterBank() : nullptr;
    return bank ? bank->activitySequence() : 0;
}

void EngineApp::armMeterActivity(std::uint64_t observed, float minimumPeak) {
    if (engine())
        if (const auto bank = engine()->meterBank()) bank->armActivity(observed, minimumPeak);
}

}  // namespace supple::engine

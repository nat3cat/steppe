// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// EngineApp's real-time engine: start and stop, the main-thread service, status and transport.
#include "app/midi_learn.h"
#include "app/plan_media.h"
#include "playback/meters.h"
#include "supple/engine/app.h"
#include "supple/model/numeric.h"

#if !defined(_WIN32)
#include <poll.h>
#endif
#include <algorithm>
#include <chrono>
#include <optional>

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
    sync_.engineStarted(engine);
    planMedia_->begin(head(), projectDir(), engine.config().sampleRate,
                      engine.options().mediaWaitMs);
    SUPPLE_TRY(engine.load(head(), projectDir()));
    loadedHead_ = versions().head();
    transport_.engineLoaded();
    return okStatus();
}

Result<host::Instance*> EngineApp::instanceFor(Id fx) {
    const auto* found = head().fx.find(fx);
    auto* running = instanceOf(fx);
    if (!found || (!running && engine()))
        return Error("engine.no_instance", fx.str() + " does not run", "/fx/" + fx.str(),
                     "engine.status says which effects failed, and why");
    if (engine()) return running;
    auto made = pool_->get(fx, *found, head());  // with what was edited since it last ran
    pool_->prune(head());
    return made;
}

void EngineApp::engineStopping(CaptureEnd why) {
    edits_.writeHeld();
    transport_.engineStopping(why);
    captures_.engineStopping(why);
    automation_.engineStopping();
    audition_.engineStopping();
    sync_.engineStopping();
    planMedia_->reset();
}

void EngineApp::engineStopped(Result<std::vector<RecordedTake>> takes) {
    transport_.engineStopped(std::move(takes));
    automation_.engineStopped();
    pool_->prune(head());  // nothing processes now: replaced instances can go
    edits_.engineStopped();
}

// --- main-thread service ------------------------------------------------------------

void EngineApp::tick() {
    mainWake_.drain();  // re-arm before inspecting producer queues
    audition_.service();
    jobs_.reap();
    if (planMedia_->service()) headChanged();
    if (clearScripts_ && !scripts_->active()) {
        scripts_->clear();
        clearScripts_ = false;
    }
    host_.service();
    if (engine()) {
        noteUnplayedEdit();
        if (const auto unread = engine()->takeDiskError()) {
            if (unread->code == "media.cache")
                headChanged();  // makes the converted file again
            else
                emit("engine.error", cmd::encodeError(*unread));
        }
        transport_.service();
        sync_.service();  // what the sync master did, to the transport
        if (!history_.open()) {
            automation_.service();  // a touch ended
            if (automation_.updateHolds()) headChanged();
        }
    }
    edits_.service();
    pollControl();  // a control's action may stop or replace the engine
    // Probes too own callback, FD and timer subscriptions. Their idle outputs describe the probe
    // only and never edit an FX.
    for (const auto& [id, instance] : plugins_.probes()) {
        instance->serviceMainThread();
        instance->takeNotifications();
        instance->takeIdleOutputs();
    }
    failures_.check(*pool_);  // reaches subscribers without a client asking
    host_.followDevice();
    edits_.captureChanged();
    if (!history_.open()) serviceSave();
    serviceAutosave();
    if (commands_) commands_->flushJobEvents();
    // What the tick emitted (fx.failed, engine.restarting, …) reaches scripts
    // now, not after some later command.
    if (!clearScripts_) scripts_->deliver();
}

std::uint64_t EngineApp::serviceClockMs() const {
    if (fixedClock_) return fixedClock_;
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}
std::vector<host::Instance*> EngineApp::serviceInstances() const {
    auto out = pool_->instances();
    for (const auto& [id, instance] : plugins_.probes()) out.push_back(instance.get());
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
    if (const auto due = autosaveDueMs()) at(*due);
    if (const auto retry = host_.nextRetry()) at(*retry);
    if (const auto passes = transport_.nextPasses()) at(*passes);
    if (const auto stop = sync_.nextStop()) at(*stop);
    if (const auto left = engine() ? engine()->launchCaptureLeft() : std::nullopt)
        at(now + engine()->deviceMs(*left));
    if (const auto settle = edits_.nextSettle()) at(*settle);
    if (!history_.open())
        if (const auto due = learn_->nextCommitMs()) at(*due);
    if (!history_.open())
        for (const auto& next : {automation_.nextRelease(), automation_.nextRound()})
            if (next) at(*next);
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

EngineStatus EngineApp::engineStatus() {
    EngineStatus st;
    failures_.check(*pool_, &st);
    host_.report(st);
    st.midiInputs = midiPortsState(false);
    st.midiOutputs = midiPortsState(true);
    st.preparingAudio = planMedia_->preparing();
    st.preparationVersion = st.preparingAudio ? head().version : 0;
    st.preparedVersion = loadedHead_ ? loadedHead_->version : 0;
    st.preparationError = planMedia_->error();
    for (const auto& entry : head().fx)
        if (plugins_.modeOf(entry.value->plugin) == LoadMode::Disable)
            st.disabledFx.push_back(entry.id.str());
    for (model::Id id : pool_->isolationFallbacks()) {
        const model::FxInstance* fx = head().fx.find(id);
        st.warnings.push_back((fx ? fx->plugin.name : id.str()) + " (" + id.str() +
                              ") runs in process: no plug-in bridge was found for the plug-in "
                              "isolation preference; reinstall, or choose In the app");
    }
    for (const model::Id& id : pool_->bridgeThreadsRefused())
        st.bridgeThreadsRefused.push_back(id.str());
    st.dropped = static_cast<std::int64_t>(edits_.dropped());
    st.voiceDropped = static_cast<std::int64_t>(edits_.voicesDropped());
    st.sync = sync_.report();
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

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/engine_host.h"
#include <algorithm>
#include <utility>
#include "app/page_fault_watch.h"
#include "app/runtime_protection.h"
#include "app/song_place.h"
#include "playback/meters.h"
#include "supple/engine/dummy_backend.h"
#include "supple/engine/jack.h"
#include "supple/product.h"

namespace supple::engine {
namespace {
constexpr std::uint64_t kRestartGiveUpMs = 30'000;
// What is in the cache is there by then, and nobody has begun to wait for the window.
constexpr double kMediaWaitMs = 250;

struct Device {
    std::unique_ptr<Backend> backend;
    BackendConfig config;
};

Result<Device> openDevice(const AppOptions& app, std::string_view kind, std::uint32_t block,
                          double projectRate, const EngineDeviceOptions& device) {
    BackendConfig config;
    config.sampleRate = device.rate > 0 ? device.rate : projectRate;
    config.blockSize = block;
    config.inputs = 2;          // at least the device's first stereo pair, for recording
    config.midiOutputs = true;  // device output API (ADR-0068); routing is separate
    config.midiInputs = true;   // its MIDI inputs, for MIDI tracks
    if (kind == "jack") {
#if defined(__linux__)
        JackOptions o;
        o.clientName = std::string(product::kSlug);
        o.library = app.jackLibrary;
        o.requestRate = device.rate;  // an explicit rate is asked of the graph
        o.forceGraph = device.forceGraph;
        const auto ports = [](const Result<std::vector<std::string>>& names, std::size_t most,
                              std::uint32_t otherwise) {
            if (!names || names->empty()) return otherwise;
            return static_cast<std::uint32_t>(std::clamp<std::size_t>(names->size(), 2, most));
        };
        // One input per physical capture port, so any device input can feed a track, and one
        // output per physical playback port, so any master can play to any of them (ADR-0056).
        config.inputs = ports(JackBackend::captureNames(o), model::kMaxDeviceInputs, config.inputs);
        config.outputs = device.outputs > 0 ? device.outputs
                                            : ports(JackBackend::playbackNames(o),
                                                    model::kMaxDeviceOutputs, config.outputs);
        return Device{std::make_unique<JackBackend>(o), config};
#else
        return Error("backend.unsupported", "the JACK backend is unavailable on this platform",
                     "/backend", "select portaudio for a native device, or dummy without a device");
#endif
    }
    if (kind == "portaudio") {
        config.inputs = device.inputs;
        config.outputs = device.outputs > 0 ? device.outputs : 2;
        PortAudioOptions native = device.native;
        native.changeDeviceRate = device.rate > 0;  // an explicit rate is asked of the device
        return Device{std::make_unique<PortAudioBackend>(native), config};
    }
    if (kind == "dummy") {
        config.outputs = device.outputs > 0 ? device.outputs : 2;
        return Device{std::make_unique<DummyBackend>(
                          DummyBackend::Options{.mode = DummyBackend::Mode::Thread,
                                                .paced = true,
                                                .midiOutputPorts = app.dummyMidiOutputs,
                                                .midiPorts = app.dummyMidiInputs}),
                      config};
    }
    return Error("engine.backend", "unknown backend " + std::string(kind), {},
                 "select jack, portaudio or dummy");
}

Error alreadyRunning() {
    return Error("engine.running", "the engine is already running", {},
                 "use engine.stop before changing the backend or starting another engine");
}

// The device's fields, from one status read (report, device).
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
    r.diskMisses = static_cast<std::int64_t>(engine.diskMisses());
    r.restartNeeded = b.restartNeeded;
    r.deadline = engine.deadlines();
    return r;
}
}  // namespace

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

EngineHost::EngineHost(const AppEnv& env, MainThreadWake& wake, Client& client)
    : env_(env),
      wake_(wake),
      client_(client),
      protections_(std::make_unique<detail::RuntimeProtection>(env.options.runtimeProtectionOps)),
      faults_(std::make_unique<detail::PageFaultWatch>()) {}
EngineHost::~EngineHost() = default;

// --- starting and stopping -----------------------------------------------------------------

Status EngineHost::start(Backend& backend, const BackendConfig& config,
                         const EngineOptions& options) {
    if (engine_) return alreadyRunning();
    SUPPLE_TRY(launch(backend, config, options));
    recipe_ = SuppliedDevice{&backend, engine_->config(), options};
    return okStatus();
}

Status EngineHost::start(std::string_view backend, std::uint32_t block, bool anticipative,
                         const EngineDeviceOptions& options) {
    if (engine_) return alreadyRunning();
    auto device = openDevice(env_.options, backend, block, client_.projectRate(), options);
    if (!device) return std::move(device).error();
    SUPPLE_TRY(launch(*device->backend, device->config,
                      {.anticipative = anticipative,
                       .hybridScheduling = options.hybridScheduling,
                       .mediaWaitMs = kMediaWaitMs}));
    ownedBackend_ = std::move(device->backend);
    // By name: the device may be gone when the engine starts again, and this backend with it.
    recipe_ = OwnedDevice{std::string(backend), block, anticipative, options};
    return okStatus();
}

Status EngineHost::launch(Backend& backend, const BackendConfig& config,
                          const EngineOptions& options) {
    EngineOptions effective = options;
    if (effective.workers < 0 && audioThreadLimit_ > 0)
        effective.workers = static_cast<int>(audioThreadLimit_ - 1);
    effective.hybridScheduling = effective.hybridScheduling && hybridScheduling_;
    engine_ = client_.makeEngine(effective);
    engine_->setMainThreadWake(wake_);
    backend.setMainThreadWake(&wake_);
    backend_ = &backend;
    if (Status started = engine_->start(backend, config); !started) {
        retire();
        return started;
    }
    if (Status ready = client_.engineStarted(*engine_); !ready) {
        halt(CaptureEnd::EngineStop);
        return ready;
    }
    askedOptions_ = options;
    restart_.reset();
    protections_->start();
    faults_->start(*engine_);
    return okStatus();
}

void EngineHost::retire() {
    retiredPlans_ += engine_->planGeneration() + 1;
    engine_.reset();
    polled_.reset();
    protections_->stop();
    faults_->stop();
    backend_->setMainThreadWake(nullptr);
    backend_ = nullptr;
}

void EngineHost::halt(CaptureEnd why) {
    client_.engineStopping(why);
    engine_->stop();
    auto takes = engine_->stopRecording();
    engine_->service();
    retire();
    client_.engineStopped(std::move(takes));
}

void EngineHost::stop() {
    restart_.reset();
    if (engine_) halt(CaptureEnd::EngineStop);
    ownedBackend_.reset();
}

void EngineHost::suspend() {
    if (!engine_) return;
    suspended_ = Suspended{backend_, engine_->config()};
    halt(CaptureEnd::None);
}

Status EngineHost::resume() {
    const auto device = std::exchange(suspended_, std::nullopt);
    if (!device) return okStatus();
    // The options as they were asked for: a new engine follows today's preferences.
    const EngineOptions options = askedOptions_;
    Status started = launch(*device->backend, device->config, options);
    if (!started) ownedBackend_.reset();
    return started;
}

std::uint64_t EngineHost::plansPublished() const {
    return retiredPlans_ + (engine_ ? engine_->planGeneration() : 0);
}

// --- following the device ------------------------------------------------------------------

void EngineHost::service() {
    polled_.reset();
    if (!engine_) return;
    polled_ = backend_->status();
    engine_->service(&*polled_);
    faults_->note(*engine_);  // a callback thread may appear long after the start
    // The idle-latency request is held while a bridged plug-in plays live.
    (void)protections_->setBridgedLive(engine_->bridgedLive(), true);
}

void EngineHost::followDevice() {
    if (!engine_) {
        if (restart_) retryRestart();
        return;
    }
    const BackendStatus device = polled_ ? *polled_ : backend_->status();
    polled_.reset();
    if (device.restartNeeded)
        beginRestart(device.restartReason.empty() ? std::string("the device changed")
                                                  : std::string(device.restartReason));
}

std::optional<std::uint64_t> EngineHost::nextRetry() const {
    if (!restart_) return {};
    return std::min(restart_->retryAt, restart_->until);
}

void EngineHost::forgetPosition() {
    if (restart_) restart_->seconds = 0;
}

void EngineHost::beginRestart(std::string reason) {
    const double seconds = engine_->transport().seconds;
    const auto heard = engine_->latestSession();
    const std::uint64_t now = env_.serviceMs();
    halt(CaptureEnd::Device);
    ownedBackend_.reset();
    restart_ = Restart{.reason = std::move(reason),
                       .error = {},
                       .seconds = seconds,
                       .heard = heard,
                       .until = now + kRestartGiveUpMs,
                       .retryAt = now};
    emitRestart("engine.restarting", json::Value::object({{"reason", restart_->reason}}));
}

void EngineHost::retryRestart() {
    const std::uint64_t now = env_.serviceMs();
    if (now >= restart_->until) return giveUpRestart();
    if (now < restart_->retryAt) return;
    const Restart pending = *restart_;  // a start that succeeds ends the restart
    const auto recipe = recipe_;
    Status started = okStatus();
    if (const auto* owned = std::get_if<OwnedDevice>(&recipe))
        started = start(owned->backend, owned->block, owned->anticipative, owned->options);
    else if (const auto* supplied = std::get_if<SuppliedDevice>(&recipe))
        started = start(*supplied->backend, supplied->config, supplied->options);
    if (started) {
        // Playback stays stopped, at the position it had, in the tempo of now. The event says when
        // the device has not taken that position by the end of the tick.
        const auto loaded = engine_->latestSession();
        engine_->seek(pending.heard && loaded
                          ? detail::keptPlace(pending.seconds, *pending.heard->timeMap, *loaded)
                          : pending.seconds);
        if (!engine_->awaitTransport())
            env_.emit(
                "engine.error",
                json::Value::object({{"reason", pending.reason},
                                     {"restarted", true},
                                     {"error",
                                      "the engine restarted, but the device has not yet taken the "
                                      "restored position; it stays queued"}}));
        return;
    }
    restart_->error = started.error().toString();
    const std::uint64_t finished = env_.serviceMs();
    if (finished >= restart_->until) return giveUpRestart();
    restart_->backoff =
        restart_->backoff == 0 ? 250 : std::min<std::uint64_t>(restart_->backoff * 2, 4000);
    restart_->retryAt = finished + restart_->backoff;
}

void EngineHost::giveUpRestart() {
    const Restart failed = *std::exchange(restart_, std::nullopt);
    emitRestart(
        "engine.error",
        json::Value::object(
            {{"reason", failed.reason},
             {"error", failed.error.empty() ? "device restart deadline expired" : failed.error}}));
}

void EngineHost::emitRestart(std::string_view topic, json::Value event) {
    if (auto warning = client_.keptCaptureWarning()) {
        event["warnings"] = json::Value::array();
        event["warnings"].push_back(std::move(*warning));
    }
    env_.emit(topic, std::move(event));
}

// --- settings and status -------------------------------------------------------------------

Status EngineHost::setAudioThreadLimit(unsigned limit) {
    if (limit > 64)
        return Error("engine.audio_threads", "audio processing thread limit is out of range",
                     "/audio_threads", "use 0 for Automatic or an integer from 1 to 64");
    audioThreadLimit_ = limit;
    return okStatus();
}

Status EngineHost::setMemoryLock(bool requested) {
    return protections_->setMemoryLock(requested, engine_ != nullptr);
}

const RuntimeProtectionStatus& EngineHost::memoryLock() const { return protections_->memoryLock(); }

Status EngineHost::setPreventDeepIdle(bool requested) {
    return protections_->setPreventDeepIdle(requested, engine_ != nullptr);
}

const RuntimeProtectionStatus& EngineHost::cpuIdleLatency() const {
    return protections_->cpuIdleLatency();
}

DeviceReadout EngineHost::device() const {
    if (!engine_) return {};
    return readDevice(*engine_, *backend_, backend_->status());
}

void EngineHost::report(EngineStatus& st) {
    st.memoryLock = protections_->memoryLock();
    st.cpuIdleLatency = protections_->cpuIdleLatency();
    st.thpOptOut = protections_->thpOptOut();
    const auto warn = [&](const RuntimeProtectionError& error) {
        st.warnings.push_back(error.message + "; " + error.hint);
    };
    if (st.thpOptOut.error) warn(*st.thpOptOut.error);
    // An automatic hold that failed is no warning: audio plays without it, and on many systems
    // only root may make the request.
    if (st.cpuIdleLatency.error && st.cpuIdleLatency.requested) warn(*st.cpuIdleLatency.error);
    if (st.memoryLock.error) warn(*st.memoryLock.error);
    if (!engine_) return;

    const BackendStatus device = backend_->status();
    static_cast<DeviceReadout&>(st) = readDevice(*engine_, *backend_, device);
    faults_->note(*engine_);
    st.audioPageFaults = faults_->read();
    st.planLatency = engine_->outputLatency();
    st.cycles = static_cast<std::int64_t>(engine_->cycles());
    st.modulationDeferred = static_cast<std::int64_t>(engine_->modulationDeferred());
    st.bridgeTiming = bridgeTimingStatus(host::bridgeTiming().live, engine_->bridgeOverruns());

    st.midiLeadFrames = engine_->midiLeadFrames();
    const BackendMidi& midi = backend_->midi();
    st.midiDropped = static_cast<std::int64_t>(midi.inputDropped());
    st.midiWarnings = midi.inputs().warnings;
    st.midiOutDropped = static_cast<std::int64_t>(midi.outputDropped());
    st.midiOutputWarnings = midi.outputs().warnings;
    st.midiOutputLatency = backend_->midiOutputLatency();
    for (const auto* list : {&st.midiOutputWarnings, &st.midiWarnings})
        for (const auto& warning : *list)
            st.warnings.push_back(warning.device + ": " + warning.message + " (" +
                                  std::to_string(warning.osError) + "); " + warning.hint);
    st.midiDevicesChanged = device.midiDevicesChanged;
    if (st.midiDevicesChanged)
        st.midiDevicesMessage = "MIDI devices changed; restart the engine to pick up the new set";

    st.anticipative = engine_->options().anticipative;
    st.liveHelpers = engine_->liveHelpers();
    const auto threadClass = [](ThreadPolicy p) { return ThreadClass{p.kind, p.priority}; };
    const Engine::Scheduling& scheduling = engine_->scheduling();
    st.scheduling = {threadClass(scheduling.callback), threadClass(scheduling.live),
                     threadClass(scheduling.renderer), threadClass(scheduling.background)};
    st.cpuPlacement = scheduling.placement;
    const WorkgroupStatus group = backend_->workgroup();
    st.workgroup = {group.state,   group.joined,  group.failed,
                    group.osError, group.message, group.hint};
    const auto warnings = engine_->warnings();
    st.warnings.insert(st.warnings.end(), warnings.begin(), warnings.end());
    if (const std::shared_ptr<MeterBank> bank = engine_->meterBank()) {
        st.meterDrops.renderer = static_cast<std::int64_t>(bank->droppedRenderer());
        st.meterDrops.callback = static_cast<std::int64_t>(bank->droppedCallback());
    }
}

}  // namespace supple::engine

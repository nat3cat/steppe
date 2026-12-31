// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The rules that hold for every plug-in, whatever runs it (backend.h): the order of calls,
// quarantine, the mono adaptation, restarts, and the scopes that tell a crash report which
// plug-in a thread was in.
#include "supple/host/instance.h"
#include "supple/host/bridge.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "backend.h"
#include "bridge_notifications.h"
#include "clap_backend.h"
#include "clap_library.h"
#include "editor_platform.h"
#include "midi_output.h"
#include "platform.h"
#include "plugin_log.h"
#include "remote_instance.h"
#include "signals.h"
#include "supple/diagctx/inventory.h"
#include "supple/diagctx/scope.h"
#include "supple/host/presets.h"
#include "vst3_backend.h"

namespace supple::host {

namespace {

using diagctx::Entry;

// Marks the calling thread as inside an entry of an instance in the execution table until
// the end of the scope. A bridged instance forwards its entries to its bridge, so they are
// recorded as bridge calls.
struct MainEntry : diagctx::MainScope {
    MainEntry(std::uint32_t cell, bool isolated, Entry kind,
              const void* frame = __builtin_frame_address(0)) noexcept
        : diagctx::MainScope(cell, isolated ? Entry::BridgeCall : kind, frame) {}
};
// The same for the entries the audio thread makes.
struct AudioEntry : diagctx::AudioScope {
    AudioEntry(std::uint32_t cell, bool isolated, Entry kind,
               const void* frame = __builtin_frame_address(0)) noexcept SUPPLE_RT
        : diagctx::AudioScope(cell, isolated ? Entry::BridgeCall : kind, frame) {}
};
static_assert(diagctx::kNoCell == 0xffffffffu);
static_assert(std::atomic<Instance::ProcessFault>::is_always_lock_free);

bool isVst3(const PluginInfo& info) {
    return info.format == "vst3" || info.id.starts_with("vst3:");
}

// Tells the run's record (ADR-0083) what the instance in `cell` is. Only the plug-in's
// own descriptor strings go: never its path, a project name or anything the user typed.
void announceInstance(std::uint32_t cell, const PluginInfo& info, bool isolated,
                      std::uint64_t image, std::uint16_t bridge) noexcept {
    diagctx::announce(cell,
                      isVst3(info) ? diagctx::InstanceKind::Vst3 : diagctx::InstanceKind::Clap,
                      diagctx::InstanceOrigin::Foreign,
                      isolated ? diagctx::InstanceMode::Bridged : diagctx::InstanceMode::InProcess,
                      diagctx::InstanceState::Loading, image,
                      {info.name, info.vendor, info.version, info.id}, bridge);
}

std::string faultMessage(Instance::ProcessFault fault) {
    switch (fault) {
        case Instance::ProcessFault::Error:
            return "the plugin reported a processing error";
        case Instance::ProcessFault::NonFinite:
            return "the plugin produced non-finite audio output";
        case Instance::ProcessFault::None:
            break;
    }
    return {};
}
Error faultError(Instance::ProcessFault fault) {
    return Error(fault == Instance::ProcessFault::NonFinite ? "host.plugin_nonfinite"
                                                            : "host.plugin_process",
                 faultMessage(fault), {}, "re-create this instance to recover");
}
Error noSemantics(const PluginInfo& info) {
    return Error("host.semantic.unsupported", info.id + " has no semantic-params extension");
}
Error noTraces(const PluginInfo& info) {
    return Error("host.trace.unsupported", info.id + " offers no traces here", {},
                 "it needs com.suppleaudio.trace/1, in process");
}
Error noPicture(const PluginInfo& info) {
    return Error("host.picture.unsupported",
                 info.id + " cannot draw its editor without a window here", {},
                 "it needs com.suppleaudio.editor-picture/1, in process");
}

void silence(float* const* channels, std::uint32_t from, std::uint32_t to,
             std::uint32_t frames) SUPPLE_RT {
    for (std::uint32_t c = from; channels && c < to; ++c)
        if (channels[c]) std::fill_n(channels[c], frames, 0.0f);
}

}  // namespace

Error withPluginLog(Error error, std::span<const std::string> log) {
    constexpr std::size_t kLines = 20;
    for (const auto& line : log.last(std::min(log.size(), kLines)))
        error.details.emplace_back("plugin.log", line);
    return error;
}

json::Value statusFailure(const Error& error) {
    const auto either = [](const std::string& text, const char* fallback) {
        return text.empty() ? std::string(fallback) : text;
    };
    json::Value p = json::Value::object();
    p["code"] = either(error.code, "host.status");
    p["message"] = either(error.message, "The plugin's current problems could not be read.");
    p["scope"] = "host";
    p["hint"] = either(error.hint, "Restart or replace the plugin, then inspect it again.");
    p["silent"] = false;
    json::Value list = json::Value::array();
    list.push_back(std::move(p));
    return list;
}

// --- creation and destruction ---------------------------------------------------------------

Instance::Cell::~Cell() {
    diagctx::announceRemove(id_);
    diagctx::releaseCell(id_);
}
void Instance::Cell::acquire() noexcept { id_ = diagctx::acquireCell(); }

Instance::Instance() : signals_(std::make_unique<Signals>()), log_(std::make_unique<PluginLog>()) {}

Result<std::unique_ptr<Instance>> Instance::create(const PluginInfo& info,
                                                   const HostIdentity& identity, bool isolated,
                                                   std::shared_ptr<BridgeProcess> bridge) {
    // The bridge exists before the instance is announced, which says in which one it runs.
    if (isolated && !bridge) {
        auto made = createBridgeProcess();
        if (!made) return std::move(made).error();
        bridge = std::move(*made);
    }
    // The instance exists first, so that everything of the plug-in's, its library and its
    // constructor included, runs inside its Create entry. A failure destroys both.
    std::unique_ptr<Instance> self(new Instance());
    self->info_ = info;
    self->cell_.acquire();
    announceInstance(self->cell_.id(), info, isolated, 0,
                     bridge ? bridge->ordinal() : std::uint16_t{0});
    MainEntry creating(self->cell_.id(), isolated, Entry::Create);
    auto backend = self->makeBackend(identity, isolated, std::move(bridge));
    if (!backend) return std::move(backend).error();
    self->backend_ = std::move(*backend);
    self->ports_ = self->backend_->ports();
    self->info_.semantic = self->backend_->semantic();
    diagctx::announceState(self->cell_.id(), diagctx::InstanceState::Inactive);
    return self;
}

Result<std::unique_ptr<Backend>> Instance::makeBackend(const HostIdentity& identity, bool isolated,
                                                       std::shared_ptr<BridgeProcess> bridge) {
    const auto made = [](auto result) -> Result<std::unique_ptr<Backend>> {
        if (!result) return std::move(result).error();
        return std::unique_ptr<Backend>(std::move(*result));
    };
    if (isolated) {
        auto remote = RemoteInstance::create(info_, identity, std::move(bridge), *signals_, *log_);
        if (remote) remote_ = remote->get();
        return made(std::move(remote));
    }
    if (isVst3(info_)) {
        info_.format = "vst3";
        return made(Vst3Backend::create(info_, identity, *signals_, *log_));
    }
    auto library = Library::open(info_.path);
    if (!library) return std::move(library).error();
    // Now the record can say which binary the plug-in comes from.
    announceInstance(cell_.id(), info_, false, (*library)->image(), 0);
    return made(ClapBackend::create(std::move(*library), info_.id, identity, *signals_, *log_));
}

Instance::~Instance() {
    MainEntry destroying(cell_.id(), isolated(), Entry::Destroy);
    signals_->setMain(nullptr);
    signals_->setAudio(nullptr);
    if (!backend_) return;
    closeEditor();  // the editor goes before the plug-in
    // The audio thread should have stopped it: that it has not is the caller's mistake.
    if (processing_) stopProcessing();
    deactivate();
    backend_.reset();
}

const clap_plugin_t* Instance::raw() const { return backend_->raw(); }

// --- faults and the bridge ------------------------------------------------------------------

Instance::ProcessFault Instance::processFault() const noexcept SUPPLE_RT {
    return processFault_.load(std::memory_order_acquire);
}

bool Instance::quarantine(ProcessFault reason) noexcept SUPPLE_RT {
    if (reason == ProcessFault::None) return false;
    ProcessFault expected = ProcessFault::None;
    if (!processFault_.compare_exchange_strong(expected, reason, std::memory_order_acq_rel,
                                               std::memory_order_acquire))
        return false;
    signals_->notifyMain();
    return true;
}

bool Instance::failed() const { return faulted() || (remote_ && remote_->failed()); }

std::string Instance::failure() const {
    if (faulted()) return faultMessage(processFault());
    return remote_ ? remote_->failure() : std::string();
}

int Instance::bridgePid() const { return remote_ ? remote_->bridgePid() : -1; }
void Instance::setCallDeadlineMs(int ms) {
    if (remote_) remote_->setCallDeadlineMs(ms);
}
int Instance::callDeadlineMs() const { return remote_ ? remote_->callDeadlineMs() : 0; }
void Instance::abandonBridge() {
    if (remote_) remote_->abandon();
}
bool Instance::bridgeThreadRefused() const { return remote_ && remote_->classRefused(); }
std::string Instance::bridgeIncident() const {
    return remote_ ? remote_->incident() : std::string();
}

// --- lifecycle ------------------------------------------------------------------------------

bool Instance::followsKeyActivation() const { return backend_->keyFollowsActivation(); }

Status Instance::setSidechainActive(bool on) {
    if (active_)
        return Error("host.sidechain", "the key can change only while the plug-in is inactive");
    keyActive_ = on && ports_.key > 0;
    return okStatus();
}

Status Instance::setRenderMode(RenderMode mode) {
    if (active_)
        return Error("host.render_mode",
                     "the render mode can change only while the plug-in is inactive");
    renderMode_ = mode;
    return okStatus();
}

Status Instance::activate(double sampleRate, std::uint32_t minFrames, std::uint32_t maxFrames) {
    if (faulted()) return faultError(processFault());
    MainEntry entry(cell_.id(), isolated(), Entry::Activate);
    modulationEpoch_.fetch_add(1, std::memory_order_relaxed);
    if (!std::isfinite(sampleRate) || sampleRate <= 0 || minFrames == 0 || minFrames > maxFrames)
        return Error("host.activate", "invalid sample rate or block-size range", {},
                     "use a finite positive rate and 0 < minFrames <= maxFrames");
    if (active_) return okStatus();
    const auto status =
        backend_->activate({sampleRate, minFrames, maxFrames, keyActive_, renderMode_});
    // The audio ports the plug-in settled on, also when it then refused: the engine sizes its
    // channels from this and refuses a plan it cannot serve. The note ports stay as they were
    // when it was made: an audio thread may ask for them while the plug-in restarts.
    const PluginPorts& settled = backend_->ports();
    ports_.in = settled.in;
    ports_.out = settled.out;
    ports_.outPastPair = settled.outPastPair;
    ports_.key = settled.key;
    ports_.aux = settled.aux;
    keyActive_ = keyActive_ && ports_.key > 0;
    if (!status) return status;
    monoIn_.assign(ports_.in == 1 ? maxFrames : 0, 0.0f);
    active_ = true;
    cameBack(backend_->latency());
    sampleRate_ = sampleRate;
    minFrames_ = minFrames;
    maxFrames_ = maxFrames;
    diagctx::announceState(cell_.id(), diagctx::InstanceState::Active);
    return okStatus();
}

void Instance::cameBack(std::uint32_t latency) {
    activeLatency_.store(latency, std::memory_order_release);
    activations_.fetch_add(1, std::memory_order_release);
}

void Instance::deactivate() {
    MainEntry entry(cell_.id(), isolated(), Entry::Deactivate);
    if (!active_) return;
    if (processing_) {
        log_->add("host: deactivate() ignored while processing");
        return;
    }
    backend_->deactivate();
    active_ = false;
    diagctx::announceState(cell_.id(), diagctx::InstanceState::Inactive);
}

void Instance::restart() {
    const double sampleRate = sampleRate_;
    const std::uint32_t minFrames = minFrames_, maxFrames = maxFrames_;
    deactivate();
    if (auto status = activate(sampleRate, minFrames, maxFrames); !status)
        restartError_ = status.error();
}

void Instance::leave(bool leaves) {
    if (!leaves) returns_.fetch_add(1, std::memory_order_release);
    leaving_.store(leaves, std::memory_order_release);
}

std::uint32_t Instance::latency() const {
    MainEntry entry(cell_.id(), isolated(), Entry::Params);
    return active_ ? backend_->latency() : 0;
}

std::uint32_t Instance::tail() const {
    if (faulted()) return 0;
    MainEntry entry(cell_.id(), isolated(), Entry::Params);
    return backend_->tail();
}

bool Instance::reportsTail() const { return backend_->reportsTail(); }

// --- parameters -----------------------------------------------------------------------------

std::vector<ParamInfo> Instance::params() const {
    MainEntry entry(cell_.id(), isolated(), Entry::Params);
    return backend_->params();
}

Result<double> Instance::paramValue(std::uint32_t id) const {
    MainEntry entry(cell_.id(), isolated(), Entry::Params);
    return backend_->paramValue(id);
}

Result<std::string> Instance::paramText(std::uint32_t id, double hostValue) const {
    MainEntry entry(cell_.id(), isolated(), Entry::Params);
    return backend_->paramText(id, hostValue);
}

Result<double> Instance::paramFromText(std::uint32_t id, std::string_view text) const {
    MainEntry entry(cell_.id(), isolated(), Entry::Params);
    return backend_->paramFromText(id, text);
}

bool Instance::paramsNormalized() const { return info_.format == "vst3"; }

Result<double> Instance::normalizedParam(std::uint32_t id, double plain) const {
    MainEntry entry(cell_.id(), isolated(), Entry::Params);
    return backend_->normalizedParam(id, plain);
}

Result<double> Instance::plainParam(std::uint32_t id, double normalized) const {
    MainEntry entry(cell_.id(), isolated(), Entry::Params);
    return backend_->plainParam(id, normalized);
}

Status Instance::setParam(std::uint32_t id, double hostValue) {
    if (faulted()) return faultError(processFault());
    MainEntry entry(cell_.id(), isolated(), Entry::Params);
    SUPPLE_TRY(backend_->setParam(id, hostValue));
    // The next block delivers it: a stage that sleeps or is bypassed has to run one. An inactive
    // VST3 keeps it until its first.
    editsQueued_.store(true, std::memory_order_release);
    if (active_) signals_->notifyAudio();
    return okStatus();
}

// --- the semantic view and other documents --------------------------------------------------

Result<json::Value> Instance::semanticSchema() {
    MainEntry entry(cell_.id(), isolated(), Entry::Semantic);
    if (!backend_->semantic()) return noSemantics(info_);
    auto schema = backend_->semanticSchema();
    info_.semantic = backend_->semantic();
    return schema;
}

Result<std::string> Instance::getPatch(bool changedOnly) {
    MainEntry entry(cell_.id(), isolated(), Entry::Semantic);
    if (!backend_->semantic()) return noSemantics(info_);
    return backend_->getPatch(changedOnly);
}

Status Instance::setPatch(std::string_view json, std::uint32_t mode) {
    MainEntry entry(cell_.id(), isolated(), Entry::Semantic);
    modulationEpoch_.fetch_add(1, std::memory_order_relaxed);
    if (!backend_->semantic()) return noSemantics(info_);
    return backend_->setPatch(json, mode);
}

Result<std::string> Instance::describe(bool changedOnly) {
    MainEntry entry(cell_.id(), isolated(), Entry::Semantic);
    if (!backend_->semantic()) return noSemantics(info_);
    return backend_->describe(changedOnly);
}

Result<json::Value> Instance::pluginStatus() {
    if (faulted()) return faultError(processFault());
    MainEntry entry(cell_.id(), isolated(), Entry::Semantic);
    return backend_->pluginStatus();
}

Result<json::Value> Instance::factoryPatches() {
    MainEntry entry(cell_.id(), isolated(), Entry::Semantic);
    return backend_->factoryPatches();
}

Result<std::vector<NoteNameInfo>> Instance::noteNames() {
    MainEntry entry(cell_.id(), isolated(), Entry::Semantic);
    return backend_->noteNames();
}

bool Instance::traces() const { return backend_->traces(); }

Status Instance::startTrace(std::uint32_t interval, std::uint32_t bins) {
    MainEntry entry(cell_.id(), isolated(), Entry::Trace);
    if (!traces()) return noTraces(info_);
    if (active_)
        return Error("host.trace.active", "a trace starts while the plugin is inactive", {},
                     "deactivate it first");
    return backend_->startTrace(interval, bins);
}

Result<json::Value> Instance::readTrace() {
    MainEntry entry(cell_.id(), isolated(), Entry::Trace);
    if (!traces()) return noTraces(info_);
    if (active_)
        return Error("host.trace.active", "a trace is read while the plugin is inactive", {},
                     "deactivate it first");
    return backend_->readTrace();
}

bool Instance::drawsEditor() const { return backend_->drawsEditor(); }

Status Instance::watchEditor(bool on) {
    MainEntry entry(cell_.id(), isolated(), Entry::EditorPicture);
    if (!drawsEditor()) return noPicture(info_);
    backend_->watchEditor(on);
    return okStatus();
}

Result<Instance::Picture> Instance::drawEditor(double scale,
                                               std::span<const clap_supple_pointer_input_t> input) {
    MainEntry entry(cell_.id(), isolated(), Entry::EditorPicture);
    if (!drawsEditor()) return noPicture(info_);
    return backend_->drawEditor(scale, input);
}

// --- state ----------------------------------------------------------------------------------

Result<std::vector<std::uint8_t>> Instance::saveState() {
    MainEntry entry(cell_.id(), isolated(), Entry::State);
    return backend_->saveState();
}

Status Instance::loadState(std::span<const std::uint8_t> bytes) {
    MainEntry entry(cell_.id(), isolated(), Entry::State);
    modulationEpoch_.fetch_add(1, std::memory_order_relaxed);
    return backend_->loadState(bytes);
}

Result<std::vector<NativePreset>> Instance::programs() {
    MainEntry entry(cell_.id(), isolated(), Entry::State);
    return backend_->programs();
}

Status Instance::loadPreset(const NativePreset& preset) {
    if (preset.kind == NativePreset::Kind::VstFile) {
        auto state = readVstPreset(platform::pathFromText(preset.location), info_);
        return state ? loadState(*state) : Status(std::move(state).error());
    }
    MainEntry entry(cell_.id(), isolated(), Entry::State);
    modulationEpoch_.fetch_add(1, std::memory_order_relaxed);
    return backend_->loadPreset(preset);
}

// --- the audio thread -----------------------------------------------------------------------

bool Instance::startProcessing() SUPPLE_RT {
    if (faulted()) return false;
    AudioEntry entry(cell_.id(), isolated(), Entry::StartProcessing);
    if (!processing_ && active_) processing_ = backend_->startProcessing();
    return processing_;
}

bool Instance::startUnanswered() const SUPPLE_RT {
    return !faulted() && backend_->startUnanswered();
}

void Instance::stopProcessing() SUPPLE_RT {
    AudioEntry entry(cell_.id(), isolated(), Entry::StopProcessing);
    // A start that a bridge has not answered may have succeeded there all the same.
    if (!processing_ && !backend_->startUnanswered()) return;
    backend_->stopProcessing();
    processing_ = false;
    // What waited for this on the main thread: a restart, or the end of a quarantined plug-in.
    if (backend_->restartPending() || faulted()) signals_->notifyMain();
}

void Instance::reset() SUPPLE_RT {
    if (faulted()) return;
    AudioEntry entry(cell_.id(), isolated(), Entry::Reset);
    resets_.fetch_add(1, std::memory_order_relaxed);
    modulationEpoch_.fetch_add(1, std::memory_order_relaxed);
    mayHoldNotes_.store(false, std::memory_order_relaxed);
    if (active_) backend_->reset();
}

void Instance::flushParams() SUPPLE_RT {
    if (faulted()) return;
    AudioEntry entry(cell_.id(), isolated(), Entry::Flush);
    if (active_ && !processing_) backend_->flushParams();
}

bool Instance::needsAudioFlush() const {
    return !faulted() && active_ && backend_->needsAudioFlush();
}

bool Instance::process(const ProcessBlock& block, OutputEvents* out) SUPPLE_RT {
    const ProcessResult result = processBlock(block, out);
    return result == ProcessResult::Ok || result == ProcessResult::Late;
}

Instance::ProcessResult Instance::processBlock(const ProcessBlock& block,
                                               OutputEvents* out) SUPPLE_RT {
    if (block.frames == 0 || block.frames > maxFrames_) return ProcessResult::Skipped;
    if (faulted()) {
        silence(block.outputs, 0, block.outputChannels, block.frames);
        silence(block.auxOutputs, 0, block.auxOutputChannels, block.frames);
        return ProcessResult::Skipped;
    }
    if (!active_ || !processing_) return ProcessResult::Skipped;
    AudioEntry entry(cell_.id(), isolated(), Entry::Process);
    // A mono main port meets the engine's stereo pair here (ADR-0020): it hears
    // (L + R) * 0.5, and its output is both sides.
    ProcessBlock b = block;
    const float* monoIn[1] = {monoIn_.data()};
    if (ports_.in == 1 && block.inputs && block.inputChannels >= 2 &&
        monoIn_.size() >= block.frames) {
        for (std::uint32_t i = 0; i < block.frames; ++i)
            monoIn_[i] = (block.inputs[0][i] + block.inputs[1][i]) * 0.5f;
        b.inputs = monoIn;
        b.inputChannels = 1;
    }
    const bool monoOut = ports_.out == 1 && block.outputs && block.outputChannels >= 2;
    if (monoOut) b.outputChannels = 1;
    const std::size_t first = out ? out->count : 0;
    const ProcessResult result = backend_->process(b, out);
    if (monoOut) {
        std::copy_n(block.outputs[0], block.frames, block.outputs[1]);
        silence(block.outputs, 2, block.outputChannels, block.frames);
    }
    // One order for every plug-in: by time, stably (ADR-0068).
    if (out) midiout::sortByTime(out->storage.subspan(first, out->count - first));
    return result;
}

bool Instance::processRequested() const SUPPLE_RT {
    return !faulted() &&
           (editsQueued_.load(std::memory_order_acquire) || backend_->processRequested());
}

bool Instance::takeProcessRequest() SUPPLE_RT {
    if (faulted()) return false;
    const bool edits = editsQueued_.exchange(false, std::memory_order_acq_rel);
    return backend_->takeProcessRequest() || edits;
}

std::uint64_t Instance::restsFor() const SUPPLE_RT { return backend_->restsFor(); }

void Instance::setAudioWake(std::atomic<std::uint32_t>* word) { signals_->setAudio(word); }

void Instance::setOwner(const void* owner) SUPPLE_RT {
    owner_.store(owner, std::memory_order_release);
    if (owner) return;
    signals_->notifyAudio();
    if (faulted()) signals_->notifyMain();
}

bool Instance::claimOwner(const void* owner) SUPPLE_RT {
    const void* none = nullptr;
    return owner_.compare_exchange_strong(none, owner, std::memory_order_acq_rel,
                                          std::memory_order_acquire);
}

void Instance::forgetRefusal() SUPPLE_RT {
    const void* refused = &kStartRefused;
    owner_.compare_exchange_strong(refused, nullptr, std::memory_order_acq_rel);
}

Instance::Hold::Hold(Instance& instance) : instance_(instance) {
    if (instance.expected_) return;
    for (const void* from :
         {static_cast<const void*>(nullptr), static_cast<const void*>(&kStartRefused)}) {
        const void* expected = from;
        if (!instance.owner_.compare_exchange_strong(expected, this, std::memory_order_acq_rel,
                                                     std::memory_order_acquire))
            continue;
        before_ = from;
        held_ = !instance.processing_;  // a host with one audio thread may name no owner
        if (!held_) instance.setOwner(from);
        return;
    }
}

Instance::Hold::~Hold() {
    if (held_) instance_.setOwner(before_);
}

// --- the main thread's servicing ------------------------------------------------------------

void Instance::setMainThreadWake(MainThreadWake& wake) {
    signals_->setMain(&wake);
    backend_->subscribe(wake);
    signals_->notifyMain();  // for what was asked before anyone listened
}

bool Instance::restartPending() const {
    return !faulted() && active_ && backend_->restartPending();
}

bool Instance::serviceMainThread() {
    MainEntry entry(cell_.id(), isolated(), Entry::MainThread);
    if (faulted()) {
        backend_->dropRequests();
        if (!active_ || processing_ || owner()) return false;
        deactivate();
        return true;
    }
    bool did = backend_->service();
    if (const auto latency = backend_->takeReturn()) cameBack(*latency);
    if (!active_) {
        (void)backend_->takeRestart();  // the next activation is one
    } else if (!processing_ && backend_->restartPending()) {
        // An executor may be about to start it; then the restart waits for that one's end.
        if (const Hold hold(*this); hold && backend_->takeRestart()) {
            restart();
            did = true;
        }
    }
    return did;
}

Instance::Notifications Instance::takeNotifications() {
    auto notes = backend_->takeNotifications();
    if (restartError_) notes.restartError = std::exchange(restartError_, {});
    return notes;
}

Status Instance::settleEdits(double sampleRate) {
    // A gesture may take two blocks: its begin and value in one, its end in the next.
    constexpr std::uint32_t kFrames = 256;
    constexpr int kBlocks = 3;
    if (failed() || processing_ || !claimOwner(this)) return okStatus();
    struct Release {
        Instance& instance;
        ~Release() { instance.setOwner(nullptr); }
    } release{*this};
    if (!active_)
        SUPPLE_TRY(activate(sampleRate_ > 0 ? sampleRate_ : sampleRate, 1,
                            maxFrames_ > 0 ? maxFrames_ : 1024));
    (void)takeProcessRequest();
    if (!startProcessing())
        return Error("host.process", info_.id + " did not start processing", {},
                     "it takes over what its editor set when it plays");
    const std::uint32_t frames = std::min(kFrames, maxFrames_);
    const std::vector<float> silent(frames, 0.0f);
    const std::vector<const float*> in(std::max(ports_.in, ports_.key), silent.data());
    const std::uint32_t aux = ports_.auxChannels();
    std::vector<float> unheard(std::size_t{frames} * (ports_.out + aux));
    std::vector<float*> out;
    for (std::uint32_t c = 0; c < ports_.out + aux; ++c)
        out.push_back(unheard.data() + std::size_t{frames} * c);
    std::vector<OutputEvent> events(IdleOutputs::kCapacity);
    OutputEvents reports{.storage = events};
    const Transport stopped{.playing = false};
    ProcessBlock block;
    block.inputs = ports_.in ? in.data() : nullptr;
    block.inputChannels = ports_.in;
    block.sidechain = keyActive_ ? in.data() : nullptr;
    block.sidechainChannels = keyActive_ ? ports_.key : 0;
    block.outputs = out.data();
    block.outputChannels = ports_.out;
    block.auxOutputs = out.data() + ports_.out;
    block.auxOutputChannels = aux;
    block.frames = frames;
    block.transport = &stopped;
    for (int i = 0; i < kBlocks && !failed(); ++i)
        if (processBlock(block, &reports) == ProcessResult::Fault) quarantine(ProcessFault::Error);
    stopProcessing();
    IdleOutputs idle{.events = {}, .dropped = reports.dropped};
    for (std::size_t i = 0; i < reports.count; ++i) {
        if (events[i].midiOutput()) continue;  // nobody hears it
        idle.events.push_back(events[i]);
        idle.events.back().time = 0;
    }
    bridge::mergeIdleOutputs(settled_, idle);
    return okStatus();
}

Instance::IdleOutputs Instance::takeIdleOutputs() {
    auto outputs = backend_->takeIdleOutputs();
    if (settled_.events.empty() && settled_.dropped == 0) return outputs;
    auto all = std::exchange(settled_, {});
    bridge::mergeIdleOutputs(all, outputs);
    return all;
}

std::vector<std::pair<int, std::uint32_t>> Instance::watchedFds() const {
    if (faulted()) return {};
    return backend_->watchedFds();
}

void Instance::onFd(int fd, std::uint32_t flags) {
    if (faulted()) return;
    MainEntry entry(cell_.id(), isolated(), Entry::MainThread);
    backend_->onFd(fd, flags);
}

int Instance::nextTimerMs() const { return faulted() ? -1 : backend_->nextTimerMs(); }

PluginLog& Instance::collectedLog() {
    backend_->collectLog();
    return *log_;
}
std::vector<std::string> Instance::log() { return collectedLog().lines(); }
std::vector<std::string> Instance::takeLog() { return collectedLog().take(); }

// --- the editor -----------------------------------------------------------------------------

bool Instance::hasEditor() const {
    if (faulted()) return false;
    MainEntry entry(cell_.id(), isolated(), Entry::Gui);
    return backend_->hasEditor();
}

Result<Instance::EditorSize> Instance::openEditor(NativeWindow parent, double scale,
                                                  std::optional<EditorFrame> frame) {
    if (faulted()) return faultError(processFault());
    MainEntry entry(cell_.id(), isolated(), Entry::Gui);
    // A bridge on macOS cannot draw in another process's view: its editor has a window of its
    // own, which stays when it is asked for again.
    const bool ownWindow = isolated() && nativeWindowKind() == NativeWindow::Kind::Cocoa;
    const bool usable = (parent.kind == nativeWindowKind() && parent.valid()) ||
                        (ownWindow && validFloatingEditorParent(parent));
    if (!usable || !validEditorScale(scale))
        return Error("host.editor.parent", "invalid editor parent or scale", "/editor/parent",
                     "pass this platform's live native parent and a positive finite scale");
    if (!backend_->hasEditor())
        return Error("host.editor.unsupported",
                     "this plugin has no editor for the native window API", "/editor",
                     "use the parameter panel or a plugin with a native editor");
    if (!ownWindow) closeEditor();
    auto size = backend_->openEditor(parent, scale, frame);
    editorOpen_ = size.ok();
    if (editorOpen_) editorScale_ = scale;
    return size;
}

Result<Instance::EditorSize> Instance::resizeEditor(std::uint32_t width, std::uint32_t height) {
    MainEntry entry(cell_.id(), isolated(), Entry::Gui);
    if (!editorOpen_) return Error("host.editor", "no editor is open");
    return backend_->resizeEditor(width, height);
}

Result<Instance::EditorSize> Instance::setEditorScale(double scale) {
    MainEntry entry(cell_.id(), isolated(), Entry::Gui);
    if (!validEditorScale(scale))
        return Error("host.editor.scale", "invalid editor scale", "/editor/scale",
                     "pass a positive finite scale factor");
    if (!editorOpen_) return Error("host.editor", "no editor is open");
    return backend_->setEditorScale(scale, std::exchange(editorScale_, scale));
}

void Instance::closeEditor() {
    MainEntry entry(cell_.id(), isolated(), Entry::Gui);
    if (std::exchange(editorOpen_, false)) closedFrame_ = backend_->closeEditor();
}

Instance::EditorRequests Instance::takeEditorRequests() {
    MainEntry entry(cell_.id(), isolated(), Entry::Gui);
    auto requests = backend_->takeEditorRequests();
    if (requests.closed) editorOpen_ = false;
    return requests;
}

}  // namespace supple::host

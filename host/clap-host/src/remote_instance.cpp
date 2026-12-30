// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The main thread's side of a plug-in in a bridge.
#include "remote_instance.h"

#include <algorithm>
#include <limits>
#include <optional>
#include <utility>

#include "bridge_notifications.h"
#include "bridge_timing.h"
#include "documents.h"
#include "editor_platform.h"
#include "platform.h"
#include "supple/json/json.h"

namespace supple::host {

using namespace bridge;

namespace {

constexpr int kCreateMs = 20000;  // the plug-in's library may have to be read from a slow disk

Status done(const Result<Nothing>& reply) {
    if (!reply) return reply.error();
    return okStatus();
}
Result<json::Value> parsed(const Result<std::string>& text) {
    if (!text) return text.error();
    return json::parse(*text);
}

// What a bridge's own instance would have refused, asked of the bridge's word for it.
Status checkLayout(const PluginPorts& ports) {
    if (ports.in <= kMaxChannels && ports.out <= kMaxChannels && ports.key <= kMaxChannels)
        return okStatus();
    return Error(
        "host.layout", "a port has more than " + std::to_string(kMaxChannels) + " channels", {},
        "select a layout with at most " + std::to_string(kMaxChannels) + " channels per port");
}

}  // namespace

// --- lifetime -------------------------------------------------------------------------------

Result<std::unique_ptr<RemoteInstance>> RemoteInstance::create(
    const PluginInfo& info, const HostIdentity& identity, std::shared_ptr<BridgeProcess> process,
    Signals& signals, PluginLog& log) {
    std::unique_ptr<RemoteInstance> self(new RemoteInstance(signals, log));
    self->process_ = std::move(process);
    SUPPLE_TRY(self->process_->initializeNotifications());
    auto created =
        self->ask(msg::Create{platform::pathText(info.path), info.id, info.format, identity},
                  noResource, kCreateMs);
    if (!created) return std::move(created).error();
    self->instanceId_ = created->instance;
    self->ports_ = std::move(created->ports);
    self->semantic_ = created->semantic;
    self->hasEditor_ = created->editor;
    const PluginPorts& ports = self->ports_;
    SUPPLE_TRY(checkLayout(ports));
    self->process_->members_.push_back(self.get());
    self->process_->queueRefresh(self.get());
    return self;
}

RemoteInstance::~RemoteInstance() {
    if (process_) {
        process_->unsubscribe(*this);
        std::erase(process_->members_, this);
        std::erase(process_->refreshOnly_, this);
        // With the time every request has: a shorter one would kill the bridge, and every
        // plug-in that shares it, when a stalled machine is slow to answer (ADR-0081).
        if (instanceId_ && !failed()) (void)ask(msg::Destroy{});
    }
    unmap();
}

int RemoteInstance::patience(int timeoutMs) const {
    const int own = callDeadlineMs_.load(std::memory_order_relaxed);
    return own > 0 ? std::max(timeoutMs, lifecycleDeadlineMs(own)) : timeoutMs;
}

void RemoteInstance::unmap() {
    unmapMemory(map_, layout_.size);
    events_.clear();
    map_ = nullptr;
    hdr_ = nullptr;
    // A new region starts with nothing outstanding (its sequence restarts),
    // kept or carried.
    outstanding_ = 0;
    pending_ = false;
    startUnanswered_ = false;
    startAskedNs_ = 0;
    lifecycle_ = 0;
    carriedCount_ = 0;
    lateSince_ = 0;
}

std::string RemoteInstance::failure() const { return process_->failure(); }

// --- activation -----------------------------------------------------------------------------

Status RemoteInstance::activate(const Activation& how) {
    for (int attempt = 0; attempt < 2; ++attempt) {
        auto settled = activateOnce(how);
        if (!settled) return std::move(settled).error();
        const bool asAsked = settled->sameAudio(ports_);
        ports_ = std::move(*settled);
        if (asAsked) {
            if (const auto delays = ask(msg::Latency{})) take(*delays);
            returned_.reset();  // this one the host knows of
            return okStatus();
        }
        deactivate();
    }
    return Error("host.layout", "the plug-in did not settle on an audio layout", {},
                 "load it in process, or choose a plug-in with a fixed layout");
}

Result<PluginPorts> RemoteInstance::activateOnce(const Activation& how) {
    SUPPLE_TRY(checkLayout(ports_));
    unmap();
    if (failed()) return Error("host.bridge_failed", failure(), {}, "fx.restart re-creates it");
    layout_ = Layout(how.maxFrames, ports_.in, ports_.out, ports_.key,
                     std::min(ports_.auxChannels(), kMaxAuxChannels));
    if (layout_.size > std::numeric_limits<std::uint32_t>::max())
        return Error("host.activate", "shared memory size exceeds the bridge protocol limit", {},
                     "use a smaller maximum block size");
    const Resource memory = createMemory(layout_.size);
    if (memory == noResource)
        return Error("host.bridge", "could not create shared memory", "/memory",
                     "free memory resources or use in-process isolation");
    // The mapping, here and in the bridge, keeps it.
    struct Close {
        Resource resource;
        ~Close() { closeResource(resource); }
    } const close{memory};
    map_ = mapMemory(memory, layout_.size);
    if (!map_ || !events_.create()) {
        unmap();
        return Error("host.bridge", "could not map shared memory or create audio signals",
                     "/memory", "free memory/event resources or use in-process isolation");
    }
    hdr_ = new (map_) Header{};
    hdr_->magic = kMagic;
    hdr_->version = kVersion;
    hdr_->maxFrames = how.maxFrames;
    hdr_->inChannels = layout_.inChannels;
    hdr_->outChannels = layout_.outChannels;
    hdr_->keyChannels = layout_.keyChannels;
    hdr_->auxOutChannels = layout_.auxOutChannels;
    hdr_->keyActive = how.keyActive && ports_.key > 0 ? 1 : 0;
    seq_ = 0;
    msg::Activate request{.sampleRate = how.sampleRate,
                          .minFrames = how.minFrames,
                          .maxFrames = how.maxFrames,
                          .memorySize = static_cast<std::uint32_t>(layout_.size),
                          .mode = how.mode};
#if defined(_WIN32)
    const auto requestEvent = process_->child_->duplicate(events_.resource(false));
    const auto doneEvent = process_->child_->duplicate(events_.resource(true));
    const auto revokeEvents = [&] {
        process_->child_->revoke(requestEvent);
        process_->child_->revoke(doneEvent);
    };
    if (requestEvent == noResource || doneEvent == noResource) {
        revokeEvents();
        unmap();
        return Error("host.bridge", "could not transfer audio signals", "/events",
                     "check process/handle resources");
    }
    request.requestEvent = static_cast<std::uint64_t>(requestEvent);
    request.doneEvent = static_cast<std::uint64_t>(doneEvent);
#endif
    auto settled = ask(request, memory);
    if (!settled) {
#if defined(_WIN32)
        // The one failure before the request is sent. After it the events are the bridge's.
        if (settled.error().code == "bridge.transfer") revokeEvents();
#endif
        unmap();
    }
    return settled;
}

void RemoteInstance::deactivate() {
    (void)ask(msg::Deactivate{});
    unmap();
}

void RemoteInstance::take(const msg::Delays& delays) {
    latency_ = delays.latency;
    tail_ = delays.tail;
    reportsTail_ = delays.reportsTail;
    if (std::exchange(activations_, delays.activations) != delays.activations)
        returned_ = delays.activeLatency;
}

// --- parameters, documents and state --------------------------------------------------------

std::vector<ParamInfo> RemoteInstance::params() {
    auto params = ask(msg::Params{});
    return params ? std::move(*params) : std::vector<ParamInfo>{};
}
Result<double> RemoteInstance::paramValue(std::uint32_t id) { return ask(msg::ParamValue{id}); }
Result<std::string> RemoteInstance::paramText(std::uint32_t id, double plain) {
    return ask(msg::ParamText{id, plain});
}
Result<double> RemoteInstance::paramFromText(std::uint32_t id, std::string_view text) {
    return ask(msg::ParamFromText{id, std::string(text)});
}
Status RemoteInstance::setParam(std::uint32_t id, double plain) {
    return done(ask(msg::SetParam{{id, plain}, {}}));
}
Result<double> RemoteInstance::normalizedParam(std::uint32_t id, double plain) {
    return ask(msg::NormalizedParam{id, plain});
}
Result<double> RemoteInstance::plainParam(std::uint32_t id, double normalized) {
    return ask(msg::PlainParam{id, normalized});
}

Result<json::Value> RemoteInstance::semanticSchema() { return parsed(ask(msg::SemanticSchema{})); }
Result<json::Value> RemoteInstance::factoryPatches() { return parsed(ask(msg::FactoryPatches{})); }
Result<json::Value> RemoteInstance::pluginStatus() {
    const auto text = ask(msg::PluginStatus{});
    if (!text) return text.error();
    if (*text == "null") return json::Value();  // the plug-in offers none
    // Checked here again: it is what the user is told is wrong with the plug-in, which runs in
    // the process that checked it.
    return documents::status(*text);
}
Result<std::string> RemoteInstance::getPatch(bool changedOnly) {
    return ask(msg::GetPatch{changedOnly});
}
Result<std::string> RemoteInstance::describe(bool changedOnly) {
    return ask(msg::Describe{changedOnly});
}
Status RemoteInstance::setPatch(std::string_view json, std::uint32_t mode) {
    return done(ask(msg::SetPatch{{}, std::string(json), mode}));
}
Result<std::vector<NoteNameInfo>> RemoteInstance::noteNames() { return ask(msg::NoteNames{}); }

Result<std::vector<std::uint8_t>> RemoteInstance::saveState() { return ask(msg::SaveState{}); }
Status RemoteInstance::loadState(std::span<const std::uint8_t> bytes) {
    return done(ask(msg::LoadState{{}, {bytes.begin(), bytes.end()}}));
}
Result<std::vector<NativePreset>> RemoteInstance::programs() { return ask(msg::Programs{}); }
Status RemoteInstance::loadPreset(const NativePreset& preset) {
    return done(ask(msg::LoadPreset{{}, preset}));
}

// --- the editor -----------------------------------------------------------------------------

Result<Instance::EditorSize> RemoteInstance::openEditor(NativeWindow parent, double scale,
                                                        std::optional<EditorFrame> frame) {
    // NSView pointers are process-local: only the bridge may create its parent.
    if (nativeWindowKind() == NativeWindow::Kind::Cocoa) parent = cocoaBridgeParent(parent);
    auto size = ask(msg::EditorOpen{{}, parent, scale, frame});
    editorOpen_ = size.ok();
    pendingEditor_ = {};
    return size;
}

Result<Instance::EditorSize> RemoteInstance::resizeEditor(std::uint32_t width,
                                                          std::uint32_t height) {
    return ask(msg::EditorResize{{}, width, height});
}

Result<Instance::EditorSize> RemoteInstance::setEditorScale(double scale, double) {
    return ask(msg::EditorScale{{}, scale});
}

std::optional<EditorFrame> RemoteInstance::closeEditor() {
    editorOpen_ = false;
    pendingEditor_ = {};
    if (failed()) return {};
    const auto frame = ask(msg::EditorClose{});
    return frame ? *frame : std::nullopt;
}

Instance::EditorRequests RemoteInstance::takeEditorRequests() {
    if (!editorOpen_) return {};
    if (!failed() && !process_->refresh(this) && !wake_) pullEditorRequests();
    auto requests = std::exchange(pendingEditor_, {});
    requests.closed |= failed();  // the bridge is gone, and the editor with it
    if (requests.closed) editorOpen_ = false;
    return requests;
}

// --- what is new ----------------------------------------------------------------------------

void RemoteInstance::subscribe(MainThreadWake& wake) { process_->subscribe(*this, wake); }

bool RemoteInstance::service() {
    if (!process_->refresh(this) && !wake_) pendingWork_ |= pullService();
    if (!mergeNotifications(notes_, std::exchange(pendingNotes_, {}))) {
        notes_.restartError =
            Error("bridge.notifications_limit", "too many pending parameter clears", "/paramsClear",
                  "drain notifications before accumulating further parameter clears");
        pendingWork_ = false;
    }
    if (processRequested() || needsAudioFlush()) signals_.notifyAudio();
    return std::exchange(pendingWork_, false);
}

Instance::IdleOutputs RemoteInstance::takeIdleOutputs() {
    if (!process_->refresh(this) && !wake_) pullIdleOutputs();
    return std::exchange(pendingIdle_, {});
}

void RemoteInstance::pullSnapshot() {
    pendingWork_ |= pullService();
    if (failed()) return;
    pullIdleOutputs();
    if (editorOpen_) pullEditorRequests();
}

bool RemoteInstance::pullService() {
    if (failed()) {
        process_->reap();
        return false;
    }
    auto news = ask(msg::Service{});
    if (!news) {
        pendingNotes_.restartError = std::move(news).error();
        return false;
    }
    if (news->processRequested) processRequested_.store(true, std::memory_order_release);
    needsAudioFlush_.store(news->needsAudioFlush, std::memory_order_release);
    restart_ = news->restartPending;
    take(news->delays);
    for (auto& line : news->log) log_.add(std::move(line));
    if (!mergeNotifications(pendingNotes_, news->notes)) {
        pendingNotes_.restartError =
            Error("bridge.notifications_limit", "too many pending parameter clears");
        return false;
    }
    return news->did;
}

void RemoteInstance::pullIdleOutputs() {
    if (const auto outputs = ask(msg::TakeIdleOutputs{})) mergeIdleOutputs(pendingIdle_, *outputs);
}

void RemoteInstance::pullEditorRequests() {
    if (const auto requests = ask(msg::EditorRequests{}))
        mergeEditorRequests(pendingEditor_, *requests);
}

}  // namespace supple::host

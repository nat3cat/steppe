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
constexpr int kCreateTimeoutMs = 20000;
}  // namespace

namespace {
// The ports past the main ones, as Create and Activate report them.
bool readAuxPorts(Reader& r, std::vector<AudioPortInfo>& ports) {
    const std::uint32_t count = r.u32();
    for (std::uint32_t i = 0; i < count && i < kMaxAuxPorts && r.ok(); ++i) {
        AudioPortInfo port;
        port.name = r.str();
        port.channels = r.u32();
        ports.push_back(std::move(port));
    }
    return r.ok() && count <= kMaxAuxPorts;
}
}  // namespace

Result<std::unique_ptr<RemoteInstance>> RemoteInstance::create(
    const PluginInfo& info, const HostIdentity& identity, std::shared_ptr<BridgeProcess> process,
    Signals& signals, PluginLog& log) {
    std::unique_ptr<RemoteInstance> self(new RemoteInstance(signals, log));
    self->process_ = std::move(process);
    SUPPLE_TRY(self->process_->initializeNotifications());
    Writer w;
    w.str(platform::pathText(info.path));
    w.str(info.id);
    w.str(info.format);
    w.str(identity.name);
    w.str(identity.vendor);
    w.str(identity.url);
    w.str(identity.version);
    auto reply = self->call(Op::Create, w, noResource, kCreateTimeoutMs);
    if (!reply) return std::move(reply).error();
    Reader r(reply->data(), reply->size());
    PluginPorts& ports = self->ports_;
    self->instanceId_ = r.u32();
    ports.in = r.u32();
    ports.out = r.u32();
    ports.acceptsNotes = r.u8() != 0;
    self->semantic_ = r.u8() != 0;
    ports.key = r.u32();
    self->hasEditor_ = r.u8() != 0;
    ports.outputsNotes = r.u8() != 0;
    if (!readAuxPorts(r, ports.aux) || !self->instanceId_)
        return Error("host.bridge", "malformed reply from the plugin bridge");
    if (ports.in > kMaxChannels || ports.out > kMaxChannels || ports.key > kMaxChannels)
        return Error("host.layout", "bridge layout exceeds 16 channels", {},
                     "select a layout with at most 16 main and key channels");
    self->process_->members_.push_back(self.get());
    self->process_->queueRefresh(self.get());
    return self;
}

RemoteInstance::~RemoteInstance() {
    if (process_) {
        process_->unsubscribe(*this);
        std::erase(process_->members_, this);
        std::erase(process_->refreshOnly_, this);
    }
    // The control plane's own timeout, as for every main-thread request: a
    // shorter one killed the bridge, and every plug-in sharing it, when a
    // stalled machine was slow to answer (ADR-0090, review round 30).
    if (process_ && instanceId_ && !failed()) (void)call(Op::Destroy);
    unmap();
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

Result<std::vector<std::uint8_t>> RemoteInstance::call(Op op, const Writer& w, Resource fd,
                                                       int timeoutMs) {
    switch (op) {
        case Op::Activate:
        case Op::Deactivate:
        case Op::SetParam:
        case Op::SetPatch:
        case Op::LoadState:
        case Op::EditorOpen:
        case Op::EditorResize:
        case Op::EditorScale:
        case Op::EditorClose:
            process_->queueRefresh(this);
            break;
        default:
            break;
    }
    // An instance with a deadline of its own (an offline render's, ADR-0090)
    // gives its control requests at least what its lifecycle commands get.
    if (const int own = callDeadlineMs_.load(std::memory_order_relaxed); own > 0)
        timeoutMs = std::max(timeoutMs, lifecycleDeadlineMs(own));
    return process_->call(op, instanceId_, w, fd, timeoutMs);
}

Result<double> RemoteInstance::number(Op op, const Writer& w) {
    auto reply = call(op, w);
    if (!reply) return std::move(reply).error();
    return Reader(reply->data(), reply->size()).f64();
}

Result<std::string> RemoteInstance::text(Op op, const Writer& w) {
    auto reply = call(op, w);
    if (!reply) return std::move(reply).error();
    return Reader(reply->data(), reply->size()).str();
}

Status RemoteInstance::run(Op op, const Writer& w) {
    auto reply = call(op, w);
    if (!reply) return std::move(reply).error();
    return okStatus();
}

Status RemoteInstance::activate(const Activation& how) {
    for (int attempt = 0; attempt < 2; ++attempt) {
        auto settled = activateOnce(how);
        if (!settled) return std::move(settled).error();
        const bool asAsked = settled->sameAudio(ports_);
        ports_.in = settled->in;
        ports_.out = settled->out;
        ports_.key = settled->key;
        ports_.aux = std::move(settled->aux);
        if (asAsked) {
            readLatency();
            return okStatus();
        }
        deactivate();
    }
    return Error("host.layout", "the plug-in did not settle on an audio layout", {},
                 "load it in process, or choose a plug-in with a fixed layout");
}

Result<PluginPorts> RemoteInstance::activateOnce(const Activation& how) {
    if (ports_.in > kMaxChannels || ports_.out > kMaxChannels || ports_.key > kMaxChannels)
        return Error("host.layout", "bridge layout exceeds 16 channels");
    unmap();
    if (failed()) return Error("host.bridge_failed", failure(), {}, "fx.restart re-creates it");
    layout_ = Layout(how.maxFrames, ports_.in, ports_.out, ports_.key,
                     std::min(ports_.auxChannels(), kMaxAuxChannels));
    if (layout_.size > std::numeric_limits<std::uint32_t>::max())
        return Error("host.activate", "shared memory size exceeds the bridge protocol limit", {},
                     "use a smaller maximum block size");
    const Resource fd = createMemory(layout_.size);
    if (fd == noResource)
        return Error("host.bridge", "could not create shared memory", "/memory",
                     "free memory resources or use in-process isolation");
    map_ = mapMemory(fd, layout_.size);
    if (!map_ || !events_.create()) {
        closeResource(fd);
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
    Writer w;
    w.f64(how.sampleRate);
    w.u32(how.minFrames);
    w.u32(how.maxFrames);
    w.u32(static_cast<std::uint32_t>(layout_.size));
#if defined(_WIN32)
    const auto requestEvent = process_->child_->duplicate(events_.resource(false));
    const auto doneEvent = process_->child_->duplicate(events_.resource(true));
    if (requestEvent == noResource || doneEvent == noResource) {
        process_->child_->revoke(requestEvent);
        process_->child_->revoke(doneEvent);
        closeResource(fd);
        unmap();
        return Error("host.bridge", "could not transfer audio signals", "/events",
                     "check process/handle resources");
    }
    w.u64(static_cast<std::uint64_t>(requestEvent));
    w.u64(static_cast<std::uint64_t>(doneEvent));
#endif
    auto reply = call(Op::Activate, w, fd);
    closeResource(fd);  // the mapping (and the bridge's copy) keep it
    if (!reply) {
#if defined(_WIN32)
        // The only early failure after event duplication precedes frame send.
        // Once sent, the child owns those handles; transport failure kills it.
        if (reply.error().code == "bridge.transfer") {
            process_->child_->revoke(requestEvent);
            process_->child_->revoke(doneEvent);
        }
#endif
        unmap();
        return std::move(reply).error();
    }
    Reader r(reply->data(), reply->size());
    PluginPorts settled;
    settled.in = r.u32();
    settled.out = r.u32();
    settled.key = r.u32();
    if (readAuxPorts(r, settled.aux)) return settled;
    deactivate();
    return Error("host.bridge", "malformed activation reply from the plugin bridge");
}

void RemoteInstance::deactivate() {
    (void)call(Op::Deactivate);
    unmap();
}

std::vector<ParamInfo> RemoteInstance::params() {
    std::vector<ParamInfo> out;
    auto reply = call(Op::Params);
    if (!reply) return out;
    Reader r(reply->data(), reply->size());
    const std::uint32_t n = r.u32();
    for (std::uint32_t i = 0; i < n && r.ok(); ++i) {
        ParamInfo p{};
        p.id = r.u32();
        p.name = r.str();
        p.module = r.str();
        p.min = r.f64();
        p.max = r.f64();
        p.def = r.f64();
        p.flags = r.u32();
        out.push_back(std::move(p));
    }
    return out;
}

Result<double> RemoteInstance::paramValue(std::uint32_t id) {
    Writer w;
    w.u32(id);
    return number(Op::ParamValue, w);
}

Result<std::string> RemoteInstance::paramText(std::uint32_t id, double plain) {
    Writer w;
    w.u32(id);
    w.f64(plain);
    return text(Op::ParamText, w);
}

Result<double> RemoteInstance::paramFromText(std::uint32_t id, std::string_view text) {
    Writer w;
    w.u32(id);
    w.str(text);
    return number(Op::ParamFromText, w);
}

Status RemoteInstance::setParam(std::uint32_t id, double plain) {
    Writer w;
    w.u32(id);
    w.f64(plain);
    return run(Op::SetParam, w);
}

Result<double> RemoteInstance::normalizedParam(std::uint32_t id, double plain) {
    Writer w;
    w.u32(id);
    w.f64(plain);
    return number(Op::NormalizedParam, w);
}

Result<double> RemoteInstance::plainParam(std::uint32_t id, double normalized) {
    Writer w;
    w.u32(id);
    w.f64(normalized);
    return number(Op::PlainParam, w);
}

void RemoteInstance::readLatency() {
    auto reply = call(Op::Latency);
    if (!reply) return;
    Reader r(reply->data(), reply->size());
    latency_ = r.u32();
    tail_ = r.u32();
    reportsTail_ = r.u8() != 0;
}

namespace {
Result<json::Value> parsed(Result<std::string> text) {
    if (!text) return std::move(text).error();
    return json::parse(*text);
}
Writer flag(bool value) {
    Writer w;
    w.u8(value ? 1 : 0);
    return w;
}
}  // namespace

// The bridge checked these documents, except the status: it says what is wrong with the
// plug-in, so it is checked again here, where the plug-in cannot have reached.
Result<json::Value> RemoteInstance::semanticSchema() { return parsed(text(Op::SemanticSchema)); }
Result<json::Value> RemoteInstance::factoryPatches() { return parsed(text(Op::FactoryPatches)); }
Result<json::Value> RemoteInstance::pluginStatus() {
    auto json = text(Op::PluginStatus);
    if (!json) return std::move(json).error();
    if (*json == "null") return json::Value();  // the plug-in offers none
    return documents::status(*json);
}
Result<std::string> RemoteInstance::getPatch(bool changedOnly) {
    return text(Op::GetPatch, flag(changedOnly));
}
Result<std::string> RemoteInstance::describe(bool changedOnly) {
    return text(Op::Describe, flag(changedOnly));
}

Status RemoteInstance::setPatch(std::string_view json, std::uint32_t mode) {
    Writer w;
    w.str(json);
    w.u32(mode);
    return run(Op::SetPatch, w);
}

Result<std::vector<NoteNameInfo>> RemoteInstance::noteNames() {
    auto json = text(Op::NoteNames);
    if (!json) return std::move(json).error();
    auto doc = json::parse(*json);
    if (!doc || !doc->isArray())
        return Error("host.note_names", "The bridge returned invalid note names.");
    std::vector<NoteNameInfo> out;
    for (const auto& entry : doc->asArray()) {
        if (!entry.isObject()) continue;
        const auto* name = entry.find("name");
        const auto* key = entry.find("key");
        if (!name || !name->isString() || name->asString().empty() || !key || !key->isInt())
            continue;
        const auto k = key->asInt();
        if (k < -1 || k > 127) continue;
        NoteNameInfo info;
        info.name = name->asString();
        info.key = static_cast<std::int16_t>(k);
        if (const auto* ch = entry.find("channel"); ch && ch->isInt())
            info.channel = static_cast<std::int16_t>(ch->asInt());
        if (const auto* port = entry.find("port"); port && port->isInt())
            info.port = static_cast<std::int16_t>(port->asInt());
        out.push_back(std::move(info));
    }
    return out;
}

Result<std::vector<std::uint8_t>> RemoteInstance::saveState() {
    auto reply = call(Op::SaveState);
    if (!reply) return std::move(reply).error();
    return Reader(reply->data(), reply->size()).blob();
}

Status RemoteInstance::loadState(std::span<const std::uint8_t> bytes) {
    Writer w;
    w.blob(std::vector<std::uint8_t>(bytes.begin(), bytes.end()));
    return run(Op::LoadState, w);
}

namespace {
Result<Instance::EditorSize> editorSize(Result<std::vector<std::uint8_t>> reply) {
    if (!reply) return std::move(reply).error();
    Reader r(reply->data(), reply->size());
    Instance::EditorSize size;
    size.width = r.u32();
    size.height = r.u32();
    size.resizable = r.u8() != 0;
    if (!r.ok()) return Error("host.bridge", "malformed editor reply from the plugin bridge");
    return size;
}
}  // namespace

Result<Instance::EditorSize> RemoteInstance::openEditor(NativeWindow parent, double scale,
                                                        std::optional<EditorFrame> frame) {
    Writer w;
    // NSView pointers are process-local: only the bridge may create its parent.
    if (nativeWindowKind() == NativeWindow::Kind::Cocoa) parent = cocoaBridgeParent(parent);
    w.u8(static_cast<std::uint8_t>(parent.kind));
    w.u64(parent.handle);
    w.f64(scale);
    writeFrame(w, frame);
    auto result = editorSize(call(Op::EditorOpen, w));
    editorOpen_ = result.ok();
    pendingEditor_ = {};
    return result;
}

Result<Instance::EditorSize> RemoteInstance::resizeEditor(std::uint32_t width,
                                                          std::uint32_t height) {
    Writer w;
    w.u32(width);
    w.u32(height);
    return editorSize(call(Op::EditorResize, w));
}

Result<Instance::EditorSize> RemoteInstance::setEditorScale(double scale, double) {
    Writer w;
    w.f64(scale);
    return editorSize(call(Op::EditorScale, w));
}

std::optional<EditorFrame> RemoteInstance::closeEditor() {
    editorOpen_ = false;
    pendingEditor_ = {};
    if (failed()) return {};
    auto reply = call(Op::EditorClose);  // as Destroy: the control plane's timeout
    if (!reply) return {};
    Reader r(reply->data(), reply->size());
    auto frame = readFrame(r);
    return r.ok() ? frame : std::nullopt;
}

Instance::EditorRequests RemoteInstance::pullEditorRequests() {
    Instance::EditorRequests q;
    if (failed()) {  // the bridge is gone, and the editor with it
        q.closed = true;
        return q;
    }
    auto reply = call(Op::EditorRequests);
    if (!reply) {
        q.closed = failed();
        return q;
    }
    Reader r(reply->data(), reply->size());
    q.resize = r.u8() != 0;
    q.closed = r.u8() != 0;
    q.width = r.u32();
    q.height = r.u32();
    q.show = r.u8() != 0;
    q.hide = r.u8() != 0;
    q.frame = readFrame(r);
    return q;
}

bool RemoteInstance::pullService() {
    auto& notes = pendingNotes_;
    if (failed()) {
        process_->reap();
        return false;
    }
    auto reply = call(Op::Service);
    if (!reply) {
        notes.restartError = reply.error();
        return false;
    }
    Reader r(reply->data(), reply->size());
    const bool didWork = r.u8() != 0;
    Instance::Notifications n;
    n.stateDirty = r.u8() != 0;
    n.paramsRescan = r.u8() != 0;
    n.latencyChanged = r.u8() != 0;
    n.semanticChanged = r.u8() != 0;
    n.tailChanged = r.u8() != 0;
    n.paramsRescanFlags = r.u32();
    if (r.u8()) processRequested_.store(true, std::memory_order_release);
    const auto clears = r.u32();  // validated by call()
    for (std::uint32_t i = 0; i < clears; ++i) n.paramsClear.push_back({r.u32(), r.u32()});
    n.droppedEvents = r.u32();
    needsAudioFlush_.store(r.u8() != 0, std::memory_order_release);
    const std::uint32_t lines = r.u32();
    for (std::uint32_t i = 0; i < lines && r.ok(); ++i) log_.add(r.str());
    latency_ = r.u32();
    tail_ = r.u32();
    reportsTail_ = r.u8() != 0;
    restart_ = r.u8() != 0;
    if (r.u8()) notes.restartError = r.error();
    notes.stateDirty |= n.stateDirty;
    if (n.paramsRescan) notes.paramsClear.clear();
    if (notes.paramsClear.size() + n.paramsClear.size() > bridge::kMaxParamClears) {
        notes.restartError =
            Error("bridge.notifications_limit", "too many pending parameter clears");
        return false;
    }
    notes.paramsClear.insert(notes.paramsClear.end(), n.paramsClear.begin(), n.paramsClear.end());
    notes.paramsRescan |= n.paramsRescan;
    notes.latencyChanged |= n.latencyChanged;
    notes.semanticChanged |= n.semanticChanged;
    notes.tailChanged |= n.tailChanged;
    notes.paramsRescanFlags |= n.paramsRescanFlags;
    notes.droppedEvents += n.droppedEvents;
    return didWork;
}

Instance::IdleOutputs RemoteInstance::pullIdleOutputs() {
    Instance::IdleOutputs out;
    auto reply = call(Op::TakeIdleOutputs);
    if (!reply) return out;
    Reader r(reply->data(), reply->size());
    out.dropped = r.u64();
    const auto count = r.u32();
    out.events.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) out.events.push_back(readOutputEvent(r));
    return out;
}

void RemoteInstance::subscribe(MainThreadWake& wake) { process_->subscribe(*this, wake); }

void RemoteInstance::pullSnapshot() {
    pendingWork_ |= pullService();
    if (failed()) return;
    mergeIdleOutputs(pendingIdle_, pullIdleOutputs());
    if (editorOpen_) mergeEditorRequests(pendingEditor_, pullEditorRequests());
}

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
    if (!process_->refresh(this) && !wake_) mergeIdleOutputs(pendingIdle_, pullIdleOutputs());
    return std::exchange(pendingIdle_, {});
}

Instance::EditorRequests RemoteInstance::takeEditorRequests() {
    if (!editorOpen_) return {};
    if (failed()) {
        editorOpen_ = false;
        Instance::EditorRequests q;
        q.closed = true;
        return q;
    }
    if (!process_->refresh(this) && !wake_)
        mergeEditorRequests(pendingEditor_, pullEditorRequests());
    auto q = std::exchange(pendingEditor_, {});
    if (q.closed) editorOpen_ = false;  // the bridge released it
    return q;
}

}  // namespace supple::host

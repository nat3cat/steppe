// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "server.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <string>
#include <type_traits>
#include <utility>

#include "../src/editor_platform.h"
#include "../src/main_thread_wake.h"
#include "../src/platform.h"
#include "supple/diagctx/crash.h"
#include "supple/diagctx/record.h"
#include "supple/json/json.h"

namespace supple::host::bridge {

namespace {
bool forTheBridge(Op op) {
    return op == Op::Subscribe || op == Op::Acknowledge || op == Op::KeepRun || op == Op::Create;
}
Result<std::string> text(const Result<json::Value>& document) {
    if (!document) return document.error();
    return json::writeCompact(*document);
}

Answer refuse(const Error& error) { return {ReplyStatus::Error, encode(error)}; }
Answer refuse(const char* code, const char* message, const char* path, const char* hint) {
    return refuse(Error(code, message, path, hint));
}

// Decodes the request and has `how` answer it with a Result of its reply (or a Status).
template <class M, class How>
Answer answer(std::span<const std::uint8_t> payload, How&& how) {
    using Reply = typename M::Reply;
    const auto request = decode<M>(payload);
    if (!request)
        return refuse("bridge.malformed", "malformed request to the plugin bridge", "/payload",
                      "send the exact payload defined for this bridge operation");
    auto result = how(*request);
    if (!result) return refuse(result.error());
    if constexpr (std::is_same_v<Reply, Nothing>)
        return {};
    else
        return {ReplyStatus::Ok, encode<Reply>(std::move(*result))};
}
}  // namespace

Server::~Server() {
    instances_.clear();
    if (outward_ != noResource) closeResource(outward_);
}

// --- the loop -------------------------------------------------------------------------------

int Server::run() {
    if (!wake_.waitable().valid()) {
        std::perror("bridge main-thread eventfd");
        return 1;
    }
    for (;;) {
#if defined(__APPLE__)
        @autoreleasepool {
            if (!pass()) return 0;
        }
#else
        if (!pass()) return 0;
#endif
    }
}

bool Server::pass() {
    // The wake is cleared before the work: a request made during it asks for another pass. And
    // the work comes before every wait, so that a busy host cannot starve the plug-ins.
    (void)wake_.drain();
    for (auto& [id, instance] : instances_) instance->service();
    if (!announce()) return false;

    // Timers and descriptors may be there without an open editor. The host's death ends the
    // wait as the control socket's hang-up.
    std::vector<WaitItem> items{{controlWaitable(control_), kWaitRead, 0},
                                {wake_.waitable(), kWaitRead, 0}};
    std::vector<HostedInstance*> owners(items.size());
    int timeout = -1;
    for (auto& [id, instance] : instances_) {
        for (const auto& [fd, flags] : instance->plugin().watchedFds()) {
            short events = 0;
            if (flags & CLAP_POSIX_FD_READ) events |= kWaitRead;
            if (flags & CLAP_POSIX_FD_WRITE) events |= kWaitWrite;
            items.push_back(WaitItem{fd, events, 0});
            owners.push_back(instance.get());
        }
        timeout = nearestTimeout(timeout, instance->plugin().nextTimerMs());
    }
    const int ready = waitEditorEvents(items, timeout);
    if (ready < 0) return errno == EINTR;
    for (std::size_t i = 2; ready > 0 && i < items.size(); ++i) {
        const auto got = items[i].ready;
        if (!got) continue;
        std::uint32_t flags = 0;
        if (got & kWaitRead) flags |= CLAP_POSIX_FD_READ;
        if (got & kWaitWrite) flags |= CLAP_POSIX_FD_WRITE;
        if (got & (kWaitError | kWaitHangup | kWaitInvalid)) flags |= CLAP_POSIX_FD_ERROR;
        owners[i]->onFd(items[i].source.fd(), flags);
    }
    if (items[0].ready & kWaitInvalid) return false;
    return !(items[0].ready & (kWaitRead | kWaitHangup | kWaitError)) || readRequest();
}

void Server::publish(std::uint32_t instance) {
    latch_.publish();
    if (std::find(published_.begin(), published_.end(), instance) == published_.end())
        published_.push_back(instance);
}

bool Server::announce() {
    if (outward_ == noResource || !latch_.announce()) return true;
    return signalNotification(outward_);
}

// --- requests -------------------------------------------------------------------------------

bool Server::readRequest() {
    std::uint32_t op = 0;
    std::vector<std::uint8_t> payload;
    Resource resource = noResource;
    int resources = 0;
    std::uint32_t instance = 0;
    if (!recvFrame(control_, op, instance, payload, &resource, -1, &resources)) return false;
    Answer reply;
    {
        // What a request came with is closed before the answer goes, unless it was kept.
        Attachment sent(resource);
        reply = resources > 1 ? refuse("bridge.fd", "exactly one descriptor is allowed", "/fd",
                                       "send only the descriptor required by the operation")
                              : handle(static_cast<Op>(op), instance, payload, sent);
    }
    if (auto large = tooLarge(reply.payload, maxAnswer_))
        reply = {ReplyStatus::Error, encode(std::move(*large))};
    return sendFrame(control_, static_cast<std::uint32_t>(reply.status), instance, reply.payload);
}

Answer Server::handle(Op op, std::uint32_t to, Payload payload, Attachment& sent) {
    if (sent.there() && op != Op::Activate && op != Op::KeepRun && op != Op::Subscribe)
        return refuse("bridge.fd", "unexpected descriptor for this operation", "/fd",
                      "send descriptors only with Activate, Subscribe or KeepRun");
    if (op != Op::Subscribe && outward_ == noResource)
        return refuse("bridge.subscription", "notification subscription is required", "/version",
                      "subscribe with the matching bridge protocol before anything else");
    if (!forTheBridge(op)) return handleInstance(op, to, payload, sent);
    if (to != 0)
        return refuse("bridge.instance", "this request is for the bridge itself", "/instance",
                      "send it with instance 0");
    return handleOwn(op, payload, sent);
}

Answer Server::handleOwn(Op op, Payload payload, Attachment& sent) {
    switch (op) {
        case Op::Subscribe:
            return answer<msg::Subscribe>(payload,
                                          [&](const auto& q) { return subscribe(q, sent); });
        case Op::Acknowledge:
            return answer<msg::Acknowledge>(payload, [&](const auto&) { return acknowledge(); });
        case Op::KeepRun:
            return answer<msg::KeepRun>(payload, [&](const auto& q) { return keepRun(q, sent); });
        default:
            return answer<msg::Create>(payload, [&](const auto& q) { return create(q); });
    }
}

Result<std::uint32_t> Server::subscribe(const msg::Subscribe& request, Attachment& sent) {
    if (outward_ != noResource)
        return Error("bridge.subscription", "the host has subscribed already", "/version",
                     "subscribe once");
    if (request.version != kVersion)
        return Error("bridge.subscription",
                     "bridge protocol " + std::to_string(kVersion) + ", host " +
                         std::to_string(request.version),
                     "/version", "use matching host and bridge builds");
    if (!validNotification(sent.get()))
        return Error("bridge.fd", "invalid native notification resource", "/fd",
                     "send the signal target of a dedicated nonblocking WakeEvent");
    outward_ = sent.keep();
    latch_.acknowledge();
    return kVersion;
}

Result<std::vector<std::uint32_t>> Server::acknowledge() {
    latch_.acknowledge();
    return std::exchange(published_, {});
}

// The file this process describes its plug-ins and its own crash in (ADR-0083), taken once and
// kept open for the life of the process.
Status Server::keepRun(const msg::KeepRun& request, Attachment& sent) {
    if (request.version != diagctx::kRunVersion || runKept_ || !regularFile(sent.get()))
        return Error("bridge.run",
                     "not the run file of version " + std::to_string(diagctx::kRunVersion), "/fd",
                     "send one file, once");
    diagctx::setRunFile(sent.keep());
    runKept_ = true;
    return okStatus();
}

Result<msg::Created> Server::create(const msg::Create& request) {
    PluginInfo info;
    info.path = platform::pathFromText(request.path);
    info.id = request.id;
    info.format = request.format;
    auto instance = Instance::create(info, request.host);
    if (!instance) return std::move(instance).error();
    const std::uint32_t id = nextId_++;
    auto hosted =
        std::make_unique<HostedInstance>(std::move(*instance), wake_, [this, id] { publish(id); });
    msg::Created created{.instance = id,
                         .ports = hosted->ports(),
                         .semantic = hosted->plugin().info().semantic,
                         .editor = hosted->plugin().hasEditor()};
    instances_.emplace(id, std::move(hosted));
    return created;
}

Answer Server::handleInstance(Op op, std::uint32_t to, Payload payload, Attachment& sent) {
    const auto found = instances_.find(to);
    if (found == instances_.end())
        return refuse("bridge.no_instance", "unknown instance id", "/instance",
                      "use an id that Create answered");
    HostedInstance& hosted = *found->second;
    Instance& plugin = hosted.plugin();
    switch (op) {
        case Op::Activate:
            return answer<msg::Activate>(
                payload, [&](const auto& q) { return hosted.activate(q, sent.get()); });
        case Op::Deactivate:
            return answer<msg::Deactivate>(payload, [&](const auto&) {
                hosted.deactivate();
                return okStatus();
            });
        case Op::Destroy:
            return answer<msg::Destroy>(payload, [&](const auto&) {
                instances_.erase(found);
                std::erase(published_, to);
                return okStatus();
            });
        case Op::Latency:
            return answer<msg::Latency>(
                payload, [&](const auto&) -> Result<msg::Delays> { return hosted.delays(); });
        case Op::Params:
            return answer<msg::Params>(payload, [&](const auto&) -> Result<std::vector<ParamInfo>> {
                return plugin.params();
            });
        case Op::ParamValue:
            return answer<msg::ParamValue>(payload,
                                           [&](const auto& q) { return plugin.paramValue(q.id); });
        case Op::ParamText:
            return answer<msg::ParamText>(
                payload, [&](const auto& q) { return plugin.paramText(q.id, q.value); });
        case Op::ParamFromText:
            return answer<msg::ParamFromText>(
                payload, [&](const auto& q) { return plugin.paramFromText(q.id, q.text); });
        case Op::SetParam:
            return answer<msg::SetParam>(
                payload, [&](const auto& q) { return plugin.setParam(q.id, q.value); });
        case Op::NormalizedParam:
            return answer<msg::NormalizedParam>(
                payload, [&](const auto& q) { return plugin.normalizedParam(q.id, q.value); });
        case Op::PlainParam:
            return answer<msg::PlainParam>(
                payload, [&](const auto& q) { return plugin.plainParam(q.id, q.value); });
        case Op::SemanticSchema:
            return answer<msg::SemanticSchema>(
                payload, [&](const auto&) { return text(plugin.semanticSchema()); });
        case Op::PluginStatus:
            return answer<msg::PluginStatus>(
                payload, [&](const auto&) { return text(plugin.pluginStatus()); });
        case Op::FactoryPatches:
            return answer<msg::FactoryPatches>(
                payload, [&](const auto&) { return text(plugin.factoryPatches()); });
        case Op::NoteNames:
            return answer<msg::NoteNames>(payload, [&](const auto&) { return plugin.noteNames(); });
        case Op::GetPatch:
            return answer<msg::GetPatch>(
                payload, [&](const auto& q) { return plugin.getPatch(q.changedOnly); });
        case Op::Describe:
            return answer<msg::Describe>(
                payload, [&](const auto& q) { return plugin.describe(q.changedOnly); });
        case Op::SetPatch:
            return answer<msg::SetPatch>(
                payload, [&](const auto& q) { return plugin.setPatch(q.json, q.mode); });
        case Op::SaveState:
            return answer<msg::SaveState>(payload, [&](const auto&) { return plugin.saveState(); });
        case Op::LoadState:
            return answer<msg::LoadState>(payload,
                                          [&](const auto& q) { return plugin.loadState(q.state); });
        case Op::Programs:
            return answer<msg::Programs>(payload, [&](const auto&) { return plugin.programs(); });
        case Op::LoadPreset:
            return answer<msg::LoadPreset>(
                payload, [&](const auto& q) { return plugin.loadPreset(q.preset); });
        case Op::Service:
            return answer<msg::Service>(payload, [&](const auto&) { return hosted.takeNews(); });
        case Op::TakeIdleOutputs:
            return answer<msg::TakeIdleOutputs>(payload,
                                                [&](const auto&) -> Result<Instance::IdleOutputs> {
                                                    return hosted.takeIdleOutputs();
                                                });
        case Op::EditorOpen:
            return answer<msg::EditorOpen>(payload,
                                           [&](const auto& q) { return hosted.openEditor(q); });
        case Op::EditorResize:
            return answer<msg::EditorResize>(
                payload, [&](const auto& q) { return hosted.editor().resize(q.width, q.height); });
        case Op::EditorScale:
            return answer<msg::EditorScale>(
                payload, [&](const auto& q) { return hosted.editor().rescale(q.scale); });
        case Op::EditorClose:
            return answer<msg::EditorClose>(payload,
                                            [&](const auto&) -> Result<std::optional<EditorFrame>> {
                                                return hosted.editor().close();
                                            });
        case Op::EditorRequests:
            return answer<msg::EditorRequests>(
                payload, [&](const auto&) -> Result<Instance::EditorRequests> {
                    return hosted.takeEditorRequests();
                });
        default:
            return refuse("bridge.op", "unknown request", "/op",
                          "use matching host and bridge builds");
    }
}

}  // namespace supple::host::bridge

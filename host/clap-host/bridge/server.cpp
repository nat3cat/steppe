// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "server.h"

#include <algorithm>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include "../src/editor_platform.h"
#include "../src/platform.h"
#include "supple/base/rt.h"
#include "supple/base/thread.h"
#include "supple/diagctx/crash.h"
#include "supple/diagctx/table.h"
#include "supple/json/json.h"

namespace supple::host::bridge {

bool Bridge::keepRun(std::uint32_t instanceId, std::uint32_t version, Resource fd) {
    if (instanceId != 0 || version != diagctx::kRunVersion || runKept || fd < 0 ||
        !regularFile(fd)) {
        if (fd >= 0) closeResource(fd);
        return fail(Error("bridge.run",
                          "not the run file of version " + std::to_string(diagctx::kRunVersion),
                          "/fd", "send one file, once, with instance 0"));
    }
    diagctx::setRunFile(fd);
    runKept = true;
    return reply(Writer{});
}

bool Bridge::handle(Op op, std::uint32_t instanceId, Reader& r, Resource fd, int descriptorCount) {
    replyId = instanceId;
    if (!validRequest(op, r)) {
        if (fd >= 0) closeResource(fd);
        return fail(Error("bridge.malformed", "malformed request to the plugin bridge", "/payload",
                          "send the exact payload defined for this bridge operation"));
    }
    if (descriptorCount < 0) descriptorCount = fd >= 0 ? 1 : 0;
    if (descriptorCount > 1) {
        if (fd >= 0) closeResource(fd);
        return fail(Error("bridge.fd", "exactly one descriptor is allowed", "/fd",
                          "send only the descriptor required by the operation"));
    }
    if (op == Op::SubscribeNotifications) {
        const auto version = r.u32();
        if (version != kVersion && !instanceId && outward < 0) {
            if (fd >= 0) closeResource(fd);
            return fail(Error(
                "bridge.subscription",
                "bridge protocol " + std::to_string(kVersion) + ", host " + std::to_string(version),
                "/version", "use matching host and bridge builds"));
        }
        if (instanceId || outward >= 0 || version != kVersion || fd < 0) {
            if (fd >= 0) closeResource(fd);
            return fail(Error("bridge.subscription", "invalid notification subscription",
                              "/version",
                              "subscribe once with instance 0, matching protocol version and a "
                              "native wake source"));
        }
        if (!validNotification(fd)) {
            closeResource(fd);
            return fail(Error("bridge.fd", "invalid native notification resource", "/fd",
                              "send the signal target of a dedicated nonblocking WakeEvent"));
        }
        outward = fd;
        notifications.acknowledge();
        Writer w;
        w.u32(kVersion);
        return reply(w);
    }
    if (fd >= 0 && op != Op::Activate && op != Op::KeepRun) {
        closeResource(fd);
        return fail(Error("bridge.fd", "unexpected descriptor for this operation", "/fd",
                          "send descriptors only with Activate, SubscribeNotifications or "
                          "KeepRun"));
    }
    if (op == Op::AckNotifications) {
        if (instanceId || outward < 0)
            return fail(Error("bridge.subscription", "ACK requires a subscribed process",
                              "/instance", "subscribe first, then acknowledge with instance 0"));
        notifications.acknowledge();
        Writer w;
        w.u32(static_cast<std::uint32_t>(published.size()));
        for (const std::uint32_t id : published) {
            w.u32(id);
            if (const auto it = instances.find(id); it != instances.end())
                it->second->published = false;
        }
        published.clear();
        return reply(w);
    }
    if (outward < 0) {
        if (fd >= 0) closeResource(fd);
        return fail(Error("bridge.subscription", "notification subscription is required",
                          "/version",
                          "subscribe with the matching bridge protocol before creating instances"));
    }
    if (op == Op::KeepRun) return keepRun(instanceId, r.u32(), fd);
    if (op == Op::Create) {
        if (instanceId != 0) return fail(Error("bridge.instance", "Create requires instance id 0"));
        PluginInfo info;
        info.path = platform::pathFromText(r.str());
        info.id = r.str();
        info.format = r.str();
        HostIdentity identity;
        identity.name = r.str();
        identity.vendor = r.str();
        identity.url = r.str();
        identity.version = r.str();
        if (!r.ok()) return fail(Error("bridge.create", "malformed Create request"));
        auto made = Instance::create(info, identity);
        if (!made) return fail(made.error());
        auto slot = std::make_unique<BridgeInstance>();
        slot->instance = std::move(*made);
        slot->instance->setMainThreadWake(wake);
        slot->wake = &wake;
        const std::uint32_t newId = nextId++;
        slot->id = newId;
        Writer w;
        w.u32(newId);
        w.u32(slot->instance->audioInputChannels());
        w.u32(slot->instance->audioOutputChannels());
        w.u8(slot->instance->acceptsNotes() ? 1 : 0);
        w.u8(slot->instance->info().semantic ? 1 : 0);
        w.u32(slot->instance->sidechainChannels());
        w.u8(slot->instance->hasEditor() ? 1 : 0);
        w.u8(slot->instance->outputsNotes() ? 1 : 0);
        const auto& aux = slot->instance->auxOutputPorts();
        const auto ports = std::min<std::size_t>(aux.size(), kMaxAuxPorts);
        w.u32(static_cast<std::uint32_t>(ports));
        for (std::size_t i = 0; i < ports; ++i) {
            w.str(aux[i].name);
            w.u32(aux[i].channels);
        }
        instances.emplace(newId, std::move(slot));
        return reply(w);
    }
    auto it = instances.find(instanceId);
    if (it == instances.end()) {
        if (fd >= 0) closeResource(fd);
        return fail(Error("bridge.no_instance", "unknown instance id"));
    }
    BridgeInstance& slot = *it->second;
    auto& instance = slot.instance;
    auto& map = slot.map;
    auto& mapSize = slot.mapSize;
    auto& hdr = slot.hdr;
    auto& layout = slot.layout;
    auto& audio = slot.audio;
    auto& lifecycle = slot.lifecycle;
    auto stopAudio = [&] { slot.stopAudio(); };
    auto unmap = [&] { slot.unmap(); };
    switch (op) {
        case Op::Create:
        case Op::SubscribeNotifications:
        case Op::AckNotifications:
        case Op::KeepRun:
            break;
        case Op::Activate: {
            const double rate = r.f64();
            const std::uint32_t minFrames = r.u32(), maxFrames = r.u32(), size = r.u32();
#if defined(_WIN32)
            const auto requestEvent = static_cast<Resource>(r.u64());
            const auto doneEvent = static_cast<Resource>(r.u64());
#endif
            if (fd < 0 || !r.ok() || size < sizeof(Header)) {
                closeResource(fd);
#if defined(_WIN32)
                closeResource(requestEvent);
                closeResource(doneEvent);
#endif
                if (fd < 0) return fail(Error("bridge.activate", "no shared memory"));
                return fail(Error("bridge.activate", "invalid shared memory size or request"));
            }
            stopAudio();
            unmap();
#if defined(_WIN32)
            if (!slot.signals.adopt(requestEvent, doneEvent)) {
                closeResource(fd);
                return fail(Error("bridge.activate", "invalid shared audio signal handles",
                                  "/events", "send a distinct request/done auto-reset event pair"));
            }
#endif
            map = mapMemory(fd, size);
            closeResource(fd);
            if (!map) {
                unmap();
                return fail(Error("bridge.activate", "could not map the shared memory"));
            }
            mapSize = size;
            hdr = static_cast<Header*>(map);
            layout = Layout(hdr->maxFrames, hdr->inChannels, hdr->outChannels, hdr->keyChannels,
                            hdr->auxOutChannels);
            if (hdr->magic != kMagic || hdr->version != kVersion || layout.size > size ||
                hdr->maxFrames != maxFrames || maxFrames == 0 || hdr->inChannels > kMaxChannels ||
                hdr->outChannels > kMaxChannels || hdr->keyChannels > kMaxChannels ||
                hdr->auxOutChannels > kMaxAuxChannels) {
                unmap();
                return fail(Error("bridge.activate", "shared memory layout mismatch"));
            }
            (void)instance->setSidechainActive(hdr->keyActive != 0);
            auto st = instance->activate(rate, minFrames, maxFrames);
            if (!st) {
                unmap();
                return fail(st.error());
            }
            slot.rate = rate;
            const std::uint32_t first = hdr->request.load(std::memory_order_acquire);
            // Numbered in creation order, from 1 (the report's `worker`), and wrapping
            // past 65535 to 1 so the number stays one the report accepts.
            static std::atomic<std::uint32_t> audioThreads{0};
            const auto number = static_cast<std::uint16_t>(
                1 + audioThreads.fetch_add(1, std::memory_order_relaxed) % 65535);
            audio = std::thread([&slot, first, number] {
                nameThread("audio-bridge");
                // Cold, before the first block: a crash report names this thread by it. The
                // slot is released when the thread ends.
                (void)diagctx::registerThread(diagctx::ThreadRole::BridgeAudio, number);
                rt::prefaultStack();  // ADR-0025
                slot.audioLoop(first);
            });
            // The widths the plug-in settled on (a VST3 may adapt a layout
            // at activation): the host re-maps when they differ.
            Writer w;
            w.u32(instance->audioInputChannels());
            w.u32(instance->audioOutputChannels());
            w.u32(instance->sidechainChannels());
            const auto& aux = instance->auxOutputPorts();
            const auto ports = std::min<std::size_t>(aux.size(), kMaxAuxPorts);
            w.u32(static_cast<std::uint32_t>(ports));
            for (std::size_t i = 0; i < ports; ++i) {
                w.str(aux[i].name);
                w.u32(aux[i].channels);
            }
            return reply(w);
        }
        case Op::Deactivate:
            stopAudio();
            // A start answered after the host's live deadline passed may
            // have left it processing (ADR-0081); this thread is its audio
            // thread now that that one has ended.
            if (instance->processing()) instance->stopProcessing();
            instance->deactivate();
            unmap();
            return reply(Writer{});
        case Op::Params: {
            const auto params = instance->params();
            Writer w;
            w.u32(static_cast<std::uint32_t>(params.size()));
            for (const ParamInfo& p : params) {
                w.u32(p.id);
                w.str(p.name);
                w.str(p.module);
                w.f64(p.min);
                w.f64(p.max);
                w.f64(p.def);
                w.u32(p.flags);
            }
            return reply(w);
        }
        case Op::ParamValue:
            return replyOr(instance->paramValue(r.u32()), [](Writer& w, double v) { w.f64(v); });
        case Op::ParamText: {
            const std::uint32_t id = r.u32();
            return replyOr(instance->paramText(id, r.f64()),
                           [](Writer& w, const std::string& s) { w.str(s); });
        }
        case Op::ParamFromText: {
            const std::uint32_t id = r.u32();
            return replyOr(instance->paramFromText(id, r.str()),
                           [](Writer& w, double v) { w.f64(v); });
        }
        case Op::SetParam: {
            const std::uint32_t id = r.u32();
            return replyStatus(instance->setParam(id, r.f64()));
        }
        case Op::NormalizedParam: {
            const std::uint32_t id = r.u32();
            return replyOr(instance->normalizedParam(id, r.f64()),
                           [](Writer& w, double v) { w.f64(v); });
        }
        case Op::PlainParam: {
            const std::uint32_t id = r.u32();
            return replyOr(instance->plainParam(id, r.f64()),
                           [](Writer& w, double v) { w.f64(v); });
        }
        case Op::Latency: {
            Writer w;
            w.u32(instance->latency());
            w.u32(instance->tail());
            w.u8(instance->reportsTail() ? 1 : 0);
            return reply(w);
        }
        case Op::SemanticSchema:
            return replyOr(instance->semanticSchema(),
                           [](Writer& w, const json::Value& v) { w.str(json::writeCompact(v)); });
        case Op::PluginStatus:
            return replyOr(instance->pluginStatus(),
                           [](Writer& w, const json::Value& v) { w.str(json::writeCompact(v)); });
        case Op::FactoryPatches:
            return replyOr(instance->factoryPatches(),
                           [](Writer& w, const json::Value& v) { w.str(json::writeCanonical(v)); });
        case Op::NoteNames:
            return replyOr(
                instance->noteNames(), [](Writer& w, const std::vector<NoteNameInfo>& list) {
                    json::Value arr = json::Value::array();
                    for (const auto& n : list) {
                        arr.push_back(
                            json::Value::object({{"name", n.name},
                                                 {"key", static_cast<std::int64_t>(n.key)},
                                                 {"channel", static_cast<std::int64_t>(n.channel)},
                                                 {"port", static_cast<std::int64_t>(n.port)}}));
                    }
                    w.str(json::writeCompact(arr));
                });
        case Op::GetPatch:
            return replyOr(instance->getPatch(r.u8() != 0),
                           [](Writer& w, const std::string& s) { w.str(s); });
        case Op::SetPatch: {
            const std::string text = r.str();
            return replyStatus(instance->setPatch(text, r.u32()));
        }
        case Op::Describe:
            return replyOr(instance->describe(r.u8() != 0),
                           [](Writer& w, const std::string& s) { w.str(s); });
        case Op::SaveState:
            return replyOr(instance->saveState(),
                           [](Writer& w, const std::vector<std::uint8_t>& b) { w.blob(b); });
        case Op::TakeIdleOutputs: {
            collect(slot);
            const auto out = std::exchange(slot.idle, {});
            Writer w;
            w.u64(out.dropped);
            w.u32(static_cast<std::uint32_t>(out.events.size()));
            for (const auto& event : out.events) writeOutputEvent(w, event);
            return reply(w);
        }
        case Op::LoadState: {
            const auto bytes = r.blob();
            return replyStatus(instance->loadState(bytes));
        }
        case Op::Service: {
            bool did = false;
            {
                std::lock_guard lock(lifecycle);
                did = instance->serviceMainThread();
                collect(slot);
            }
            const auto n = std::exchange(slot.notes, {});
            const auto log = slot.log.take();
            Writer w;
            w.u8(did ? 1 : 0);
            w.u8(n.stateDirty ? 1 : 0);
            w.u8(n.paramsRescan ? 1 : 0);
            w.u8(n.latencyChanged ? 1 : 0);
            w.u8(n.semanticChanged ? 1 : 0);
            w.u8(n.tailChanged ? 1 : 0);
            w.u32(n.paramsRescanFlags);
            w.u8(std::exchange(slot.processRequested, false) ? 1 : 0);
            if (std::exchange(slot.clearOverflow, false) || n.paramsClear.size() > kMaxParamClears)
                return fail(Error("bridge.notifications_limit", "too many parameter clears",
                                  "/paramsClear",
                                  "drain Service snapshots before accumulating further clears"));
            w.u32(static_cast<std::uint32_t>(n.paramsClear.size()));
            for (const auto& clear : n.paramsClear) {
                w.u32(clear.id);
                w.u32(clear.flags);
            }
            w.u32(n.droppedEvents);
            w.u8(instance->needsAudioFlush() ? 1 : 0);
            w.u32(static_cast<std::uint32_t>(log.size()));
            for (const auto& line : log) w.str(line);
            w.u32(instance->latency());  // a restart may have changed them silently
            w.u32(instance->tail());
            w.u8(instance->reportsTail() ? 1 : 0);
            w.u8(instance->restartPending() ? 1 : 0);  // waits for processing to stop
            w.u8(n.restartError ? 1 : 0);
            if (n.restartError) w.error(*n.restartError);
            return reply(w);
        }
        case Op::EditorOpen: {
            const auto kind = static_cast<NativeWindow::Kind>(r.u8());
            const auto handle = r.u64();
            const double scale = r.f64();
            [[maybe_unused]] const auto frame = readFrame(r);  // Cocoa windows only
            if (!r.ok())
                return fail(Error("bridge.editor", "malformed EditorOpen request", "/editor",
                                  "use a matching host and bridge build"));
            NativeWindow parent{kind, static_cast<std::uintptr_t>(handle)};
#if defined(__APPLE__)
            if (!validFloatingEditorParent(parent))
                return fail(Error(
                    "host.editor.parent", "a bridged Cocoa editor requires its own window",
                    "/editor/parent", "pass Floating with a 32-bit owner window number or zero"));
            if (slot.floating) {
                slot.floating->showAbove(static_cast<std::uint32_t>(handle));
                slot.editor = {};
                return replyOr(Result<Instance::EditorSize>(slot.floatingSize), writeSize);
            }
            auto window = FloatingEditorWindow::create(instance->info().name);
            if (!window) return fail(window.error());
            parent = (*window)->parent();
#endif
            auto size = instance->openEditor(parent, scale);
            // A successful open starts a new view lifetime. Retained close
            // requests from its predecessor must not close the new window.
            if (size) slot.editor = {};
#if defined(__APPLE__)
            if (size) {
                // Where the DAW remembered the window, and at its size when
                // the editor is resizable (the plug-in may adjust it).
                if (frame && size->resizable && frame->width > 0 && frame->height > 0)
                    if (auto accepted = instance->resizeEditor(frame->width, frame->height))
                        *size = *accepted;
                (*window)->resize(size->width, size->height, size->resizable);
                if (frame) (*window)->moveTo(frame->x, frame->y);
                (*window)->showAbove(static_cast<std::uint32_t>(handle));
                slot.floatingSize = *size;
                slot.reportedFrame.reset();  // the first service reports where it is
                slot.floating = std::move(*window);
            }
#endif
            return replyOr(std::move(size), writeSize);
        }
        case Op::EditorResize: {
            const std::uint32_t width = r.u32(), height = r.u32();
            auto size = instance->resizeEditor(width, height);
#if defined(__APPLE__)
            if (size && slot.floating) {
                slot.floatingSize = *size;
                slot.floating->resize(size->width, size->height, size->resizable);
            }
#endif
            return replyOr(std::move(size), writeSize);
        }
        case Op::EditorScale: {
            auto size = instance->setEditorScale(r.f64());
#if defined(__APPLE__)
            if (size && slot.floating) {
                slot.floatingSize = *size;
                slot.floating->resize(size->width, size->height, size->resizable);
            }
#endif
            return replyOr(std::move(size), writeSize);
        }
        case Op::EditorClose: {
            Writer w;
            std::optional<Instance::EditorFrame> last;
#if defined(__APPLE__)
            if (slot.floating) last = slot.floating->frame();
#endif
            instance->closeEditor();
#if defined(__APPLE__)
            slot.floating.reset();
            slot.reportedFrame.reset();
#endif
            writeFrame(w, last);
            return reply(w);
        }
        case Op::EditorRequests: {
            collect(slot);
            const auto q = std::exchange(slot.editor, {});
            Writer w;
            w.u8(q.resize ? 1 : 0);
            w.u8(q.closed ? 1 : 0);
            w.u32(q.width);
            w.u32(q.height);
            w.u8(q.show ? 1 : 0);
            w.u8(q.hide ? 1 : 0);
            writeFrame(w, q.frame);
            return reply(w);
        }
        case Op::Destroy:
            stopAudio();
            instance->closeEditor();
            if (instance->processing()) instance->stopProcessing();
            instance.reset();
            unmap();
            reply(Writer{});
            if (slot.published) std::erase(published, slot.id);  // no ACK names it now
            instances.erase(it);
            return true;  // an idle pool-owned bridge must accept the next Create
    }
    return fail(Error("bridge.op", "unknown request"));
}

}  // namespace supple::host::bridge

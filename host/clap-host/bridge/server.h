// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The bridge's main thread: the instances it hosts and the host's requests of them.
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <utility>
#include <vector>

#include "../src/bridge_notifications.h"
#include "../src/bridge_protocol.h"
#include "hosted_instance.h"
#include "supple/base/main_thread_wake.h"

namespace supple::host::bridge {

struct Bridge {
#if defined(_WIN32)
    std::unique_ptr<NativeControl> control;
    Control sock = noControl;
#else
    Control sock = kControlFd;
#endif
    MainThreadWake wake;  // outlives every instance and its callback threads
    Resource outward = noResource;
    bool runKept = false;  // the run file (KeepRun), taken once
    NotificationLatch notifications;
    ~Bridge() {
        if (outward != noResource) closeResource(outward);
    }
    // The instances with captures since the last ACK, which the ACK names so
    // the parent pulls only those (item D: it pulled every instance).
    std::vector<std::uint32_t> published;
    void collect(BridgeInstance& slot) {
        if (!slot.collect()) return;
        notifications.publish();
        if (!std::exchange(slot.published, true)) published.push_back(slot.id);
    }
    bool announce() {
        if (outward < 0 || !notifications.announce()) return true;
        return signalNotification(outward);
    }
    std::map<std::uint32_t, std::unique_ptr<BridgeInstance>> instances;
    std::uint32_t nextId = 1;
    std::uint32_t replyId = 0;

    bool reply(const Writer& w) {
        return sendFrame(sock, static_cast<std::uint32_t>(Reply::Ok), replyId, w.bytes);
    }
    bool fail(const Error& e) {
        Writer w;
        w.error(e);
        return sendFrame(sock, static_cast<std::uint32_t>(Reply::Error), replyId, w.bytes);
    }
    template <class T>
    bool replyOr(const Result<T>& r, auto&& write) {
        if (!r) return fail(r.error());
        Writer w;
        write(w, *r);
        return reply(w);
    }
    bool replyStatus(const supple::Status& st) { return st ? reply(Writer{}) : fail(st.error()); }
    static void writeSize(Writer& w, const Instance::EditorSize& size) {
        w.u32(size.width);
        w.u32(size.height);
        w.u8(size.resizable ? 1 : 0);
    }

    // KeepRun: the file this process describes its plug-ins and its own crash in (ADR-0083), taken
    // once and kept open for the life of the process.
    bool keepRun(std::uint32_t instanceId, std::uint32_t version, Resource fd);

    // Returns false to exit.
    bool handle(Op op, std::uint32_t instanceId, Reader& r, Resource fd, int descriptorCount = -1);
};

}  // namespace supple::host::bridge

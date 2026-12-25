// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A bridge played by the test: what the host does with answers no real bridge gives.
#pragma once

#include <doctest/doctest.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <limits>
#include <memory>
#include <utility>

#include "../src/bridge_notifications.h"
#include "../src/bridge_timing.h"
#include "../src/bridge_transport.h"
#include "../src/remote_instance.h"
#include "supple/host/instance.h"

namespace supple::host {

struct BridgeTestAccess {
    // What an Instance would own for them. No test here reads either.
    static std::unique_ptr<RemoteInstance> bare(std::shared_ptr<BridgeProcess> process) {
        static Signals signals;
        static PluginLog log;
        std::unique_ptr<RemoteInstance> instance(new RemoteInstance(signals, log));
        instance->process_ = std::move(process);
        return instance;
    }
    static void setPorts(RemoteInstance& i, PluginPorts ports) { i.ports_ = std::move(ports); }
    static std::unique_ptr<RemoteInstance> controlPlane(std::shared_ptr<BridgeProcess> process) {
        auto instance = bare(std::move(process));
        instance->instanceId_ = 1;
        instance->editorOpen_ = true;
        instance->process_->members_.push_back(instance.get());
        return instance;
    }
    static void setMaxMessage(BridgeProcess& process, std::size_t bytes) {
        process.maxMessage_ = bytes;
    }
    static void setId(RemoteInstance& i, std::uint32_t id) { i.instanceId_ = id; }
    static void deliver(BridgeProcess& process) {
        process.ackPending_.store(true, std::memory_order_release);
        process.delivery_.fetch_add(1, std::memory_order_release);
    }
    // `previous`: the last request number the arena has seen.
    static std::unique_ptr<RemoteInstance> dataPlane(std::shared_ptr<BridgeProcess> process,
                                                     void* arena, bridge::Layout layout,
                                                     std::uint32_t previous = 0) {
        auto instance = bare(std::move(process));
        instance->map_ = arena;
        instance->hdr_ = static_cast<bridge::Header*>(arena);
        instance->layout_ = layout;
        instance->seq_ = previous;
        return instance;
    }
    // Gated tests: consecutive late calls never fail the instance as hung.
    static void neverHung(RemoteInstance& instance) {
        instance.lateFailNs_ = std::numeric_limits<std::int64_t>::max();
    }
    static bool pendingDirty(const std::shared_ptr<BridgeProcess>& process, std::size_t member) {
        return process->members_.at(member)->pendingNotes_.stateDirty;
    }
    static std::shared_ptr<BridgeProcess> adopt(int socket,
                                                std::unique_ptr<bridge::NativeChild> child) {
        auto process = adopt(socket, child->pid());
        process->child_ = std::move(child);
        return process;
    }
    static Status subscribe(BridgeProcess& process) { return process.initializeNotifications(); }
    // A child the test spawned itself, watched by its pid (no owner: the
    // test reaps it), so BridgeProcess::alive() tells a slow bridge from a
    // dead one, as for a bridge the product launched.
    static std::unique_ptr<bridge::NativeChild> watch(pid_t pid) {
        std::unique_ptr<bridge::NativeChild> child(new bridge::NativeChild);
        child->pid_ = pid;
        return child;
    }
    static std::shared_ptr<BridgeProcess> adopt(int socket, pid_t pid) {
        std::shared_ptr<BridgeProcess> process(new BridgeProcess);
        process->sock_ = socket;
        process->pid_ = pid;
        return process;
    }
};

// Scripted peers bypass the production launcher and retain their own PID owner.
struct ScriptedChild {
    pid_t pid;
    // Ends it now: a process that watches this child waits for its exit when
    // it is destroyed, so the child must be gone before that, not after.
    void stop() {
        if (pid <= 0) return;
        ::kill(pid, SIGKILL);
        while (::waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {
        }
        pid = -1;
    }
    ~ScriptedChild() { stop(); }
};

}  // namespace supple::host

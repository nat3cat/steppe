// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// One plug-in of the bridge: the instance, what it has to tell the host, and the audio thread
// that runs the host's commands from the shared memory.
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

#include "../src/bridge_memory.h"
#include "../src/bridge_signals.h"
#include "../src/editor_platform.h"
#include "../src/plugin_log.h"
#include "supple/base/main_thread_wake.h"
#include "supple/host/instance.h"

namespace supple::host::bridge {

struct BridgeInstance {
    std::unique_ptr<Instance> instance;
    MainThreadWake* wake = nullptr;
#if defined(__APPLE__)
    std::unique_ptr<FloatingEditorWindow> floating;
    Instance::EditorSize floatingSize;
    std::optional<Instance::EditorFrame> reportedFrame;  // the last one sent to the DAW
#endif
    std::uint32_t id = 0;
    bool published = false;  // listed in Bridge::published, for the next ACK
    Instance::Notifications notes;
    Instance::IdleOutputs idle;
    Instance::EditorRequests editor;
    PluginLog log;
    bool processRequested = false, clearOverflow = false;
    std::uint32_t latency = 0, tail = 0;
    bool reportsTail = false, restartPending = false, needsFlush = false;

    // Main only, under lifecycle: consuming the local queues is a new
    // publication, whereas draining these retained snapshots is not.
    bool collect();

    void* map = nullptr;
    std::size_t mapSize = 0;
    Header* hdr = nullptr;
    SharedSignals signals;
    Layout layout{0, 0, 0};
    double rate = 0;  // of the current activation
    std::thread audio;
    std::atomic<bool> quit{false};
    // Serializes the plugin's lifecycle: the main thread's servicing (which
    // may restart the plugin: deactivate + activate) against the audio
    // thread's start/stop/reset/flush commands. process() takes no lock: it
    // only runs between start and stop, when no restart can happen.
    std::mutex lifecycle;

    // --- the audio thread ---------------------------------------------------------------

    // `last`: the request sequence when Activate was handled — taken on the
    // main thread before its reply, so a command the host sends right after
    // is never mistaken for one already served, however late this starts.
    void audioLoop(std::uint32_t last);
    void stopAudio();
    void unmap();
};

}  // namespace supple::host::bridge

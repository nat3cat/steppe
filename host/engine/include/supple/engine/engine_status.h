// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>
#include "supple/engine/realtime.h"
#include "supple/engine/runtime_protection.h"
#include "supple/engine/sync_settings.h"
#include "supple/host/bridge_live.h"
#include "supple/json/json.h"

namespace supple::engine {
// Meter entries a full ring dropped: the renderer's ring and the audio
// callback's. A drop means a strip's peak/RMS missed a block, not that audio
// was lost.
struct MeterDrops {
    std::int64_t renderer = 0, callback = 0;
};

// One thread class's scheduling as engine.status reports it (ADR-0026).
struct ThreadClass {
    ThreadPolicy::Kind policy = ThreadPolicy::Kind::None;
    std::int64_t priority = 0;
};
struct EngineScheduling {
    ThreadClass callback, live, renderer, background;
};

// Where live bridged calls spent their time, and why cycles with them ran
// late (ADR-0081 diagnostics): host::BridgeTiming's live calls, process-wide,
// and the engine's overrun causes. Times in microseconds.
struct EngineBridgeTiming {
    // late: posted calls and waits on an earlier late block that missed.
    std::int64_t calls = 0, late = 0, settles = 0, pastDeadline = 0, spun = 0;
    double waitMaxUs = 0, waitMeanUs = 0, wakeMaxUs = 0, wakeMeanUs = 0;
    double workMaxUs = 0, returnMaxUs = 0, longestCycleUs = 0;
    std::int64_t wakesOver200us = 0, wakesOver1ms = 0;
    std::vector<std::int64_t> bridgeCpus;
    std::int64_t migrations = 0, classMismatches = 0;
    std::int64_t overrunsLateWait = 0, overrunsSlowBridge = 0, overrunsNotWaiting = 0;
};
EngineBridgeTiming bridgeTimingStatus(const host::BridgeTiming::Calls& live,
                                      const Engine::BridgeOverruns& overruns);

// The live helpers' audio workgroup membership (ADR-0038); see WorkgroupStatus.
struct EngineWorkgroup {
    std::string state = "none";
    std::int64_t joined = 0, failed = 0, osError = 0;
    std::string message, hint;
};

// Live counters for frequent GUI updates. Defaults while stopped.
struct DeviceReadout {
    bool running = false;
    std::string backend;
    double sampleRate = 0;
    std::int64_t block = 0, period = 0;
    std::int64_t deviceLatency = 0;  // frames
    std::int64_t xruns = 0;          // the device's, plus bridgeLate
    std::int64_t processErrors = 0;
    std::int64_t bridgeLate = 0;  // callback cycles a bridged plug-in made late (ADR-0081)
    std::int64_t anticipationMisses = 0;
    bool restartNeeded = false;
    DeadlineReport deadline;  // the callback against its deadline; zero while stopped
};

// The real-time engine as engine.status reports it.
struct EngineStatus : DeviceReadout {
    bool preparingAudio = false;
    std::uint64_t preparedVersion = 0, preparationVersion = 0;
    std::string preparationError;
    std::int64_t planLatency = 0;  // frames
    std::int64_t cycles = 0;
    EngineBridgeTiming bridgeTiming;
    std::int64_t midiDropped = 0, midiOutDropped = 0, midiLeadFrames = 0;
    json::Value midiInputs = json::Value::array(), midiOutputs = json::Value::array();
    std::vector<MidiInputWarning> midiOutputWarnings;
    std::vector<std::int64_t> midiOutputLatency;
    std::vector<MidiInputWarning> midiWarnings;
    bool midiDevicesChanged = false;
    std::string midiDevicesMessage;
    bool anticipative = false;  // rendering ahead on the worker pool (ADR-0012)
    std::int64_t liveHelpers = 0;
    EngineScheduling scheduling;  // recorded at start; "none" while stopped
    CpuPlacement cpuPlacement;
    EngineWorkgroup workgroup;
    std::vector<std::string> warnings;
    RuntimeProtectionStatus memoryLock;
    RuntimeProtectionStatus cpuIdleLatency;
    ThpOptOutStatus thpOptOut;
    // Page faults since the engine started (realtime.md): on Linux the
    // callback's and the live helpers' ("audio_threads"), elsewhere the whole
    // process's ("process"); "none" while stopped. `major` is unset where the
    // platform does not tell minor and major apart (Windows).
    struct AudioPageFaults {
        std::string scope = "none";
        std::int64_t minor = 0;
        std::optional<std::int64_t> major = 0;
        std::int64_t threads = 0;  // the threads counted, for audio_threads
        bool saturated = false;    // the platform's counter stopped at its limit
    } audioPageFaults;
    MeterDrops meterDrops;              // meter entries dropped by a full ring
    std::vector<std::string> failedFx;  // bridge, reactivation or processing failures
    // fx of a plug-in this run has disabled (plugin.override): placeholders now.
    std::vector<std::string> disabledFx;
    // Isolated instances whose bridge audio thread was refused its scheduling
    // class (ADR-0026, ADR-0081).
    std::vector<std::string> bridgeThreadsRefused;
    std::int64_t dropped = 0, voiceDropped = 0;  // plug-in output/voice transport
    std::int64_t modulationDeferred = 0;         // ADR-0096: events that waited for room
    json::Value failedErrors = json::Value::array();
    SyncReport sync;  // external sync (ADR-0071)
};
}  // namespace supple::engine

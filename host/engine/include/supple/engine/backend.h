// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The audio device driver the engine runs on.
#pragma once

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "supple/base/main_thread_wake.h"
#include "supple/base/result.h"
#include "supple/base/rt.h"
#include "supple/base/thread.h"
#include "supple/engine/device_midi.h"

namespace supple::engine {

struct BackendConfig {
    double sampleRate = 48000.0;
    std::uint32_t blockSize = 256;
    std::uint32_t inputs = 0, outputs = 2;
    bool midiInputs = false;   // open the device's MIDI inputs too (ADR-0016)
    bool midiOutputs = false;  // open hardware MIDI destinations (ADR-0069)
};

// What a running backend reports (for engine.status).
struct BackendStatus {
    std::uint32_t period = 0;         // the device's period, in frames
    std::uint64_t xruns = 0;          // reported by the device
    std::uint32_t outputLatency = 0;  // frames from the backend's outputs to the device
    std::uint32_t inputLatency = 0;   // frames from the device to the backend's inputs
    bool restartNeeded = false;       // the device's rate changed or it went away
    std::string_view restartReason;   // why, for engine.restarting (may be empty)
    bool midiDevicesChanged = false;  // advisory only; audio keeps running
};

// The device callback against its deadline since the engine started
// (engine.status `deadline`). A quantum is a callback with frames (a backend
// may split its period into several); its budget is its frames over the
// device rate. Apart from xruns, which the device reports.
struct DeadlineReport {
    std::uint64_t quanta = 0;
    std::uint64_t overBudget = 0;  // quanta that took longer than their budget
    // Elapsed over budget at the 99th percentile (nearest rank), rounded up
    // to 1 %; 2 stands for twice the budget or more. 0 before any quantum.
    double p99Load = 0;
    double maxUs = 0;             // the longest quantum
    std::uint64_t oversize = 0;   // callbacks longer than the plan's block: played silent
    std::uint64_t nonfinite = 0;  // NaN or infinite output samples played as 0
};

// Whether the live helpers joined the device's audio workgroup (macOS
// CoreAudio; ADR-0038). `state`: "none" (no workgroup applies: other platforms,
// JACK, dummy), "ready" (found, no helper joined), "joined" (every helper that
// tried), "partial", "failed" (lookup refused or every join refused).
struct WorkgroupStatus {
    std::string state = "none";
    std::uint32_t joined = 0;  // helper threads currently in the workgroup
    std::uint32_t failed = 0;  // helper joins refused since start
    std::int64_t osError = 0;  // the last refusal's OS error, 0 if none
    std::string message, hint;
};

// Main-thread view at startup. The helper handles are borrowed in wake order
// for placeLiveThreads only. Linux also supplies the thread observed in the
// device's own callback.
struct LiveThreads {
    using Handle = std::thread::native_handle_type;
    Handle callback{};
    std::span<const Handle> helpers{};
    bool automatic = true;
};

// Applied CPU placement, independent of the scheduling priority. The preferred
// live helpers exclude the callback and can be fewer than the available pool.
struct CpuPlacement {
    enum class Method { System, Hybrid, Ideal, Workgroup };
    Method method = Method::System;
    std::int64_t preferredLiveHelpers = 0;
};

// An audio device driver. The callback runs on the backend's audio thread.
// Contract for stop(): after the last audio cycle and before stop() returns,
// the backend calls the callback once more with frames == 0 on its audio
// thread (a Manual driver: on the caller, which is its audio thread), so the
// engine can stop every plugin where CLAP requires it.
class Backend {
  public:
    using Callback =
        std::function<void(const float* const* in, float* const* out, std::uint32_t frames)>;
    virtual ~Backend() = default;
    // Install before start; relay outlives stop/close. Default backends have no
    // asynchronous status producers. Null detaches after stop/close.
    virtual void setMainThreadWake(MainThreadWake*) {}
    virtual Status start(const BackendConfig& config, Callback callback) = 0;
    virtual void stop() = 0;
    virtual BackendConfig config() const = 0;
    virtual std::string name() const = 0;
    // True when callbacks run on a thread of the backend's own (a device);
    // false for a backend driven by its caller.
    virtual bool ownsThread() const = 0;
    // Native device helpers apply scheduling on their own thread before work.
    // Setup/cleanup are non-RT; the backend outlives all owned thread joins.
    virtual bool nativeThreadPolicy() const { return false; }
    virtual Status prepareCurrentThread(bool) { return okStatus(); }
    virtual void releaseCurrentThread() {}
    // Audio workgroup membership of the live helpers; reads atomics.
    virtual WorkgroupStatus workgroup() const { return {}; }
    // Main thread after start(), before live jobs: configure an idle helper.
    // Normal/dummy backends keep normal scheduling. RT backends MUST override
    // this and refuse unsafe scheduling/capacity (engine then runs serially).
    virtual unsigned liveThreadCapacity() const { return 64; }
    // Once per start after setting live priorities and before publishing any job.
    // Unsupported placement leaves the system policy intact. An error means
    // the live pool is no longer safe to publish and must be discarded.
    virtual Result<CpuPlacement> placeLiveThreads(const LiveThreads&) { return CpuPlacement{}; }
    virtual Status prepareLiveThread(std::thread::native_handle_type) {
        return Error("engine.live_threads", "backend does not support live helper scheduling", {},
                     "use Audio processing threads Limit 1 or a backend supporting live helpers");
    }
    // Main thread after start(): the device callback thread's scheduling, from
    // which the engine derives its background threads' (engine.md §2.2). None
    // when the backend cannot tell (a manual driver's callback is its caller).
    virtual ThreadPolicy callbackPolicy() { return {}; }
    virtual BackendStatus status() const { return {config().blockSize, 0, 0, 0, false, {}}; }
    // MIDI (ADR-0016). Inside the callback only: this cycle's device events,
    // sorted by frame (at most kMaxMidiInputEvents; more are dropped).
    virtual std::span<const MidiInputEvent> midiInput() const { return {}; }
    // Inside the callback only: this cycle's sync messages (ADR-0071), sorted
    // by frame, from every port (at most kMaxSyncMidiEvents; more are dropped,
    // and counted in midiDropped() where the backend reports drops).
    virtual std::span<const SyncMidiEvent> syncMidi() const { return {}; }
    virtual std::uint64_t midiDropped() const { return 0; }
    // The MIDI input ports, named after their devices (fixed while running).
    virtual std::vector<std::string> midiPorts() const { return {}; }
    virtual std::vector<MidiInputWarning> midiWarnings() const { return {}; }
    // Output writes are callback-only, bounded and allocation-free. False
    // counts a rejected event; accepted events may still be lost downstream.
    virtual bool writeMidi(const MidiOutputEvent&) SUPPLE_RT { return false; }
    // Events accepted so far this device period, by every writer (routed
    // MIDI, clock and MTC), for the shared release reserve.
    virtual std::size_t midiOutputUsed() const SUPPLE_RT { return 0; }
    virtual std::vector<std::string> midiOutputPorts() const { return {}; }
    virtual std::uint64_t midiOutDropped() const { return 0; }
    // Loss after callback acceptance, attributed to an output port.
    virtual std::uint64_t midiOutAsyncDropped(std::size_t) const { return 0; }
    virtual std::vector<MidiInputWarning> midiOutputWarnings() const { return {}; }
    // Audio output latency minus MIDI port latency, in frames (signed).
    // At equal cycle frames, positive means MIDI leaves earlier than audio.
    // Routing must DELAY MIDI by this plus the user's offset to align it.
    // Backends do not apply this compensation implicitly. Owner thread only.
    virtual std::vector<std::int64_t> midiOutputLatency() const { return {}; }
    // What each audio input channel is connected to (index 0 = channel 1;
    // "" when unconnected), fixed while running. Main thread.
    virtual std::vector<std::string> inputNames() const { return {}; }
    // What each audio output channel is connected to, likewise (ADR-0056).
    virtual std::vector<std::string> outputNames() const { return {}; }
};

}  // namespace supple::engine

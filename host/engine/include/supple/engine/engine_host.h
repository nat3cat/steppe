// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>
#include "supple/base/main_thread_wake.h"
#include "supple/engine/app_env.h"
#include "supple/engine/engine_status.h"
#include "supple/engine/launch_captures.h"
#include "supple/engine/portaudio.h"
#include "supple/engine/realtime.h"
#include "supple/engine/runtime_protection.h"
#include "supple/json/json.h"

namespace supple::engine {
namespace detail {
class PageFaultWatch;
class RuntimeProtection;
}  // namespace detail

struct EngineDeviceOptions {
    PortAudioOptions native;
    double rate = 0;  // zero: project rate; otherwise asked of the device or graph
    // outputs 0: JACK opens one per physical playback port (2-64), others 2.
    std::uint32_t inputs = 0, outputs = 0;
    bool forceGraph = false;       // JACK on PipeWire: force the block and rate while running
    bool hybridScheduling = true;  // allow the app preference for this device start
};

// The real-time engine and the audio device it runs on: starting and stopping them, starting them
// again after the device changed, and what the two report. Model thread.
class EngineHost {
  public:
    // What the engine plays and who follows it.
    class Client {
      public:
        virtual ~Client() = default;
        // A new engine for the open project, not started.
        virtual std::unique_ptr<Engine> makeEngine(const EngineOptions& options) = 0;
        // `engine` runs on its device and has no plan: set it up and give it the first one. After
        // an error it is stopped again.
        virtual Status engineStarted(Engine& engine) = 0;
        // The engine is about to stop. Its clock still reads.
        virtual void engineStopping(CaptureEnd why) = 0;
        // It is gone. `takes`: what it was recording.
        virtual void engineStopped(Result<std::vector<RecordedTake>> takes) = 0;
        // The rate a device without one of its own runs at.
        virtual double projectRate() const = 0;
        // A launch capture that waits for launch.commit, as a warning.
        virtual std::optional<std::string> keptCaptureWarning() = 0;
    };

    EngineHost(const AppEnv& env, MainThreadWake& wake, Client& client);
    ~EngineHost();  // stop() first: the client may be gone here
    EngineHost(const EngineHost&) = delete;
    EngineHost& operator=(const EngineHost&) = delete;

    // On the caller's backend, which outlives the engine.
    Status start(Backend& backend, const BackendConfig& config, const EngineOptions& options = {});
    // On a backend the host owns: "jack" (the audio device, at the graph's rate), "portaudio" or
    // "dummy" (no device, paced like one, at the project's rate).
    Status start(std::string_view backend, std::uint32_t block, bool anticipative = true,
                 const EngineDeviceOptions& device = {});
    // Also gives up a restart that is under way.
    void stop();
    Engine* engine() const { return engine_.get(); }
    const Backend* backend() const { return backend_; }  // null while stopped

    // Around replacing the project: the engine goes, its device stays open, and resume() starts
    // another engine on it with the same configuration and options. Without a running engine both
    // do nothing. After a failed resume() the engine is stopped and its device closed.
    void suspend();
    Status resume();
    // A restart under way comes back at the start of the project.
    void forgetPosition();

    // The tick's first step: the engine's own main-thread work.
    void service();
    // The tick's last step: stops an engine whose device changed, and tries again to start one
    // that was stopped so, for up to 30 s. Emits engine.restarting and engine.error.
    void followDevice();
    // The service clock at which followDevice() has something to do.
    std::optional<std::uint64_t> nextRetry() const;

    // Plans published by every engine so far. Never repeats a value, and moves when an engine
    // goes.
    std::uint64_t plansPublished() const;

    // Threads per background/live pool, including its caller. 0: Automatic; 1..64: at most that
    // many. The next start uses it, unless its EngineOptions::workers is set.
    unsigned audioThreadLimit() const { return audioThreadLimit_; }
    Status setAudioThreadLimit(unsigned limit);
    // The next start uses it. Either this or its EngineOptions can opt out.
    bool hybridScheduling() const { return hybridScheduling_; }
    void setHybridScheduling(bool enabled) { hybridScheduling_ = enabled; }
    // Applied while an engine runs.
    Status setMemoryLock(bool requested);
    const RuntimeProtectionStatus& memoryLock() const;
    Status setPreventDeepIdle(bool requested);
    const RuntimeProtectionStatus& cpuIdleLatency() const;

    // The device's fields, from one Backend::status() call.
    DeviceReadout device() const;
    // The fields of engine.status about the engine, its device and its threads, with their
    // warnings.
    void report(EngineStatus& status);

  private:
    struct OwnedDevice {
        std::string backend;
        std::uint32_t block = 0;
        bool anticipative = true;
        EngineDeviceOptions options;
    };
    struct SuppliedDevice {
        Backend* backend = nullptr;
        BackendConfig config;
        EngineOptions options;
    };
    struct Suspended {
        Backend* backend = nullptr;
        BackendConfig config;
    };
    struct Restart {
        std::string reason, error;
        double seconds = 0;  // the transport position to restore, in the tempo of `heard`
        std::shared_ptr<const model::Session> heard;
        std::uint64_t until = 0, retryAt = 0, backoff = 0;
    };
    Status launch(Backend& backend, const BackendConfig& config, const EngineOptions& options);
    void halt(CaptureEnd why);
    void retire();  // drops the engine and closes what only runs with it
    void beginRestart(std::string reason);
    void retryRestart();
    void giveUpRestart();
    void emitRestart(std::string_view topic, json::Value event);

    const AppEnv& env_;
    MainThreadWake& wake_;
    Client& client_;
    unsigned audioThreadLimit_ = 0;
    bool hybridScheduling_ = true;
    std::unique_ptr<detail::RuntimeProtection> protections_;
    std::unique_ptr<detail::PageFaultWatch> faults_;
    std::unique_ptr<Backend> ownedBackend_;
    Backend* backend_ = nullptr;
    std::unique_ptr<Engine> engine_;
    EngineOptions askedOptions_;  // the running engine's, before the preferences filled them in
    std::variant<std::monostate, OwnedDevice, SuppliedDevice> recipe_;  // how to start it again
    std::optional<Suspended> suspended_;
    std::optional<Restart> restart_;
    std::optional<BackendStatus> polled_;  // this tick's, while the same engine runs
    std::uint64_t retiredPlans_ = 0;
};
}  // namespace supple::engine

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: what an Instance needs from the thing that runs its plug-in. Three implement it:
// a CLAP in this process (clap_backend.h), a VST3 in this process (vst3_backend.h) and a
// plug-in in a bridge process (remote_instance.h).
//
// The rules that hold for every plug-in are the Instance's, and it keeps them before it calls:
// the calling thread, active and processing and their order, quarantine after a fault, whether
// an editor is open, the adaptation of a mono port, restarts. A backend only translates. A
// capability it lacks is left at the default here; the Instance asks before it uses one.
#pragma once

#include <algorithm>
#include <atomic>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "plugin_log.h"
#include "signals.h"
#include "supple/host/instance.h"
#include "supple/host/presets.h"

namespace supple::host {

class Backend {
  public:
    // Both are the Instance's and outlive the backend.
    Backend(Signals& signals, PluginLog& log) : signals_(signals), log_(log) {}
    virtual ~Backend() = default;
    Backend(const Backend&) = delete;
    Backend& operator=(const Backend&) = delete;

    // As of creation, and again after each activation, at which a plug-in may settle on others.
    const PluginPorts& ports() const { return ports_; }

    // --- lifecycle ---
    struct Activation {
        double sampleRate = 0;
        std::uint32_t minFrames = 0, maxFrames = 0;
        bool keyActive = false;  // something is connected to the key input
        RenderMode mode = RenderMode::Realtime;
    };
    virtual Status activate(const Activation& how) = 0;
    virtual void deactivate() = 0;
    virtual std::uint32_t latency() const = 0;  // while active
    virtual std::uint32_t tail() const = 0;     // UINT32_MAX: infinite
    virtual bool reportsTail() const = 0;
    // Whether connecting or disconnecting the key takes effect only at an activation.
    virtual bool keyFollowsActivation() const { return true; }

    // --- parameters ---
    virtual std::vector<ParamInfo> params() = 0;
    virtual Result<double> paramValue(std::uint32_t id) = 0;
    virtual Result<std::string> paramText(std::uint32_t id, double plain) = 0;
    virtual Result<double> paramFromText(std::uint32_t id, std::string_view text) = 0;
    virtual Status setParam(std::uint32_t id, double plain) = 0;
    virtual Result<double> normalizedParam(std::uint32_t, double plain) { return plain; }
    virtual Result<double> plainParam(std::uint32_t, double normalized) { return normalized; }

    // --- the semantic view and other documents of the plug-in ---
    virtual bool semantic() const { return false; }
    virtual Result<json::Value> semanticSchema() { return unsupported(); }
    virtual Result<std::string> getPatch(bool) { return unsupported(); }
    virtual Status setPatch(std::string_view, std::uint32_t) { return unsupported(); }
    virtual Result<std::string> describe(bool) { return unsupported(); }
    virtual Result<json::Value> pluginStatus() { return json::Value(); }
    virtual Result<json::Value> factoryPatches() { return json::Value::array(); }
    virtual Result<std::vector<NoteNameInfo>> noteNames() { return std::vector<NoteNameInfo>{}; }
    virtual bool traces() const { return false; }
    virtual Status startTrace(std::uint32_t, std::uint32_t) { return unsupported(); }
    virtual Result<json::Value> readTrace() { return unsupported(); }
    virtual bool drawsEditor() const { return false; }
    virtual void watchEditor(bool) {}
    virtual Result<Instance::Picture> drawEditor(double,
                                                 std::span<const clap_supple_pointer_input_t>) {
        return unsupported();
    }

    // --- state ---
    virtual Result<std::vector<std::uint8_t>> saveState() = 0;
    virtual Status loadState(std::span<const std::uint8_t> bytes) = 0;
    virtual Result<std::vector<NativePreset>> programs() { return std::vector<NativePreset>{}; }
    // One that is no file of states (VstFile): the Instance reads those.
    virtual Status loadPreset(const NativePreset&) { return unsupported(); }

    // --- the audio thread ---
    virtual bool startProcessing() SUPPLE_RT = 0;
    virtual bool startUnanswered() const SUPPLE_RT { return false; }
    virtual void stopProcessing() SUPPLE_RT = 0;
    virtual Instance::ProcessResult process(const ProcessBlock& block,
                                            OutputEvents* out) SUPPLE_RT = 0;
    virtual void flushParams() SUPPLE_RT = 0;  // active and not processing
    virtual bool needsAudioFlush() const { return false; }
    virtual void reset() SUPPLE_RT = 0;  // while active
    virtual bool processRequested() const SUPPLE_RT = 0;
    virtual bool takeProcessRequest() SUPPLE_RT = 0;
    virtual std::uint64_t restsFor() const SUPPLE_RT { return 0; }

    // --- the main thread's servicing ---
    // The host has a main-thread wake now; Signals already rings it.
    virtual void subscribe(MainThreadWake&) {}
    // Runs what the plug-in asked the main thread for. True if anything was done.
    virtual bool service() = 0;
    // The plug-in asked to be deactivated and activated again.
    bool restartPending() const SUPPLE_RT { return restart_.load(std::memory_order_acquire); }
    // The same, taken by the caller, who then does it.
    virtual bool takeRestart() { return restart_.exchange(false); }
    // The latency it has if it was restarted other than by takeRestart() since this was asked last.
    virtual std::optional<std::uint32_t> takeReturn() { return {}; }
    // The plug-in is not called again: forget what it asked for.
    virtual void dropRequests() { restart_ = false; }
    virtual Instance::Notifications takeNotifications() = 0;
    virtual Instance::IdleOutputs takeIdleOutputs() { return {}; }
    // Moves what the audio thread logged into the log.
    virtual void collectLog() {}

    // --- the editor ---
    virtual bool hasEditor() = 0;
    virtual Result<Instance::EditorSize> openEditor(NativeWindow parent, double scale,
                                                    std::optional<EditorFrame> frame) = 0;
    virtual Result<Instance::EditorSize> resizeEditor(std::uint32_t width,
                                                      std::uint32_t height) = 0;
    // `from`: the scale it had.
    virtual Result<Instance::EditorSize> setEditorScale(double scale, double from) = 0;
    // The frame of a window the bridge owned.
    virtual std::optional<EditorFrame> closeEditor() = 0;
    // `closed` says that the editor is gone and needs no closeEditor().
    virtual Instance::EditorRequests takeEditorRequests() = 0;
    virtual std::vector<std::pair<int, std::uint32_t>> watchedFds() const { return {}; }
    virtual void onFd(int, std::uint32_t) {}
    virtual int nextTimerMs() const { return -1; }

    virtual const clap_plugin_t* raw() const { return nullptr; }

  protected:
    static Error unsupported() {
        return Error("host.unsupported", "the plug-in does not offer this");
    }
    // Sets the output ports: the main one of `channels`, called `name`, then `others`. What the
    // main one has past a strip's pair comes before those, in pairs as a strip counts them.
    void setOutputs(std::uint32_t channels, const std::string& name,
                    std::vector<AudioPortInfo> others) {
        ports_.out = std::min(channels, 2u);
        ports_.outPastPair = channels - ports_.out;
        ports_.aux.clear();
        for (std::uint32_t c = 3; c <= channels; c += 2) {
            const bool pair = c < channels;
            ports_.aux.push_back({(name.empty() ? "Main" : name) + " " + std::to_string(c) +
                                      (pair ? "/" + std::to_string(c + 1) : ""),
                                  pair ? 2u : 1u});
        }
        std::ranges::move(others, std::back_inserter(ports_.aux));
    }
    Signals& signals_;
    PluginLog& log_;
    PluginPorts ports_;
    std::atomic<bool> restart_{false};
};

}  // namespace supple::host

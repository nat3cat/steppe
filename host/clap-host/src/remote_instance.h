// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: a plug-in in a bridge process, as the host holds it.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "backend.h"
#include "bridge_memory.h"
#include "bridge_messages.h"
#include "bridge_process.h"
#include "bridge_signals.h"

namespace supple::host {

// A plug-in in a bridge process: each call is a request there, or, on the audio thread, a
// command in shared memory.
class RemoteInstance final : public Backend {
  public:
    static Result<std::unique_ptr<RemoteInstance>> create(const PluginInfo& info,
                                                          const HostIdentity& identity,
                                                          std::shared_ptr<BridgeProcess> process,
                                                          Signals& signals, PluginLog& log);
    ~RemoteInstance() override;

    // --- main thread ---
    // The bridge's shared memory is laid out for the widths asked for. A plug-in that settles
    // on others (a VST3 may) is activated once more, at its own.
    Status activate(const Activation& how) override;
    void deactivate() override;
    std::uint32_t latency() const override { return latency_; }
    std::uint32_t tail() const override { return tail_; }
    bool reportsTail() const override { return reportsTail_; }
    std::vector<ParamInfo> params() override;
    Result<double> paramValue(std::uint32_t id) override;
    Result<std::string> paramText(std::uint32_t id, double plain) override;
    Result<double> paramFromText(std::uint32_t id, std::string_view text) override;
    Status setParam(std::uint32_t id, double plain) override;
    Result<double> normalizedParam(std::uint32_t id, double plain) override;
    Result<double> plainParam(std::uint32_t id, double normalized) override;
    bool semantic() const override { return semantic_; }
    Result<json::Value> semanticSchema() override;
    Result<std::string> getPatch(bool changedOnly) override;
    Status setPatch(std::string_view json, std::uint32_t mode) override;
    Result<std::string> describe(bool changedOnly) override;
    Result<json::Value> pluginStatus() override;
    Result<json::Value> factoryPatches() override;
    Result<std::vector<NoteNameInfo>> noteNames() override;
    Result<std::vector<std::uint8_t>> saveState() override;
    Status loadState(std::span<const std::uint8_t> bytes) override;
    Result<std::vector<NativePreset>> programs() override;
    Status loadPreset(const NativePreset& preset) override;

    void subscribe(MainThreadWake& wake) override;
    // Takes in what the bridge has told of this plug-in; asks it only without a subscription.
    bool service() override;
    // The bridge restarts the plug-in itself. restartPending() is as of the last service().
    bool takeRestart() override { return false; }
    std::optional<std::uint32_t> takeReturn() override { return std::exchange(returned_, {}); }
    Instance::Notifications takeNotifications() override { return std::exchange(notes_, {}); }
    Instance::IdleOutputs takeIdleOutputs() override;
    std::uint64_t restsFor() const SUPPLE_RT override {
        return restsFor_.load(std::memory_order_relaxed);
    }
    bool needsAudioFlush() const SUPPLE_RT override {
        return needsAudioFlush_.load(std::memory_order_acquire);
    }
    bool processRequested() const SUPPLE_RT override {
        return processRequested_.load(std::memory_order_acquire);
    }
    bool takeProcessRequest() SUPPLE_RT override {
        return processRequested_.exchange(false, std::memory_order_acq_rel);
    }

    // The bridge puts the editor in the host's window, or in one of its own (macOS).
    bool hasEditor() override { return hasEditor_ && !failed(); }
    Result<Instance::EditorSize> openEditor(NativeWindow parent, double scale,
                                            std::optional<EditorFrame> frame) override;
    Result<Instance::EditorSize> resizeEditor(std::uint32_t width, std::uint32_t height) override;
    Result<Instance::EditorSize> setEditorScale(double scale, double from) override;
    std::optional<EditorFrame> closeEditor() override;
    Instance::EditorRequests takeEditorRequests() override;

    // --- audio thread ---
    // False when the plug-in refused, or when the bridge has not answered yet
    // (startUnanswered(): a live deadline passed first; asking again later
    // gets the answer, ADR-0081).
    bool startProcessing() SUPPLE_RT override;
    bool startUnanswered() const SUPPLE_RT override { return startUnanswered_; }
    // While a late request is outstanding these are kept, in this order and
    // once each, and sent before the next block: stop, reset, flush. A reset
    // drops the notes carried from skipped blocks.
    void stopProcessing() SUPPLE_RT override;
    void reset() SUPPLE_RT override;
    void flushParams() SUPPLE_RT override;
    Instance::ProcessResult process(const ProcessBlock& block,
                                    OutputEvents* out) SUPPLE_RT override;
    // Events a skipped block carries to the next one the plug-in processes.
    static constexpr std::uint32_t kMaxCarried = 512;

    // --- the bridge itself ---
    // This instance's deadline off the callback; 0: bridgeDeadlineMs().
    // Atomic: any thread may set it at any time, and a wait already under
    // way keeps the deadline it started with.
    void setCallDeadlineMs(int ms) {
        callDeadlineMs_.store(std::max(ms, 0), std::memory_order_relaxed);
    }
    int callDeadlineMs() const { return callDeadlineMs_.load(std::memory_order_relaxed); }
    void abandon() { process_->abandon(); }  // any thread (BridgeProcess::abandon)
    bool failed() const { return process_->failed(); }
    // The bridge's audio thread did not get the class its last command asked for.
    bool classRefused() const { return classRefused_.load(std::memory_order_relaxed); }
    std::string failure() const;
    // Main thread: the end of a failed bridge is observed here, so the id does not wait for some
    // other call to touch the bridge (the engine, which has a wake, does not pull a failed one).
    std::string incident() const {
        if (process_->failed()) process_->reap();
        return process_->incident();
    }
    int bridgePid() const { return process_->pid(); }

  private:
    friend struct BridgeTestAccess;
    friend class BridgeProcess;
    using Backend::Backend;
    // One activation, for the widths in ports_; returns the ones the plug-in settled on.
    Result<PluginPorts> activateOnce(const Activation& how);
    void take(const bridge::msg::Delays& delays);
    // Each asks the bridge for what is new and adds it to what is pending.
    void pullSnapshot();
    bool pullService();
    void pullIdleOutputs();
    void pullEditorRequests();
    MainThreadWake* wake_ = nullptr;  // protected by process subscribersMutex_
    Instance::Notifications pendingNotes_;
    Instance::IdleOutputs pendingIdle_;
    Instance::EditorRequests pendingEditor_;
    Instance::Notifications notes_;  // taken in by service(), not yet read
    bool pendingWork_ = false, editorOpen_ = false;
    bool semantic_ = false, hasEditor_ = false;
    template <class M>
    Result<typename M::Reply> ask(M message, bridge::Resource sent = bridge::noResource,
                                  int timeoutMs = BridgeProcess::kRequestMs) {
        if constexpr (std::is_base_of_v<bridge::msg::Changing, M>) process_->queueRefresh(this);
        return process_->ask(std::move(message), instanceId_, sent, patience(timeoutMs));
    }
    // An instance with a deadline of its own (an offline render's) gives its requests at least
    // what its lifecycle commands get.
    int patience(int timeoutMs) const;
    enum class Sent : std::uint8_t { Answered, Late, Unsent };
    // Posts `cmd` and waits for its answer; Late leaves it outstanding.
    // Requires a settled instance.
    Sent post(bridge::Cmd cmd) SUPPLE_RT;
    // settle(), then post(): false unless it was answered.
    bool command(bridge::Cmd cmd) SUPPLE_RT;
    // While unsettled, keeps a lifecycle command for settle() to send.
    void lifecycle(bridge::Cmd cmd) SUPPLE_RT;
    // A skipped block's events, for the next block the plug-in processes.
    // Full of distinct parameters, it still takes a later value of one.
    void carry(std::span<const Event> events) SUPPLE_RT;
    void dropCarriedNotes() SUPPLE_RT;
    // Too much carried: keep each parameter's latest value, drop the notes
    // and, if any went, reset the plug-in first, so no note it never hears
    // the end of hangs.
    void overflow() SUPPLE_RT;
    // Drops the carried parameters `events` set again.
    void supersede(std::span<const Event> events) SUPPLE_RT;
    // Whether request `req` was answered: within the live deadline when the
    // calling thread has one, else within the background one (ADR-0013), which
    // fails and kills a bridge that misses it.
    bool answered(std::uint32_t req, bridge::Cmd cmd) SUPPLE_RT;
    // The shared memory is the bridge's until it answers the request a late
    // live block left outstanding: waits for that answer first, then sends
    // the lifecycle commands kept meanwhile. False while one is outstanding.
    bool settle() SUPPLE_RT;
    void late() SUPPLE_RT;
    void unmap();

    std::shared_ptr<BridgeProcess> process_;
    std::uint32_t instanceId_ = 0;
    void* map_ = nullptr;
    bridge::Header* hdr_ = nullptr;
    bridge::SharedSignals events_;  // the arena's two, request and done
    bridge::Layout layout_{0, 0, 0};
    std::uint32_t seq_ = 0;
    std::uint32_t outstanding_ = 0;  // a late live request not yet answered (if pending_)
    bool pending_ = false;           // apart from its number, which wraps through 0
    bool startUnanswered_ = false;
    // Steady ns of a start posted under a live deadline and not answered by
    // it (the outstanding request); 0: none.
    std::int64_t startAskedNs_ = 0;
    std::uint8_t lifecycle_ = 0;  // kept commands, a bit each (remote_audio.cpp)
    std::unique_ptr<Event[]> carried_ = std::make_unique<Event[]>(kMaxCarried);
    std::uint32_t carriedCount_ = 0;
    std::int64_t lateSince_ = 0;            // steady ns of the first of consecutive late calls
    std::int64_t lateFailNs_ = 50'000'000;  // consecutive late calls fail it after this
    bool spun_ = false;                     // the last answer came while spinning, before a wait
    std::uint32_t latency_ = 0, tail_ = 0, activations_ = 0;
    std::optional<std::uint32_t> returned_;  // takeReturn()
    bool reportsTail_ = false;
    // Control servicing publishes this flag while audio checks for idle work.
    std::atomic<bool> needsAudioFlush_{false};
    std::atomic<bool> processRequested_{false};
    std::atomic<std::uint64_t> restsFor_{0};
    std::atomic<bool> classRefused_{false};
    std::atomic<int> callDeadlineMs_{0};  // 0: the process-wide deadline
};

}  // namespace supple::host

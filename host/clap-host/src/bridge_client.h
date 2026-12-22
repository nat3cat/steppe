// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: the host side of a bridged plugin instance (ADR-0013).
#pragma once

#include "bridge_child.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <vector>
#include "supple/base/main_thread_wake.h"

#include "backend.h"
#include "bridge_diagnostics.h"
#include "bridge_protocol.h"
#include "supple/diagnostics/frontend.h"
#include "supple/host/clap_host.h"

namespace supple::host {

class RemoteInstance;

// What is left of a `limitMs` deadline `elapsedNs` after it began, in whole
// milliseconds rounded up, at least 0: a start posted under a live deadline
// and waited for off the callback has only the rest of its lifecycle
// deadline (ADR-0101; review round 126 B1).
int lifecycleLeftMs(int limitMs, std::int64_t elapsedNs) SUPPLE_RT;

// Tests only: called with each bridge's ordinal and how it ended, when the host observes it (null:
// nobody). Process-wide.
void watchBridgeEndsForTests(void (*watch)(std::uint16_t ordinal, const bridge::BridgeEnd& end));

// How long after a bridge was failed as hung by late blocks (ADR-0081) the main thread leaves it
// alive before it kills it, so that a bridge that faulted as it was failed is not cut off while it
// describes its crash. Tests only: a different grace in nanoseconds, or a negative value for the
// default. Process-wide.
void setBridgeKillGraceForTests(std::int64_t nanoseconds);

// Tests only: the next `checks` liveness decisions of a bridge process answer "alive" whatever
// the process says, then the real answer again. There are two kinds: the one a failed socket
// request makes (BridgeProcess::call, to tell a hung bridge from a gone one) and the one
// ~BridgeProcess makes first (to tell a bridge that ended before it from one it ends). Each takes
// an answer whatever the process says, and no other check does (alive() and the waits of the
// command channel ask the process itself), so how many are left depends on the call sequence, not
// on timing. A bridge that is dying of its own fault is alive until its dump is done and a test
// cannot hold a real one there; this is how a test makes the host see one. Zero clears it.
// Process-wide.
void setBridgeLivenessForTests(int checks);
// Tests only: how many of those answers have not been given yet.
int bridgeLivenessLeftForTests();

// How long ~BridgeProcess waits, after the host closed the control socket, for a bridge to end by
// itself before the host ends it (the host's own kill; its status is then read, so a bridge that
// was dying of a fault the whole time still reads as its own end). 2000 ms by default. Tests
// only, and reachable from no command or setting: a different wait in milliseconds, or a
// negative value for the default. The outcome never depends on it: a bridge that outlasts any
// wait is killed, one that ends by itself reads as its end. Process-wide.
void setBridgeExitWaitForTests(std::int64_t milliseconds);

class BridgeProcess {
  public:
    static constexpr int kHung = -2;
    static constexpr int kAbandoned = -4;  // abandon(): its user no longer wants an answer
    static Result<std::shared_ptr<BridgeProcess>> spawn();
    ~BridgeProcess();
    Result<std::vector<std::uint8_t>> call(bridge::Op op, std::uint32_t instance,
                                           const bridge::Writer& w,
                                           bridge::Resource fd = bridge::noResource,
                                           int timeoutMs = 10000);
    bool failed() const { return failed_.load(); }
    std::string failure() const;
    void fail(int why) SUPPLE_RT;
    void reap();  // main thread
    bool alive() const;
    void killBridge();
    // Any thread: fails this bridge as abandoned and kills it. A wait on it
    // off the callback returns within one wait step (10 ms); a control
    // request sees its socket close.
    void abandon();
    int pid() const { return pid_.load(); }
    // This bridge's ordinal in the run, for the crash record: 1, 2, ...; 0 when it has none (a
    // process adopted by a test, or the 65536th of a run).
    std::uint16_t ordinal() const { return ordinal_; }
    // The id of the crash report this bridge's death left: set when the end was observed (reap(),
    // main thread) and was a signal or an exception in a process that keeps crash reports; empty
    // otherwise.
    std::string incident() const;

  private:
    friend struct BridgeTestAccess;
    friend class RemoteInstance;
    static constexpr int kProtocolViolation = -3;
    BridgeProcess() = default;
    Status initializeNotifications();
    // Makes the file the bridge describes its plug-ins and its own crash in, and hands it over
    // (ADR-0083). Without one the bridge works all the same.
    void keepRun();
    void watch();
    void notifySubscribers();
    void subscribe(RemoteInstance& instance, MainThreadWake& wake);
    void unsubscribe(RemoteInstance& instance);
    // Main only: ACK, then snapshot the members that need it (every member for
    // a pending whole-bridge refresh or an unnamed delivery). True when `self`
    // was among them, so its consumer need not pull it again (round 25).
    bool refresh(const RemoteInstance* self);
    MainThreadWake watcherWake_;
    WakeEvent notification_;
    bool notificationsReady_ = false;
    std::thread watcher_;
    std::atomic<bool> watcherQuit_{false}, ackPending_{false};
    std::atomic<std::uint64_t> delivery_{0};
    std::uint64_t servedDelivery_ = 0;
    bool refreshNeeded_ = true;  // every member: a delivery names none
    // Members whose own request changed them: only these are pulled (item D:
    // pulling every member made one FX's edit cost the bridge's size).
    std::vector<RemoteInstance*> refreshOnly_;
    void queueRefresh(RemoteInstance* member) {
        if (std::find(refreshOnly_.begin(), refreshOnly_.end(), member) == refreshOnly_.end())
            refreshOnly_.push_back(member);
    }
    std::vector<RemoteInstance*> members_;  // main only, includes retired instances
    // Ids an ACK may name beyond members_: destroys in flight. Longer lists
    // are unreadable (review round 26: they cost O(count x members) on main).
    static constexpr std::size_t kAckSlack = 16;
    std::mutex subscribersMutex_;
    std::map<MainThreadWake*, std::size_t> subscribers_;
    std::atomic<int> pid_{-1};
    bridge::Control sock_ = bridge::noControl;
    std::unique_ptr<bridge::NativeChild> child_;
    std::mutex requests_;  // control calls from instances on the main thread
    std::atomic<bool> failed_{false};
    std::atomic<int> failSignal_{0};
    std::atomic<std::int64_t> hungAt_{0};  // steady ns when it was failed as kHung
    // The host sets `hostKilled_` before every kill, so that an end it caused is told
    // from one the operating system or the plug-in caused. The end is announced once, from
    // reap() on the main thread, or from the destructor when nobody reaped.
    std::uint16_t ordinal_ = 0;
    std::unique_ptr<diagnostics::BridgeRun> run_;  // null where no crash reports are kept
    std::atomic<bool> hostKilled_{false}, endAnnounced_{false};
    // The id of the crash report a signal or exception end may have caused (written once
    // by announceEnd, then published by the release store of `incidentReady_`).
    std::array<char, 32> incident_{};
    std::atomic<bool> incidentReady_{false};
    void announceEnd(int why, bool hostEnded) noexcept;
};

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

    void subscribe(MainThreadWake& wake) override;
    // Takes in what the bridge has told of this plug-in; asks it only without a subscription.
    bool service() override;
    // The bridge restarts the plug-in itself. restartPending() is as of the last service().
    bool takeRestart() override { return false; }
    Instance::Notifications takeNotifications() override { return std::exchange(notes_, {}); }
    Instance::IdleOutputs takeIdleOutputs() override;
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
    // While a late request is outstanding (ADR-0081 §4) these are kept, in
    // this order and once each, and sent before the next block: stop, reset,
    // flush. A reset drops the notes carried from skipped blocks.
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
    void readLatency();
    void pullSnapshot();
    bool pullService();
    Instance::IdleOutputs pullIdleOutputs();
    Instance::EditorRequests pullEditorRequests();
    MainThreadWake* wake_ = nullptr;  // protected by process subscribersMutex_
    Instance::Notifications pendingNotes_;
    Instance::IdleOutputs pendingIdle_;
    Instance::EditorRequests pendingEditor_;
    Instance::Notifications notes_;  // taken in by service(), not yet read
    bool pendingWork_ = false, editorOpen_ = false;
    bool semantic_ = false, hasEditor_ = false;
    Result<std::vector<std::uint8_t>> call(bridge::Op op, const bridge::Writer& w = {},
                                           bridge::Resource fd = bridge::noResource,
                                           int timeoutMs = 10000);
    // Requests whose reply is one value.
    Result<double> number(bridge::Op op, const bridge::Writer& w);
    Result<std::string> text(bridge::Op op, const bridge::Writer& w = {});
    Status run(bridge::Op op, const bridge::Writer& w);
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
    // calling thread has one (ADR-0081), else within the background one
    // (ADR-0013), which fails and kills a bridge that misses it.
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
    // it (the outstanding request, ADR-0101); 0: none.
    std::int64_t startAskedNs_ = 0;
    std::uint8_t lifecycle_ = 0;  // kept commands, a bit each (bridge_client.cpp)
    std::unique_ptr<Event[]> carried_ = std::make_unique<Event[]>(kMaxCarried);
    std::uint32_t carriedCount_ = 0;
    std::int64_t lateSince_ = 0;            // steady ns of the first of consecutive late calls
    std::int64_t lateFailNs_ = 50'000'000;  // consecutive late calls fail it after this
    bool spun_ = false;                     // the last answer came while spinning, before a wait
    std::uint32_t latency_ = 0, tail_ = 0;
    bool reportsTail_ = false;
    // Control servicing publishes this flag while audio checks for idle work.
    std::atomic<bool> needsAudioFlush_{false};
    std::atomic<bool> processRequested_{false};
    std::atomic<bool> classRefused_{false};
    std::atomic<int> callDeadlineMs_{0};  // 0: the process-wide deadline
};

std::filesystem::path bridgeExecutable();
std::filesystem::path findBridgeExecutable(std::string_view name);

}  // namespace supple::host

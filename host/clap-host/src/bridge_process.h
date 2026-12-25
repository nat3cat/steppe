// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: a bridge process (ADR-0013) as the host holds it: its control socket, its
// notifications, and how it ended.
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

#include "bridge_diagnostics.h"
#include "bridge_messages.h"
#include "bridge_transport.h"
#include "supple/diagnostics/frontend.h"
#include "supple/host/instance.h"

namespace supple::host {

class RemoteInstance;

// Tests only: called with each bridge's ordinal and how it ended, when the host observes it (null:
// nobody). Process-wide.
void watchBridgeEndsForTests(void (*watch)(std::uint16_t ordinal, const bridge::BridgeEnd& end));

// How long after a bridge was failed as hung by late blocks the main thread leaves it alive before
// it kills it, so that a bridge that faulted as it was failed is not cut off while it describes
// its crash. Tests only: a different grace in nanoseconds, or a negative value for the default.
// Process-wide.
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
    static constexpr int kProtocolViolation = -3;  // an answer that no bridge gives
    static constexpr int kAbandoned = -4;          // abandon(): its user no longer wants an answer
    static Result<std::shared_ptr<BridgeProcess>> spawn();
    ~BridgeProcess();
    // How long the bridge has to answer a request. One that has not by then is taken for hung
    // and killed, with every plug-in in it, so this is long: a loaded machine is slow too.
    static constexpr int kRequestMs = 10000;
    // Asks instance `to` (0: the bridge itself) and waits for the answer. `sent` stays the
    // caller's. An answer that is not what the request calls for fails the bridge.
    template <class M>
    Result<typename M::Reply> ask(M message, std::uint32_t to = 0,
                                  bridge::Resource sent = bridge::noResource,
                                  int timeoutMs = kRequestMs) {
        auto reply = exchange(M::kOp, to, bridge::encode(std::move(message)), sent, timeoutMs);
        if (!reply) return std::move(reply).error();
        if (auto value = bridge::decode<typename M::Reply>(*reply)) return std::move(*value);
        return malformedReply();
    }
    // What ask() sends, and its answer, as bytes: tests send requests no message can be.
    Result<bridge::Bytes> exchange(bridge::Op op, std::uint32_t to, const bridge::Bytes& request,
                                   bridge::Resource sent = bridge::noResource,
                                   int timeoutMs = kRequestMs);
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
    BridgeProcess() = default;
    Error malformedReply();
    Status initializeNotifications();
    // Makes the file the bridge describes its plug-ins and its own crash in, and hands it
    // over. Without one the bridge works all the same.
    void keepRun();
    void watch();
    void notifySubscribers();
    void subscribe(RemoteInstance& instance, MainThreadWake& wake);
    void unsubscribe(RemoteInstance& instance);
    // Main only: ACK, then snapshot the members that need it (every member for a pending
    // whole-bridge refresh or an unnamed delivery). True when `self` was among them, so that its
    // consumer need not pull it again.
    bool refresh(const RemoteInstance* self);
    MainThreadWake watcherWake_;
    WakeEvent notification_;
    bool notificationsReady_ = false;
    std::thread watcher_;
    std::atomic<bool> watcherQuit_{false}, ackPending_{false};
    std::atomic<std::uint64_t> delivery_{0};
    std::uint64_t servedDelivery_ = 0;
    bool refreshNeeded_ = true;  // every member: a delivery names none
    // Members whose own request changed them: only these are pulled, so that one FX's edit does
    // not cost the bridge's size.
    std::vector<RemoteInstance*> refreshOnly_;
    void queueRefresh(RemoteInstance* member) {
        if (std::find(refreshOnly_.begin(), refreshOnly_.end(), member) == refreshOnly_.end())
            refreshOnly_.push_back(member);
    }
    std::vector<RemoteInstance*> members_;  // main only, includes retired instances
    // Ids an ACK may name beyond members_: destroys in flight. A longer list breaks the protocol:
    // it would cost count x members comparisons on the main thread.
    static constexpr std::size_t kAckSlack = 16;
    std::mutex subscribersMutex_;
    std::map<MainThreadWake*, std::size_t> subscribers_;
    std::atomic<int> pid_{-1};
    bridge::Control sock_ = bridge::noControl;
    std::unique_ptr<bridge::NativeChild> child_;
    std::mutex requests_;  // control calls from instances on the main thread
    std::size_t maxMessage_ = bridge::kMaxMessage;  // of a request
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

std::filesystem::path findBridgeExecutable(std::string_view name);

}  // namespace supple::host

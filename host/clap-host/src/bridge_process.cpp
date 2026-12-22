// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The bridged backing of host::Instance (ADR-0013): the plugin lives in a
// bridge process; main-thread calls are control-plane requests, audio-thread
// calls are commands in shared memory with a futex wake-up and a deadline.
#include "bridge_process.h"
#include "bridge_diagnostics.h"
#include "platform.h"
#include "supple/diagctx/record.h"
#include "supple/diagnostics/frontend.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <limits>
#include <mutex>
#include <system_error>
#include <utility>

#include "remote_instance.h"
#include "supple/base/rt.h"
#include "supple/base/sleep.h"

namespace supple::host {

using namespace bridge;

namespace {
std::atomic<std::uint64_t> gRequests{0};  // bridgeRequests()

std::mutex gBridgeMutex;
std::filesystem::path gBridgeExecutable;

std::atomic<void (*)(std::uint16_t, const BridgeEnd&)> gEndWatch{nullptr};  // tests only

}  // namespace

namespace {
// The time a bridge that faulted as it was failed has to describe its crash.
constexpr std::int64_t kKillGraceNs = 2'000'000'000;
std::atomic<std::int64_t> gKillGraceNs{-1};
std::int64_t killGraceNs() {
    const std::int64_t set = gKillGraceNs.load(std::memory_order_relaxed);
    return set >= 0 ? set : kKillGraceNs;
}
}  // namespace
void watchBridgeEndsForTests(void (*watch)(std::uint16_t, const BridgeEnd&)) {
    gEndWatch.store(watch, std::memory_order_release);
}
void setBridgeKillGraceForTests(std::int64_t nanoseconds) {
    gKillGraceNs.store(nanoseconds, std::memory_order_relaxed);
}
namespace {
std::atomic<int> gForcedAlive{0};
// One of the forced "alive" answers, if any is left (setBridgeLivenessForTests).
bool forcedAlive() noexcept {
    int left = gForcedAlive.load(std::memory_order_relaxed);
    while (left > 0 &&
           !gForcedAlive.compare_exchange_weak(left, left - 1, std::memory_order_relaxed)) {
    }
    return left > 0;
}

std::atomic<std::int64_t> gExitWaitMs{-1};
std::int64_t exitWaitMs() {
    const std::int64_t set = gExitWaitMs.load(std::memory_order_relaxed);
    return set >= 0 ? set : 2000;
}
// The wait for a bridge the host has killed: a kill ends a process at once (an uninterruptible
// kernel wait aside), so this is a bound on a stuck system call, not a decision.
constexpr std::int64_t kKilledExitWaitMs = 5000;
}  // namespace
void setBridgeExitWaitForTests(std::int64_t milliseconds) {
    gExitWaitMs.store(milliseconds, std::memory_order_relaxed);
}

void setBridgeLivenessForTests(int checks) {
    gForcedAlive.store(checks, std::memory_order_relaxed);
}
int bridgeLivenessLeftForTests() { return gForcedAlive.load(std::memory_order_relaxed); }

void setBridgeExecutable(std::filesystem::path path) {
    std::lock_guard lock(gBridgeMutex);
    gBridgeExecutable = std::move(path);
}

std::filesystem::path findBridgeExecutable(std::string_view name) {
    std::error_code ec;
    const std::filesystem::path self = ownExecutable();
    if (self.empty()) return {};
    const std::filesystem::path dir = self.parent_path();
    auto file = platform::pathFromText(name);
#if defined(_WIN32)
    file += ".exe";
#endif
    // Installed: beside it. Build tree: host/engine/tools -> host/clap-host,
    // daw/gui -> host/clap-host.
    for (const std::filesystem::path& candidate :
         {dir / file, dir.parent_path() / "clap-host" / file,
          dir.parent_path().parent_path() / "host" / "clap-host" / file})
        if (std::filesystem::exists(candidate, ec)) return candidate;
#if defined(__APPLE__)
    // CMake's GUI executable is nested inside daw/gui/<slug>.app/Contents/MacOS.
    const auto build = dir.parent_path().parent_path().parent_path().parent_path().parent_path();
    const auto candidate = build / "host" / "clap-host" / file;
    if (std::filesystem::is_regular_file(build / "CMakeCache.txt", ec) &&
        std::filesystem::is_regular_file(candidate, ec))
        return candidate;
#endif
    return {};
}

bool locateBridgeExecutable(std::string_view name) {
    const std::filesystem::path found = findBridgeExecutable(name);
    if (found.empty()) return false;
    setBridgeExecutable(found);
    return true;
}

std::filesystem::path bridgeExecutable() {
    std::lock_guard lock(gBridgeMutex);
    return gBridgeExecutable;
}

// --- lifetime -------------------------------------------------------------------------

Result<std::shared_ptr<BridgeProcess>> BridgeProcess::spawn() {
    const std::filesystem::path exe = bridgeExecutable();
    if (exe.empty())
        return Error("host.bridge", "no plugin bridge is configured", {},
                     "setBridgeExecutable() at startup, or use in-process isolation");
    Resource sv[2];
    if (!controlPair(sv)) return Error("host.bridge", "socketpair failed");
    std::shared_ptr<BridgeProcess> self(new BridgeProcess());
    auto child = NativeChild::launch(exe, sv[1]);
    closeResource(sv[1]);
    if (!child) {
        closeResource(sv[0]);
        Error error("host.bridge", "could not start plugin bridge: " + child.error().message,
                    platform::pathText(exe), "check the bridge executable and process resources");
        error.details.push_back(child.error());
        return error;
    }
    self->child_ = std::move(*child);
    self->pid_ = self->child_->pid();
    self->ordinal_ = bridgeOrdinals().take();
#if defined(_WIN32)
    self->sock_ = new NativeControl(reinterpret_cast<HANDLE>(sv[0]));
#else
    self->sock_ = sv[0];
#endif
    if (auto status = self->initializeNotifications(); !status) return status.error();
    self->keepRun();
    return self;
}

void BridgeProcess::keepRun() {
    if (failed()) return;
    auto run = diagnostics::BridgeRun::start();
    if (!run) return;
    Writer w;
    w.u32(diagctx::kRunVersion);
    if (call(Op::KeepRun, 0, w, static_cast<Resource>(run->file()))) run_ = std::move(run);
}

Status BridgeProcess::initializeNotifications() {
    if (notificationsReady_) return okStatus();
    if (!watcherWake_.waitable().valid() || !notification_.waitable().valid())
        return Error("host.bridge", "could not create bridge notification wake", "/notification",
                     "free event resources or use in-process isolation");
    Writer w;
    w.u32(kVersion);
    auto subscribed = call(Op::SubscribeNotifications, 0, w, notificationTarget(notification_));
    if (!subscribed) {
        Error error = std::move(subscribed).error();
        if (error.code == "bridge.subscription" &&
            error.message == "invalid notification subscription") {
            // A bridge older than protocol 25 does not name the versions.
            error.message = "invalid notification subscription (host protocol " +
                            std::to_string(kVersion) + ")";
            error.hint = "use matching host and bridge builds";
        }
        return error;
    }
    notificationsReady_ = true;
    try {
        watcher_ = std::thread([this] { watch(); });
    } catch (const std::system_error& error) {
        fail(-1);
        killBridge();
        notificationsReady_ = false;
        return Error("host.bridge",
                     "could not start bridge notification watcher: " + std::string(error.what()),
                     "/notification", "free thread resources or use in-process isolation");
    }
    return okStatus();
}

void BridgeProcess::notifySubscribers() {
    // Hold lifetime protection through notify; never call service inline.
    std::lock_guard lock(subscribersMutex_);
    for (const auto& [wake, count] : subscribers_) {
        (void)count;
        wake->notify();
    }
}

void BridgeProcess::subscribe(RemoteInstance& instance, MainThreadWake& wake) {
    std::lock_guard lock(subscribersMutex_);
    if (instance.wake_ == &wake) return;
    if (instance.wake_ && --subscribers_[instance.wake_] == 0) subscribers_.erase(instance.wake_);
    instance.wake_ = &wake;
    ++subscribers_[&wake];
    queueRefresh(&instance);  // its own snapshot: the others' are unaffected
    wake.notify();            // retained pre-subscription work and already-failed processes
}

void BridgeProcess::unsubscribe(RemoteInstance& instance) {
    std::lock_guard lock(subscribersMutex_);
    if (instance.wake_ && --subscribers_[instance.wake_] == 0) subscribers_.erase(instance.wake_);
    instance.wake_ = nullptr;
}

void BridgeProcess::watch() {
    nameThread("bridge-parent");
    bool watchingDeath = true, failureAnnounced = false, graceAnnounced = false;
    for (;;) {
        Waitable death;
        if (child_) death = child_->waitable();
        WaitItem descriptors[] = {
            {notification_.waitable(), kWaitRead, 0},
            {watcherWake_.waitable(), kWaitRead, 0},
            {watchingDeath ? death : Waitable{}, kWaitRead, 0},
#if defined(_WIN32)
            {Waitable{}, 0, 0}};  // process HANDLE reports death; no pipe reads here
#else
            {watchingDeath ? Waitable(sock_) : Waitable{}, 0, 0}};
#endif
        // A bridge failed as hung is killed by the main thread's next reap() once its grace is
        // over, but the failure was announced at the start of the grace and the main thread
        // looks again only when told: this thread tells it when the grace ends, so a hung
        // bridge dies in a bounded time with nobody asking (an engine that is only ticking).
        int timeoutMs = -1;
        if (!graceAnnounced && failed() && failSignal_.load(std::memory_order_acquire) == kHung) {
            const std::int64_t left =
                killGraceNs() - (steadyNanoseconds() - hungAt_.load(std::memory_order_acquire));
            timeoutMs = left <= 0 ? 0 : static_cast<int>((left + 999'999) / 1'000'000);
        }
        const int ready = waitFor(descriptors, timeoutMs);
        if (ready == 0 && timeoutMs >= 0) {
            graceAnnounced = true;
            delivery_.fetch_add(1, std::memory_order_release);
            notifySubscribers();
            continue;
        }
        if (ready < 0 && errno == EINTR) continue;
        if (ready < 0) {
            fail(-1);
            delivery_.fetch_add(1, std::memory_order_release);
            notifySubscribers();
            return;
        }
        bool changed = false;
        if (descriptors[1].ready) {
            (void)watcherWake_.drain();
            changed = failed() && !failureAnnounced;
        }
        if (watcherQuit_.load(std::memory_order_acquire)) return;
        if (descriptors[0].ready & kWaitRead) {
            if (notification_.drain()) {
                ackPending_.store(true, std::memory_order_release);
                changed = true;
            }
        }
        if (descriptors[2].ready || descriptors[3].ready) {
            fail(-1);
            watchingDeath = false;  // pidfd and HUP stay level-ready
            changed = true;
        }
        if (changed) {
            failureAnnounced |= failed();
            delivery_.fetch_add(1, std::memory_order_release);
            notifySubscribers();
        }
    }
}

bool BridgeProcess::refresh(const RemoteInstance* self) {
    const auto delivery = delivery_.load(std::memory_order_acquire);
    const bool delivered = delivery != servedDelivery_;
    if (!refreshNeeded_ && !delivered && refreshOnly_.empty()) return false;
    auto only = std::exchange(refreshOnly_, {});
    bool all = std::exchange(refreshNeeded_, false);
    if (delivered) {
        servedDelivery_ = delivery;  // a delivery during pulls needs another pass
        // The ACK names the instances with new captures: only those are
        // pulled. A delivery with no ACK (a failure or death) names none.
        bool named = false;
        if (ackPending_.exchange(false, std::memory_order_acq_rel) && !failed()) {
            if (auto reply = call(Op::AckNotifications, 0, Writer{})) {
                Reader r(reply->data(), reply->size());
                const std::uint32_t count = r.u32();
                // The bridge names each of its instances at most once; a
                // longer list is unreadable, and refreshes every member.
                if (count <= members_.size() + kAckSlack) {
                    for (std::uint32_t i = 0; i < count && r.ok(); ++i) {
                        const std::uint32_t id = r.u32();
                        for (auto* member : members_)
                            if (member->instanceId_ == id &&
                                std::find(only.begin(), only.end(), member) == only.end())
                                only.push_back(member);
                    }
                    named = r.done();
                }
            }
        }
        all = all || !named;
    }
    if (all) {
        for (auto* member : members_) member->pullSnapshot();
        return true;
    }
    for (auto* member : only) member->pullSnapshot();  // queued, then named, each once
    return std::find(only.begin(), only.end(), self) != only.end();
}

std::uint64_t bridgeRequests() { return gRequests.load(std::memory_order_relaxed); }

Result<std::shared_ptr<BridgeProcess>> createBridgeProcess() { return BridgeProcess::spawn(); }
bool bridgeProcessFailed(const std::shared_ptr<BridgeProcess>& process) {
    return process && (process->failed() || !process->alive());
}

BridgeProcess::~BridgeProcess() {
    // A bridge that ended before this and was never reaped ended by itself; one that is still
    // there is ended by the host closing its socket, below.
    const bool diedFirst = child_ && !forcedAlive() && !child_->alive();
    const int diedWith = diedFirst ? child_->exitStatus() : 0;
    watcherQuit_.store(true, std::memory_order_release);
    watcherWake_.notify();
    if (watcher_.joinable()) watcher_.join();
    closeControl(sock_);
    if (child_) {
        const auto awaitExit = [&](std::int64_t milliseconds) {
            if (child_->waitable().valid()) {
                WaitItem exited{child_->waitable()};
                (void)waitFor(std::span(&exited, 1), static_cast<int>(milliseconds));
            } else {
                const auto deadline =
                    std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
                while (child_->alive() && std::chrono::steady_clock::now() < deadline)
                    (void)waitFor({}, 10);
            }
        };
        awaitExit(exitWaitMs());
        // Still there: the host ends it, and reads how it ended. A bridge whose core or dump is
        // still being written is alive until that is done, however long it takes; it does not get
        // to be read as the host's end because the wait above ran out. The kill cuts the dump
        // short and leaves the fault's status, which classifyBridgeEnd tells from the kill's
        // own (below). A bridge that is merely stuck ends with the kill's status: the host's.
        if (child_->alive()) {
            killBridge();
            awaitExit(kKilledExitWaitMs);
        }
    }
    // A bridge that was still there when the host let go may be dying of its own fault at that
    // moment (a crash whose core or dump is still being written is alive until it is done): if it
    // ended by a signal or an exception, that is its own death, not the host's end. Also when the
    // host had killed it already (a request that found its socket closed and the process not yet
    // gone does that): a kill cannot change the status of a process that is dying of a fault, and
    // classifyBridgeEnd tells the host's own kill, whose status is the kill's, from that.
    int endedWith = diedWith;
    bool hostEnded = !diedFirst;
    if (!diedFirst && child_ && !child_->alive()) {
        const int after = child_->exitStatus();
        const auto how = classifyBridgeEnd(after, false).how;
        if (how == diagctx::BridgeHow::Signal || how == diagctx::BridgeHow::Exception) {
            endedWith = after;
            hostEnded = false;
        }
    }
    announceEnd(endedWith, hostEnded);
    child_.reset();
}

void BridgeProcess::killBridge() {
    // Before the kill, so that whoever sees the end also sees that the host caused it.
    hostKilled_.store(true, std::memory_order_release);
    // The helper retains the leader's identity until final tree cleanup.
    if (child_) child_->kill();
}

void BridgeProcess::announceEnd(int why, bool hostEnded) noexcept {
    if (endAnnounced_.exchange(true)) return;
    const BridgeEnd end =
        classifyBridgeEnd(why, hostEnded || hostKilled_.load(std::memory_order_acquire));
    const std::string incident = run_ ? run_->ended(end.how, end.status) : std::string();
    run_.reset();
    if (const auto watch = gEndWatch.load(std::memory_order_acquire)) watch(ordinal_, end);
    if (incident.size() == incident_.size()) {
        std::copy(incident.begin(), incident.end(), incident_.begin());
        incidentReady_.store(true, std::memory_order_release);
    }
}

std::string BridgeProcess::incident() const {
    if (!incidentReady_.load(std::memory_order_acquire)) return {};
    return std::string(incident_.data(), incident_.size());
}

void BridgeProcess::abandon() {
    // Failed first, so a wait that wakes sees why before it sees the death.
    fail(kAbandoned);
    killBridge();
}

// Main thread: observes exit without reaping the helper-owned leader.
void BridgeProcess::reap() {
    if (pid_ <= 0) return;
    // A live block may fail a hung bridge but never kills it (ADR-0081). The kill waits out the
    // grace after the failure, so that a bridge that faulted as it was failed (50 ms of late
    // blocks is far shorter than any other deadline) finishes its record first; a hung one is not
    // kept for it longer than that. Not a wait: a later reap() kills.
    if (failed_.load() && failSignal_.load() == kHung && child_ && child_->alive()) {
        const std::int64_t failedAt = hungAt_.load(std::memory_order_acquire);
        if (failedAt != 0 && steadyNanoseconds() - failedAt < killGraceNs()) return;
        killBridge();
    }
    if (!child_ || child_->alive()) return;
    const int why = child_->exitStatus();
    pid_ = -1;
    announceEnd(why, false);  // the only place a bridge's end is observed
    fail(why);
    if (failSignal_.load() == -1) failSignal_.store(why);
}

bool BridgeProcess::alive() const {
    if (pid_ <= 0) return false;
    return child_ && child_->alive();
}

void BridgeProcess::fail(int why) SUPPLE_RT {
    if (!failed_.exchange(true)) {
        if (why == kHung) hungAt_.store(steadyNanoseconds(), std::memory_order_release);
        failSignal_.store(why, std::memory_order_release);
        watcherWake_.notify();
    }
}

std::string BridgeProcess::failure() const {
    if (!failed()) return {};
    const int s = failSignal_.load();
    if (s == kProtocolViolation) return "the plugin bridge violated the output-event protocol";
    if (s == kHung) return "the plugin stopped responding and its bridge was killed";
    if (s == kAbandoned) return "the host abandoned the plugin's bridge and killed it";
#if defined(_WIN32)
    if (s != 0 && s != -1)
        return "the plugin bridge exited (Windows status " +
               std::to_string(static_cast<std::uint32_t>(s)) + ")";
#else
    if (s > 0) return std::string("the plugin bridge died (") + ::strsignal(s) + ")";
#endif
    return "the plugin bridge exited";
}

// --- control plane --------------------------------------------------------------------

Result<std::vector<std::uint8_t>> BridgeProcess::call(Op op, std::uint32_t instance,
                                                      const Writer& w, Resource fd, int timeoutMs) {
    std::lock_guard lock(requests_);
    gRequests.fetch_add(1, std::memory_order_relaxed);
    if (failed()) {
        reap();
        return Error("host.bridge_failed", failure(), {}, "fx.restart re-creates it");
    }
    const auto deadline = deadlineAfter(timeoutMs);
    std::uint32_t status = 0;
    std::vector<std::uint8_t> reply;
    std::uint32_t returnedId = 0;
    Resource replyFd = noResource;
#if defined(_WIN32)
    if (fd != noResource) {
        fd = child_ ? child_->duplicate(fd) : noResource;
        if (fd == noResource)
            return Error("bridge.transfer", "could not transfer bridge resource", "/handle",
                         "check process/handle resources");
    }
#endif
    if (!sendFrame(sock_, static_cast<std::uint32_t>(op), instance, w.bytes, fd, deadline) ||
        !recvFrameUntil(sock_, status, returnedId, reply, &replyFd, deadline)) {
#if defined(_WIN32)
        if (sock_->rejectedResource()) {
            fail(kProtocolViolation);
            killBridge();
            return Error("bridge.malformed", "unexpected handle in bridge reply", "/handle",
                         "use matching host and bridge builds");
        }
#endif
        // Gone, or not answering: either way the instance is lost. The test seam is asked here and
        // in ~BridgeProcess only, and always (not only when the process is really gone), so the
        // number of answers left does not depend on how often other waits looked: a command's
        // wait asks alive() on every 10 ms timeout, and a slow machine makes that count vary.
        const bool forcedStill = forcedAlive();
        if (forcedStill || alive()) {
            fail(kHung);
            killBridge();
        } else {
            fail(-1);
            for (int i = 0; i < 100 && pid_ > 0; ++i) {
                reap();
                if (pid_ > 0) supple::sleepFor(std::chrono::milliseconds(1));
            }
        }
        return Error("host.bridge_failed", failure(), {}, "fx.restart re-creates it");
    }
    if (replyFd >= 0) {
        closeResource(replyFd);
        killBridge();
        fail(kProtocolViolation);
        return Error("bridge.malformed", "unexpected descriptor in bridge reply", "/fd",
                     "use matching host and bridge builds");
    }
    Reader r(reply.data(), reply.size());
    if (returnedId == instance && status == static_cast<std::uint32_t>(Reply::Error)) {
        auto error = r.error();
        if (r.done()) return error;
    } else if (returnedId == instance && status == static_cast<std::uint32_t>(Reply::Ok) &&
               validReply(op, r)) {
        return reply;
    }
    killBridge();
    fail(-1);
    return Error("bridge.malformed", "malformed reply from the plugin bridge", {},
                 "fx.restart re-creates it");
}

}  // namespace supple::host

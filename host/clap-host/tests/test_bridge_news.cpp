// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What a plug-in reports by itself reaches the main thread, which sleeps until then.
#include <doctest/doctest.h>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "../src/bridge_notifications.h"
#include "../src/bridge_transport.h"
#include "../src/main_thread_wake.h"
#include "../src/remote_instance.h"
#include "host_fixture.h"
#include "scripted_bridge.h"
#include "supple/host/bridge.h"
#include "supple/host/bridge_live.h"
#include "supple/host/instance.h"
#include "supple/test/result.h"

extern char** environ;

using namespace supple;
using namespace supple::host;

TEST_CASE("bridged process requests and ordered clears survive service and rescan") {
    auto made = create(find("com.suppleaudio.test.edge"), true);
    auto& instance = *made;
    CHECK_FALSE(instance.processRequested());
    REQUIRE(instance.loadState(std::array<std::uint8_t, 4>{20, 0, 0, 0}));
    instance.serviceMainThread();
    CHECK(instance.processRequested());
    CHECK(instance.takeProcessRequest());
    instance.serviceMainThread();
    CHECK_FALSE(instance.takeProcessRequest());
    auto notes = instance.takeNotifications();
    REQUIRE(notes.paramsClear.size() == 2);
    CHECK(notes.paramsClear[0].id == 7);
    CHECK(notes.paramsClear[0].flags == CLAP_PARAM_CLEAR_AUTOMATIONS);
    CHECK(notes.paramsClear[1].id == 8);
    CHECK(notes.paramsClear[1].flags == CLAP_PARAM_CLEAR_MODULATIONS);
    REQUIRE(instance.loadState(std::array<std::uint8_t, 4>{20, 0, 0, 0}));
    instance.serviceMainThread();  // leave earlier clears pending in the proxy
    REQUIRE(instance.loadState(std::array<std::uint8_t, 4>{21, 0, 0, 0}));
    instance.serviceMainThread();
    notes = instance.takeNotifications();
    CHECK(notes.paramsRescan);
    CHECK(notes.paramsRescanFlags == CLAP_PARAM_RESCAN_ALL);
    REQUIRE(notes.paramsClear.size() == 1);
    CHECK(notes.paramsClear[0].id == 8);
    CHECK(notes.paramsClear[0].flags == CLAP_PARAM_CLEAR_ALL);
    CHECK(instance.takeNotifications().paramsClear.empty());
}

namespace {
void rtMainRequests(const clap_host_t* host, const clap_host_params_t* params,
                    const clap_host_tail_t* tail, const clap_host_gui_t* gui) SUPPLE_RT {
    host->request_callback(host);
    host->request_restart(host);
    host->request_process(host);
    params->request_flush(host);
    tail->changed(host);
    gui->request_resize(host, 500, 300);
    gui->request_show(host);
    gui->request_hide(host);
}

void drainWake(MainThreadWake& wake) {
    pollfd fd{wake.fd(), POLLIN, 0};
    int result;
    do {
        result = ::poll(&fd, 1, -1);
    } while (result < 0 && errno == EINTR);
    REQUIRE(result == 1);
    REQUIRE(wake.drain());
}
}  // namespace

TEST_CASE("CLAP main-thread requests publish before waking and deferred restart wakes at stop") {
    MainThreadWake wake;
    REQUIRE(wake.fd() >= 0);
    auto made = create(find("com.suppleaudio.test.edge"));
    auto& instance = *made;
    instance.setMainThreadWake(wake);
    drainWake(wake);
    activateAndStart(instance);
    const auto* plugin = instance.raw();
    const auto* host =
        static_cast<const clap_host_t*>(plugin->get_extension(plugin, "supple.test.edge-host"));
    REQUIRE(host);
    const auto* params =
        static_cast<const clap_host_params_t*>(host->get_extension(host, CLAP_EXT_PARAMS));
    const auto* tail =
        static_cast<const clap_host_tail_t*>(host->get_extension(host, CLAP_EXT_TAIL));
    const auto* gui = static_cast<const clap_host_gui_t*>(host->get_extension(host, CLAP_EXT_GUI));
    rtMainRequests(host, params, tail, gui);
    drainWake(wake);
    CHECK(instance.serviceMainThread());  // callback delivered without an editor
    CHECK_FALSE(instance.serviceMainThread());
    CHECK(instance.restartPending());
    CHECK(instance.needsAudioFlush());
    CHECK(instance.takeProcessRequest());
    CHECK(instance.takeNotifications().tailChanged);
    const auto requests = instance.takeEditorRequests();
    CHECK(requests.resize);
    CHECK(requests.width == 500);
    CHECK(requests.height == 300);
    CHECK(requests.show);
    CHECK(requests.hide);
    instance.stopProcessing();
    drainWake(wake);  // no timer or host control call is needed to rearm restart
    CHECK(instance.serviceMainThread());
    CHECK_FALSE(instance.restartPending());
    instance.deactivate();
    // Main-only notifications still wake, and their flags remain for Service.
    const auto* state =
        static_cast<const clap_host_state_t*>(host->get_extension(host, CLAP_EXT_STATE));
    const auto* latency =
        static_cast<const clap_host_latency_t*>(host->get_extension(host, CLAP_EXT_LATENCY));
    state->mark_dirty(host);
    latency->changed(host);
    params->rescan(host, CLAP_PARAM_RESCAN_VALUES);
    drainWake(wake);
    const auto notes = instance.takeNotifications();
    CHECK(notes.stateDirty);
    CHECK(notes.latencyChanged);
    CHECK(notes.paramsRescan);
}

TEST_CASE("bridge services audio callbacks and closed-editor timers without a Service request") {
    const auto info = find("com.suppleaudio.test.edge");
    // The product's failure deadline (ADR-0013: 7 s for a lifecycle command)
    // fails a bridge that a loaded machine stalls. This test is about
    // servicing, not that deadline: it waits as long as any healthy bridge
    // needs (as the engine tests do, bridge_patience.cpp).
    struct Patience {
        int previous = bridgeDeadlineMs();
        Patience() { setBridgeDeadlineMs(60'000); }
        ~Patience() { setBridgeDeadlineMs(previous); }
    } patience;
    for (std::uint8_t mode : {42, 43}) {
        int sockets[2], receipts[2];
        REQUIRE(::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
        struct Close {
            int socket, child, read = -1, write = -1;
            ~Close() {
                for (int fd : {socket, child, read, write})
                    if (fd >= 0) ::close(fd);
            }
        } close{sockets[0], sockets[1]};
        REQUIRE(::pipe2(receipts, O_CLOEXEC) == 0);
        close.read = receipts[0];
        close.write = receipts[1];
        posix_spawn_file_actions_t actions;
        REQUIRE(posix_spawn_file_actions_init(&actions) == 0);
        struct Destroy {
            posix_spawn_file_actions_t* actions;
            ~Destroy() { posix_spawn_file_actions_destroy(actions); }
        } destroy{&actions};
        constexpr int receiptFd = 198;
        REQUIRE(posix_spawn_file_actions_adddup2(&actions, sockets[1], bridge::kControlFd) == 0);
        REQUIRE(posix_spawn_file_actions_adddup2(&actions, receipts[1], receiptFd) == 0);
        std::string executable = BRIDGE_PATH;
        char* argv[] = {executable.data(), nullptr};
        pid_t pid;
        REQUIRE(::posix_spawn(&pid, executable.c_str(), &actions, nullptr, argv, environ) == 0);
        ScriptedChild child{pid};
        // Adopted with no child, alive() was always false: any call the
        // bridge answered after one 10 ms wait counted as a dead bridge, so
        // a loaded machine failed startProcessing (tsan, load 28).
        auto process = BridgeTestAccess::adopt(sockets[0], BridgeTestAccess::watch(pid));
        close.socket = -1;
        ::close(close.child);
        close.child = -1;
        ::close(close.write);
        close.write = -1;
        auto made = create(info, true, process);
        auto& instance = *made;
        REQUIRE(instance.loadState(std::array<std::uint8_t, 4>{mode, receiptFd, 0, 0}));
        CHECK_FALSE(instance.editorOpen());
        if (mode == 42) {
            activateAndStart(instance);
            Buffers buffer(64);
            REQUIRE(instance.process(buffer.block(64)));
        }
        // Only the child's main-thread callback/timer can write this receipt.
        // No socket request or elapsed-time assertion helps service that work.
        char receipt = 0;
        ssize_t read;
        do {
            read = ::read(close.read, &receipt, 1);
        } while (read < 0 && errno == EINTR);
        REQUIRE(read == 1);
        CHECK(receipt == (mode == 42 ? 'm' : 't'));
        if (mode == 42) instance.stopProcessing();
    }
}

TEST_CASE("VST3 restart notifications wake main and rearm after processing stops") {
    MainThreadWake wake;
    REQUIRE(wake.fd() >= 0);
    auto made = create(findVst3("Test VST3 Latency"));
    auto& instance = *made;
    instance.setMainThreadWake(wake);
    drainWake(wake);
    activateAndStart(instance);
    REQUIRE(instance.setParam(1, 1));
    drainWake(wake);
    CHECK(instance.serviceMainThread());
    CHECK(instance.restartPending());
    CHECK(instance.takeNotifications().latencyChanged);
    instance.stopProcessing();
    drainWake(wake);
    CHECK(instance.serviceMainThread());
    CHECK_FALSE(instance.restartPending());
    CHECK(instance.latency() == 64);
    instance.deactivate();
}

TEST_CASE("local timer and descriptor subscription changes wake the main loop without an editor") {
    MainThreadWake wake;
    auto made = create(find("com.suppleaudio.test.edge"));
    auto& instance = *made;
    instance.setMainThreadWake(wake);
    drainWake(wake);
    const auto* plugin = instance.raw();
    const auto* host =
        static_cast<const clap_host_t*>(plugin->get_extension(plugin, "supple.test.edge-host"));
    REQUIRE(host);
    const auto* timers = static_cast<const clap_host_timer_support_t*>(
        host->get_extension(host, CLAP_EXT_TIMER_SUPPORT));
    const auto* fds = static_cast<const clap_host_posix_fd_support_t*>(
        host->get_extension(host, CLAP_EXT_POSIX_FD_SUPPORT));
    REQUIRE(timers);
    REQUIRE(fds);
    clap_id id = CLAP_INVALID_ID;
    REQUIRE(timers->register_timer(host, 3'600'000, &id));
    drainWake(wake);
    REQUIRE(timers->unregister_timer(host, id));
    drainWake(wake);
    CHECK(instance.nextTimerMs() == -1);
    int pipe[2];
    REQUIRE(::pipe(pipe) == 0);
    REQUIRE(fds->register_fd(host, pipe[0], CLAP_POSIX_FD_READ));
    drainWake(wake);
    REQUIRE(fds->modify_fd(host, pipe[0], CLAP_POSIX_FD_READ | CLAP_POSIX_FD_ERROR));
    drainWake(wake);
    REQUIRE(fds->unregister_fd(host, pipe[0]));
    drainWake(wake);
    CHECK(instance.watchedFds().empty());
    ::close(pipe[0]);
    ::close(pipe[1]);
}

TEST_CASE("remote subscribed snapshot consumers skip IPC on unrelated app wakes") {
    for (bool subscribed : {false, true}) {
        CAPTURE(subscribed);
        int sockets[2];
        REQUIRE(::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
        MainThreadWake wake;
        auto process = BridgeTestAccess::adopt(sockets[0], -1);
        std::atomic<unsigned> calls{0};
        struct Peer {
            int socket;
            std::thread thread;
            ~Peer() {
                ::shutdown(socket, SHUT_RDWR);
                thread.join();
                ::close(socket);
            }
        } peer{sockets[1], std::thread([&] {
                   std::uint32_t op = 0, id = 0;
                   bridge::Bytes payload;
                   while (bridge::recvFrame(sockets[1], op, id, payload)) {
                       ++calls;
                       bridge::Bytes reply;
                       switch (static_cast<bridge::Op>(op)) {
                           case bridge::Op::Service:
                               reply = bridge::encode(bridge::msg::Serviced{});
                               break;
                           case bridge::Op::TakeIdleOutputs:
                               reply = bridge::encode(Instance::IdleOutputs{});
                               break;
                           case bridge::Op::EditorRequests:
                               reply = bridge::encode(Instance::EditorRequests{});
                               break;
                           case bridge::Op::Acknowledge:
                               reply = bridge::encode(std::vector<std::uint32_t>{1});
                               break;
                           default:
                               break;  // SetParam and Destroy have empty success replies
                       }
                       if (!bridge::sendFrame(sockets[1], 0, id, reply)) break;
                       if (static_cast<bridge::Op>(op) == bridge::Op::Destroy) break;
                   }
               })};
        auto instance = BridgeTestAccess::controlPlane(process);
        if (subscribed) {
            instance->subscribe(wake);
            drainWake(wake);
        }
        instance->service();  // initial snapshot of every registered member
        CHECK(calls.load() == 3);
        const auto initial = calls.load();
        for (int pass = 0; pass < 20; ++pass) {
            // Model a main pass caused by MIDI, a job, or another instance.
            instance->service();
            (void)instance->takeIdleOutputs();
            (void)instance->takeEditorRequests();
        }
        CHECK(calls.load() - initial == (subscribed ? 0u : 60u));
        if (subscribed) {
            BridgeTestAccess::deliver(*process);
            instance->service();
            CHECK(calls.load() - initial == 4);  // ACK and the three snapshot pulls
            (void)instance->takeIdleOutputs();
            (void)instance->takeEditorRequests();
            CHECK(calls.load() - initial == 4);
            REQUIRE(instance->setParam(0, 0.5));  // control change requests a refresh
            (void)instance->takeIdleOutputs();
            CHECK(calls.load() - initial == 8);  // SetParam and three pulls
            instance->service();
            (void)instance->takeEditorRequests();
            CHECK(calls.load() - initial == 8);
        }
    }
}

namespace {
// A scripted bridge with members 1, 2 and 3 on one wake: after the first pass a
// delivery is made, the ACK answered with `ack`, and member 1 serviced. Returns
// the instance ids of the Service requests, in order.
std::vector<std::uint32_t> servicedAfterAck(const std::vector<std::uint32_t>& ack, bool& failed) {
    int sockets[2];
    REQUIRE(::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
    auto process = BridgeTestAccess::adopt(sockets[0], -1);
    std::mutex m;
    std::vector<std::uint32_t> serviced;
    struct Peer {
        int socket;
        std::thread thread;
        ~Peer() {
            ::shutdown(socket, SHUT_RDWR);
            thread.join();
            ::close(socket);
        }
    } peer{sockets[1], std::thread([&, s = sockets[1]] {
               std::uint32_t op = 0, id = 0;
               std::vector<std::uint8_t> payload;
               while (bridge::recvFrame(s, op, id, payload)) {
                   bridge::Bytes reply;
                   switch (static_cast<bridge::Op>(op)) {
                       case bridge::Op::Service: {
                           reply = bridge::encode(bridge::msg::Serviced{});
                           std::lock_guard lock(m);
                           serviced.push_back(id);
                           break;
                       }
                       case bridge::Op::TakeIdleOutputs:
                           reply = bridge::encode(Instance::IdleOutputs{});
                           break;
                       case bridge::Op::EditorRequests:
                           reply = bridge::encode(Instance::EditorRequests{});
                           break;
                       case bridge::Op::Acknowledge:
                           reply = bridge::encode(ack);
                           break;
                       default:
                           break;
                   }
                   if (!bridge::sendFrame(s, 0, id, reply)) break;
               }
           })};
    MainThreadWake wake;
    auto a = BridgeTestAccess::controlPlane(process);
    auto b = BridgeTestAccess::controlPlane(process);
    auto c = BridgeTestAccess::controlPlane(process);
    BridgeTestAccess::setId(*b, 2);
    BridgeTestAccess::setId(*c, 3);
    for (auto* member : {a.get(), b.get(), c.get()}) member->subscribe(wake);
    a->service();  // the first pass: every member
    {
        std::lock_guard lock(m);
        serviced.clear();
    }
    BridgeTestAccess::deliver(*process);
    a->service();
    failed = process->failed();
    std::lock_guard lock(m);
    return serviced;
}
}  // namespace

TEST_CASE("an ACK's named instances are pulled once each, in order, and a long list pulls all") {
    // In the ACK's order, not that of addresses, which changes from run to run. And a list is
    // bounded by the bridge's members, not by the message's size, since each name costs a
    // comparison with every member on the main thread.
    bool failed = false;
    CHECK(servicedAfterAck({3, 2, 3, 2}, failed) == std::vector<std::uint32_t>{3, 2});
    CHECK_FALSE(failed);
    const std::size_t readable = 3 + 16;  // members plus the slack for destroys in flight
    CHECK(servicedAfterAck(std::vector<std::uint32_t>(readable, 2), failed) ==
          std::vector<std::uint32_t>{2});
    CHECK_FALSE(failed);
    const auto all = servicedAfterAck(std::vector<std::uint32_t>(readable + 1, 2), failed);
    CHECK(all == std::vector<std::uint32_t>{1, 2, 3});  // unreadable: every member
    CHECK_FALSE(failed);
}

TEST_CASE(
    "remote wake subscriptions pull the members an ACK names and deliver callback GUI "
    "requests") {
    setBridgeExecutable(BRIDGE_PATH);
    MainThreadWake wake;
    REQUIRE(wake.fd() >= 0);
    auto process = requireValue(createBridgeProcess());
    const auto info = find("com.suppleaudio.test.edge");
    auto first = Instance::create(info, {}, true, process);
    auto second = Instance::create(info, {}, true, process);
    REQUIRE(first);
    REQUIRE(second);
    (*first)->setMainThreadWake(wake);
    (*second)->setMainThreadWake(wake);
    drainWake(wake);
    (*first)->serviceMainThread();
    (*second)->serviceMainThread();
    (void)(*first)->takeNotifications();
    (void)(*second)->takeNotifications();
    REQUIRE((*first)->loadState(std::array<std::uint8_t, 4>{44, 0, 0, 0}));
    REQUIRE((*second)->loadState(std::array<std::uint8_t, 4>{47, 0, 0, 0}));
    REQUIRE((*first)->openEditor(1234, 1));
    CHECK((*first)->nextTimerMs() == -1);
    (void)(*first)->takeEditorRequests();  // consume initial show/resize
    activateAndStart(**first);
    Buffers buffer(64);
    REQUIRE((*first)->process(buffer.block(64)));
    bool dirty = false, tail = false;
    std::uint32_t width = 0;
    while (!dirty || width != 402) {
        drainWake(wake);
        (*first)->serviceMainThread();
        const auto notes = (*first)->takeNotifications();
        dirty |= notes.stateDirty;
        tail |= notes.tailChanged;
        const auto editor = (*first)->takeEditorRequests();
        if (editor.resize) width = editor.width;
    }
    CHECK(tail);
    CHECK(BridgeTestAccess::pendingDirty(process, 1));  // the ACK named it in the same pass
    (*second)->serviceMainThread();
    CHECK((*second)->takeNotifications().stateDirty);
    CHECK((*second)->nextTimerMs() == -1);  // closed-editor timer stayed in child
    (*first)->stopProcessing();
    (*first)->closeEditor();
}

TEST_CASE("remote initial snapshots retain idle outputs and state before subscription") {
    setBridgeExecutable(BRIDGE_PATH);
    MainThreadWake wake;
    auto instance = create(find("com.suppleaudio.test.edge"), true);
    REQUIRE(instance->loadState(std::array<std::uint8_t, 4>{30, 0, 0, 0}));
    REQUIRE(instance->openEditor(1234, 1));  // inactive flush outputs created in child
    instance->setMainThreadWake(wake);
    drainWake(wake);
    instance->serviceMainThread();
    const auto outputs = instance->takeIdleOutputs();
    CHECK_FALSE(outputs.events.empty());
    const auto editor = instance->takeEditorRequests();
    CHECK(editor.resize);
    CHECK(editor.width == 320);
    instance->closeEditor();
}

TEST_CASE("opening instances on a shared bridge costs requests linear in their number") {
    // A new or subscribing instance is pulled alone: if each made the next pass pull every
    // instance, opening N would cost about N^2 requests.
    setBridgeExecutable(BRIDGE_PATH);
    auto requestsFor = [](int n) {
        MainThreadWake wake;
        auto process = requireValue(createBridgeProcess());
        const auto info = find("com.suppleaudio.test.gain");
        const auto before = bridgeRequests();
        std::vector<std::unique_ptr<Instance>> all;
        for (int i = 0; i < n; ++i) {
            auto made = requireValue(Instance::create(info, {}, true, process));
            made->setMainThreadWake(wake);
            made->serviceMainThread();  // as a load services each new instance
            (void)(made)->takeIdleOutputs();
            all.push_back(std::move(made));
        }
        return bridgeRequests() - before;
    };
    const auto small = requestsFor(4);
    const auto large = requestsFor(16);
    CAPTURE(small);
    CAPTURE(large);
    CHECK(large <= small * 4 + 4);  // 4x the instances, about 4x the requests
}

TEST_CASE("a bridge-side publication pulls the instance that published, not its whole bridge") {
    // The ACK names the instances with new captures, so an announcement does not pull every
    // instance sharing the bridge. Counted, not timed.
    //
    // A publication's own pull is the one pass that takes its notification, so
    // the count is that pass's requests, not the requests of however many
    // passes a slow machine spun before the announcement arrived. And a pass
    // may pull the whole bridge for a reason that is no publication's fault: a
    // delivery that finds its ACK already taken names nobody and refreshes every
    // member, which is correct and rare. The cheapest of several publications
    // is the cost of the pull itself: a bridge that pulled everything on every
    // announcement would pay for every member in each of them.
    setBridgeExecutable(BRIDGE_PATH);
    constexpr int kPublications = 3;
    auto pullOf = [](int quiet) {
        MainThreadWake wake;
        auto process = requireValue(createBridgeProcess());
        const auto info = find("com.suppleaudio.test.edge");
        std::vector<std::unique_ptr<Instance>> all;
        for (int i = 0; i <= quiet; ++i) {
            auto made = requireValue(Instance::create(info, {}, true, process));
            made->setMainThreadWake(wake);
            all.push_back(std::move(made));
        }
        drainWake(wake);
        for (auto& instance : all) {
            instance->serviceMainThread();
            (void)instance->takeNotifications();
        }
        Instance& timed = *all.back();
        // Its bridge-side timer marks the state dirty: a publication that no
        // request of the parent's made, announced to the parent.
        REQUIRE(timed.loadState(std::array<std::uint8_t, 4>{47, 0, 0, 0}));
        for (;;) {
            drainWake(wake);
            const auto before = bridgeRequests();
            timed.serviceMainThread();
            if (timed.takeNotifications().stateDirty) return bridgeRequests() - before;
        }
    };
    auto cheapest = [&](int quiet) {
        auto least = std::numeric_limits<std::uint64_t>::max();
        for (int i = 0; i < kPublications; ++i) least = std::min(least, pullOf(quiet));
        return least;
    };
    const auto small = cheapest(2);
    const auto large = cheapest(10);
    CAPTURE(small);
    CAPTURE(large);
    CHECK(large <= small + 6);  // a pull of every instance is 2 requests each
}

TEST_CASE("parent failure wake works for an alive bridge and subscriber teardown") {
    setBridgeExecutable(BRIDGE_PATH);
    MainThreadWake wake;
    auto process = requireValue(createBridgeProcess());
    auto instance =
        requireValue(Instance::create(find("com.suppleaudio.test.gain"), {}, true, process));
    instance->setMainThreadWake(wake);
    drainWake(wake);
    instance->serviceMainThread();
    const auto before = process->failed();
    CHECK_FALSE(before);
    const auto notifyFailure = [](BridgeProcess& child) SUPPLE_RT { child.fail(-3); };
    notifyFailure(*process);
    drainWake(wake);
    CHECK(process->failed());
    CHECK(process->alive());  // no pidfd/HUP event can explain this wake
    instance->serviceMainThread();
    instance.reset();  // remove subscription while cached shared process lives
    process->killBridge();
}

TEST_CASE("an idle bridge death wakes every subscribed parent relay") {
    setBridgeExecutable(BRIDGE_PATH);
    MainThreadWake firstWake, secondWake;
    auto process = requireValue(createBridgeProcess());
    auto first = Instance::create(find("com.suppleaudio.test.gain"), {}, true, process);
    auto second = Instance::create(find("com.suppleaudio.test.gain"), {}, true, process);
    REQUIRE(first);
    REQUIRE(second);
    (*first)->setMainThreadWake(firstWake);
    (*second)->setMainThreadWake(secondWake);
    drainWake(firstWake);
    drainWake(secondWake);
    (*first)->serviceMainThread();
    (*second)->serviceMainThread();
    process->killBridge();
    while (!process->failed()) drainWake(firstWake);
    drainWake(secondWake);
    CHECK((*first)->failed());
    CHECK((*second)->failed());
    (*first)->serviceMainThread();
    // The watcher can report pidfd/HUP before waitpid has a final status.
    CHECK_FALSE(process->failure().empty());
}

// A shared bridge with two unsubscribed members (no wake: offline-render pools and
// tests). Member B's state changed in the bridge after its initial snapshot. Member A
// then makes a state-changing request. B's own service() must still pull B on demand.
TEST_CASE("an unsubscribed bridged instance still pulls itself after another member's request") {
    int sockets[2];
    REQUIRE(::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
    auto process = BridgeTestAccess::adopt(sockets[0], -1);
    std::atomic<unsigned> serviceOfB{0}, calls{0};
    struct Peer {
        int socket;
        std::thread thread;
        ~Peer() {
            ::shutdown(socket, SHUT_RDWR);
            thread.join();
            ::close(socket);
        }
    } peer{sockets[1], std::thread([&] {
               std::uint32_t op = 0, id = 0;
               std::vector<std::uint8_t> payload;
               while (bridge::recvFrame(sockets[1], op, id, payload)) {
                   ++calls;
                   bridge::Bytes reply;
                   switch (static_cast<bridge::Op>(op)) {
                       case bridge::Op::Service:
                           // B (id 2): latencyChanged from its second snapshot on.
                           reply = bridge::encode(bridge::msg::Serviced{
                               .notes = {.latencyChanged = id == 2 && ++serviceOfB >= 2}});
                           break;
                       case bridge::Op::TakeIdleOutputs:
                           reply = bridge::encode(Instance::IdleOutputs{});
                           break;
                       case bridge::Op::EditorRequests:
                           reply = bridge::encode(Instance::EditorRequests{});
                           break;
                       default:
                           break;
                   }
                   if (!bridge::sendFrame(sockets[1], 0, id, reply)) break;
                   if (static_cast<bridge::Op>(op) == bridge::Op::Destroy) break;
               }
           })};
    auto a = BridgeTestAccess::controlPlane(process);
    auto b = BridgeTestAccess::controlPlane(process);
    BridgeTestAccess::setId(*b, 2);
    a->service();  // initial snapshot of both members
    REQUIRE(serviceOfB.load() == 1);
    (void)b->takeNotifications();
    REQUIRE(a->setParam(0, 0.5));  // A's own state-changing request
    const auto before = calls.load();
    b->service();  // B, unsubscribed, polls on demand
    CAPTURE(calls.load() - before);
    CHECK(serviceOfB.load() == 2);                 // B was asked for its state
    CHECK(b->takeNotifications().latencyChanged);  // and B's change reached its caller
}

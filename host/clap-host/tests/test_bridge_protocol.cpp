// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Both ends of the bridge distrust what they are sent.
#include <doctest/doctest.h>
#include <fcntl.h>
#include <spawn.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "../src/bridge_notifications.h"
#include "../src/bridge_transport.h"
#include "../src/remote_instance.h"
#include "host_fixture.h"
#include "scripted_bridge.h"
#include "supple/host/bridge.h"
#include "supple/host/instance.h"
#include "supple/test/result.h"

extern char** environ;

using namespace supple;
using namespace supple::host;

TEST_CASE("bridge idle output codec rejects malformed replies and preserves metadata") {
    using namespace bridge;
    const OutputEvent event{.kind = OutputEvent::Kind::NoteEnd,
                            .time = 12,
                            .noteId = -1,
                            .flags = OutputEvent::DontRecord,
                            .port = 2,
                            .channel = 4,
                            .key = 65};
    const auto sent = [](Instance::IdleOutputs outputs) { return encode(std::move(outputs)); };
    const auto taken = [](const Bytes& bytes) { return decode<Instance::IdleOutputs>(bytes); };
    auto bytes = sent({{event}, 17});
    const auto outputs = taken(bytes);
    REQUIRE(outputs);
    CHECK(outputs->dropped == 17);
    REQUIRE(outputs->events.size() == 1);
    const OutputEvent& arrived = outputs->events[0];
    CHECK(arrived.kind == event.kind);
    CHECK(arrived.time == 12);
    CHECK(arrived.flags == event.flags);
    CHECK(arrived.noteId == -1);
    CHECK(arrived.port == 2);
    CHECK(arrived.channel == 4);
    CHECK(arrived.key == 65);
    bytes.pop_back();
    CHECK_FALSE(taken(bytes));
    CHECK_FALSE(taken(sent({std::vector(Instance::IdleOutputs::kCapacity + 1, event), 0})));
    for (const auto kind : {OutputEvent::Kind::NoteOn, static_cast<OutputEvent::Kind>(255)}) {
        auto other = event;
        other.kind = kind;
        CHECK_FALSE(taken(sent({{other}, 0})));  // a flush puts out none of these
    }
}

TEST_CASE("bridge rejected frames close received descriptors") {
    int sockets[2];
    REQUIRE(::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
    int pipes[2];
    REQUIRE(::pipe(pipes) == 0);
    REQUIRE(::fcntl(pipes[0], F_SETFL, O_NONBLOCK) == 0);
    struct Cleanup {
        int* sockets;
        int* pipes;
        ~Cleanup() {
            for (int i = 0; i < 2; ++i) {
                ::close(sockets[i]);
                ::close(pipes[i]);
            }
        }
    } cleanup{sockets, pipes};
    const std::uint32_t prefix[3] = {bridge::kMaxMessage + 1, 0, 0};
    iovec iov{const_cast<std::uint32_t*>(prefix), sizeof(prefix)};
    alignas(cmsghdr) char control[CMSG_SPACE(2 * sizeof(int))]{};
    msghdr message{};
    message.msg_iov = &iov;
    message.msg_iovlen = 1;
    message.msg_control = control;
    message.msg_controllen = sizeof(control);
    auto* c = CMSG_FIRSTHDR(&message);
    c->cmsg_level = SOL_SOCKET;
    c->cmsg_type = SCM_RIGHTS;
    c->cmsg_len = CMSG_LEN(2 * sizeof(int));
    const int descriptors[2] = {pipes[1], pipes[1]};
    std::memcpy(CMSG_DATA(c), descriptors, sizeof(descriptors));
    REQUIRE(::sendmsg(sockets[0], &message, MSG_NOSIGNAL) == sizeof(prefix));
    std::uint32_t head = 0, id = 0;
    std::vector<std::uint8_t> payload;
    int received = -1;
    CHECK_FALSE(bridge::recvFrame(sockets[1], head, id, payload, &received, 100));
    CHECK(received == -1);
    ::close(pipes[1]);
    pipes[1] = -1;
    char byte;
    CHECK(::read(pipes[0], &byte, 1) == 0);
}

TEST_CASE("bridge rejects undersized shared memory and unexpected descriptors without dying") {
    int sockets[2];
    REQUIRE(::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
    posix_spawn_file_actions_t actions;
    REQUIRE(posix_spawn_file_actions_init(&actions) == 0);
    REQUIRE(posix_spawn_file_actions_adddup2(&actions, sockets[1], bridge::kControlFd) == 0);
    std::string executable = BRIDGE_PATH;
    std::string descriptor = std::to_string(bridge::kControlFd);
    char controlArg[] = "--control-fd";
    char* argv[] = {executable.data(), controlArg, descriptor.data(), nullptr};
    pid_t pid = 0;
    const int spawned = ::posix_spawn(&pid, executable.c_str(), &actions, nullptr, argv, environ);
    posix_spawn_file_actions_destroy(&actions);
    ::close(sockets[1]);
    REQUIRE(spawned == 0);
    struct Cleanup {
        int socket;
        pid_t pid;
        ~Cleanup() {
            ::close(socket);
            ::kill(pid, SIGKILL);
            while (::waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {
            }
        }
    } cleanup{sockets[0], pid};
    const int notifications = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    REQUIRE(notifications >= 0);
    struct CloseNotification {
        int fd;
        ~CloseNotification() { ::close(fd); }
    } closeNotification{notifications};
    std::uint32_t status = 0, id = 0;
    bridge::Bytes reply;
    const auto ask = [&](bridge::Op op, std::uint32_t instance, const bridge::Bytes& request,
                         int fd = -1) {
        REQUIRE(
            bridge::sendFrame(sockets[0], static_cast<std::uint32_t>(op), instance, request, fd));
        REQUIRE(bridge::recvFrame(sockets[0], status, id, reply));
        CHECK(id == instance);
        return status == static_cast<std::uint32_t>(bridge::ReplyStatus::Ok);
    };
    auto rejected = [&](bridge::Op op, const bridge::Bytes& request, int fd = -1,
                        std::uint32_t instance = 0) {
        REQUIRE_FALSE(ask(op, instance, request, fd));
        const auto detail = bridge::decode<Error>(reply);
        REQUIRE(detail);
        CHECK_FALSE(detail->code.empty());
        CHECK_FALSE(detail->hint.empty());
        return *detail;
    };
    const auto subscription = bridge::encode(bridge::msg::Subscribe{});
    rejected(bridge::Op::Acknowledge, {});
    rejected(bridge::Op::Subscribe, subscription);  // missing fd
    rejected(bridge::Op::Subscribe, subscription, notifications, 2);
    auto trailing = subscription;
    trailing.push_back(0);
    rejected(bridge::Op::Subscribe, trailing, notifications);
    const auto mismatch =
        rejected(bridge::Op::Subscribe,
                 bridge::encode(bridge::msg::Subscribe{bridge::kVersion - 1}), notifications);
    CHECK(mismatch.message == "bridge protocol " + std::to_string(bridge::kVersion) + ", host " +
                                  std::to_string(bridge::kVersion - 1));
    const int blocking = ::eventfd(0, EFD_CLOEXEC);
    REQUIRE(blocking >= 0);
    rejected(bridge::Op::Subscribe, subscription, blocking);
    ::close(blocking);
    int pipe[2];
    REQUIRE(::pipe2(pipe, O_CLOEXEC | O_NONBLOCK) == 0);
    rejected(bridge::Op::Subscribe, subscription, pipe[0]);
    ::close(pipe[0]);
    ::close(pipe[1]);
    // Multiple SCM_RIGHTS descriptors must be counted, rejected and closed.
    std::uint32_t prefix[] = {4, static_cast<std::uint32_t>(bridge::Op::Subscribe), 0};
    iovec vectors[] = {{prefix, sizeof(prefix)},
                       {const_cast<std::uint8_t*>(subscription.data()), subscription.size()}};
    alignas(cmsghdr) char ancillary[CMSG_SPACE(sizeof(int) * 2)]{};
    msghdr message{};
    message.msg_iov = vectors;
    message.msg_iovlen = 2;
    message.msg_control = ancillary;
    message.msg_controllen = sizeof(ancillary);
    auto* header = CMSG_FIRSTHDR(&message);
    header->cmsg_level = SOL_SOCKET;
    header->cmsg_type = SCM_RIGHTS;
    header->cmsg_len = CMSG_LEN(sizeof(int) * 2);
    const int duplicate[] = {notifications, notifications};
    std::memcpy(CMSG_DATA(header), duplicate, sizeof(duplicate));
    REQUIRE(::sendmsg(sockets[0], &message, MSG_NOSIGNAL) == sizeof(prefix) + subscription.size());
    REQUIRE(bridge::recvFrame(sockets[0], status, id, reply));
    CHECK(status == static_cast<std::uint32_t>(bridge::ReplyStatus::Error));
    REQUIRE(ask(bridge::Op::Subscribe, 0, subscription, notifications));
    CHECK(bridge::decode<std::uint32_t>(reply) == bridge::kVersion);
    rejected(bridge::Op::Subscribe, subscription, notifications);  // once only
    REQUIRE(ask(bridge::Op::Create, 0,
                bridge::encode(bridge::msg::Create{
                    kFixture.string(), "com.suppleaudio.test.edge", "clap", {}})));
    const auto created = bridge::decode<bridge::msg::Created>(reply);
    REQUIRE(created);
    const auto instance = created->instance;
    CHECK(rejected(bridge::Op::SetParam, {}, -1, instance).code == "bridge.malformed");
    const int memory =
        static_cast<int>(::syscall(SYS_memfd_create, "supple-test-shm", MFD_CLOEXEC));
    REQUIRE(memory >= 0);
    struct Memory {
        int fd;
        ~Memory() { ::close(fd); }
    } memoryCleanup{memory};
    const auto activate =
        bridge::encode(bridge::msg::Activate{.sampleRate = 48000,
                                             .minFrames = 1,
                                             .maxFrames = 64,
                                             .memorySize = sizeof(bridge::Header)});
    CHECK(rejected(bridge::Op::Activate, activate, memory, instance).code == "bridge.activate");
    CHECK(rejected(bridge::Op::Params, {}, memory, instance).code == "bridge.fd");
    CHECK(ask(bridge::Op::Params, instance, {}));
}

TEST_CASE("bridge requests fail when a scripted child stops reading") {
    int sockets[2];
    REQUIRE(::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
    char pattern[] = "/tmp/supple-scripted-child-XXXXXX";
    const char* root = ::mkdtemp(pattern);
    REQUIRE(root);
    struct Cleanup {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{root};
    const auto executable = cleanup.path / "peer";
    std::ofstream(executable) << "#!/bin/sh\nexec sleep 60\n";
    std::filesystem::permissions(executable, std::filesystem::perms::owner_all);
    auto child = bridge::NativeChild::launch(executable, sockets[1]);
    ::close(sockets[1]);
    REQUIRE(child);
    auto process = BridgeTestAccess::adopt(sockets[0], std::move(*child));
    const auto reply = requireError(process->ask(bridge::msg::LoadState{{}, bridge::Bytes(1 << 20)},
                                                 1, bridge::noResource, 20));
    CHECK(reply.code == "host.bridge_failed");
    CHECK(process->failed());
    CHECK(process->failure().find("stopped responding") != std::string::npos);
}

TEST_CASE("a state too large for a bridge is refused, and the bridge and its plug-ins live on") {
    const auto memory = find("com.suppleaudio.test.memory");
    const auto gain = find("com.suppleaudio.test.gain");
    char pattern[] = "/tmp/supple-small-bridge-XXXXXX";
    const char* root = ::mkdtemp(pattern);
    REQUIRE(root);
    struct Cleanup {
        std::filesystem::path path;
        ~Cleanup() {
            setBridgeExecutable(BRIDGE_PATH);
            std::filesystem::remove_all(path);
        }
    } cleanup{root};
    const auto executable = cleanup.path / "bridge";
    std::ofstream(executable) << "#!/bin/sh\nexec '" << BRIDGE_PATH << "' --control-fd "
                              << bridge::kControlFd << " --max-answer 1048576\n";
    std::filesystem::permissions(executable, std::filesystem::perms::owner_all);
    setBridgeExecutable(executable);
    auto process = requireValue(createBridgeProcess());
    auto sampler = requireValue(Instance::create(memory, {}, true, process));
    auto other = requireValue(Instance::create(gain, {}, true, process));
    const auto refused = [&](const Error& error) {
        CHECK(error.code == "bridge.message_size");
        CHECK(error.path == "/instance");
        CHECK(error.message.find(" 1 MiB") != std::string::npos);
        CHECK_FALSE(error.hint.empty());
        CHECK_FALSE(process->failed());
        CHECK(process->alive());
        CHECK(other->paramValue(1));
    };
    // The bridge's answer. An answer's own few bytes count, so this one is just too large.
    const std::vector<std::uint8_t> large(1 << 20, 7), small((1 << 20) - 64, 7);
    REQUIRE(sampler->loadState(large));
    refused(requireError(sampler->saveState()));
    REQUIRE(sampler->loadState(small));
    CHECK(bool(requireValue(sampler->saveState()) == small));
    // The host's request.
    BridgeTestAccess::setMaxMessage(*process, 1 << 20);
    refused(requireError(sampler->loadState(large)));
    CHECK(bool(requireValue(sampler->saveState()) == small));
}

namespace {
template <class M>
void refusesMalformedReplies(M request) {
    for (const bool errorReply : {false, true}) {
        CAPTURE(M::kOp);
        CAPTURE(errorReply);
        int sockets[2];
        REQUIRE(::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
        auto process = BridgeTestAccess::adopt(sockets[0], -1);
        std::thread peer([&] {
            std::uint32_t head = 0, id = 0;
            bridge::Bytes payload;
            if (bridge::recvFrame(sockets[1], head, id, payload))
                bridge::sendFrame(sockets[1], errorReply ? 1 : 0, id, {0xff});
            ::close(sockets[1]);
        });
        auto reply = process->ask(request, 1);
        peer.join();
        REQUIRE_FALSE(reply);
        CHECK(reply.error().code == "bridge.malformed");
        CHECK(process->failed());
        CHECK(process->failure() == "the plugin's bridge broke its protocol and was killed");
    }
}
}  // namespace

TEST_CASE("malformed scripted bridge replies fail the whole process") {
    refusesMalformedReplies(bridge::msg::ParamValue{});
    refusesMalformedReplies(bridge::msg::SetParam{});
    refusesMalformedReplies(bridge::msg::Params{});
    refusesMalformedReplies(bridge::msg::SaveState{});
    refusesMalformedReplies(bridge::msg::Service{});
    refusesMalformedReplies(bridge::msg::Create{});
    refusesMalformedReplies(bridge::msg::TakeIdleOutputs{});
}

TEST_CASE("an error crosses the bridge with its details and theirs, to a depth") {
    Error original("outer", "outer message", "/value", "retry");
    original.details.emplace_back("inner", "inner message", "/id", "correct it");
    original.details[0].details.emplace_back("leaf", "leaf message");
    const auto decoded = bridge::decode<Error>(bridge::encode(original));
    REQUIRE(decoded);
    REQUIRE(decoded->details.size() == 1);
    CHECK(decoded->details[0].path == "/id");
    CHECK(decoded->details[0].hint == "correct it");
    REQUIRE(decoded->details[0].details.size() == 1);
    CHECK(decoded->details[0].details[0].code == "leaf");
    Error deep("bottom", "");
    for (int i = 0; i < 40; ++i) {
        Error outer("level", "");
        outer.details.push_back(std::move(deep));
        deep = std::move(outer);
    }
    CHECK_FALSE(bridge::decode<Error>(bridge::encode(deep)));
}

TEST_CASE("valid bridge errors preserve details without failing the process") {
    int sockets[2];
    REQUIRE(::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
    auto process = BridgeTestAccess::adopt(sockets[0], -1);
    std::thread peer([&] {
        std::uint32_t head = 0, id = 0;
        std::vector<std::uint8_t> payload;
        if (bridge::recvFrame(sockets[1], head, id, payload)) {
            Error error("test.invalid", "invalid value");
            error.details.emplace_back("test.range", "out of range", "/gain", "use 0..1");
            bridge::sendFrame(sockets[1], 1, id, bridge::encode(error));
        }
        ::close(sockets[1]);
    });
    auto result = process->ask(bridge::msg::SetParam{}, 1);
    peer.join();
    REQUIRE_FALSE(result);
    CHECK(result.error().code == "test.invalid");
    REQUIRE(result.error().details.size() == 1);
    CHECK(result.error().details[0].path == "/gain");
    CHECK(result.error().details[0].hint == "use 0..1");
    CHECK_FALSE(process->failed());
}

TEST_CASE("a Service reply with too many parameter clears, or cut short, is refused") {
    const auto reply = [](std::size_t clears) {
        bridge::msg::Serviced news;
        news.notes.paramsClear.resize(clears);
        return bridge::encode(std::move(news));
    };
    const auto valid = [](const bridge::Bytes& bytes) {
        return bridge::decode<bridge::msg::Serviced>(bytes).has_value();
    };
    CHECK(valid(reply(bridge::kMaxParamClears)));
    CHECK_FALSE(valid(reply(bridge::kMaxParamClears + 1)));
    auto cut = reply(1);
    cut.pop_back();
    CHECK_FALSE(valid(cut));
}

TEST_CASE("oversized acknowledged bridge output count fails silently without arena traversal") {
    for (int sinkSize : {-1, 1, static_cast<int>(bridge::kMaxOutEvents + 1)}) {
        bridge::Layout layout(64, 2, 2, 0, 2);
        void* arena =
            ::mmap(nullptr, layout.size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
        REQUIRE(arena != MAP_FAILED);
        auto* header = new (arena) bridge::Header{};
        // A bridge that lives: adopted with no child, alive() is false and any
        // call the peer answers after one 10 ms wait counts as a dead bridge
        // ("the plugin bridge exited", not the protocol violation under test). The
        // peer is a scripted one, so a child that only waits stands for the
        // bridge's process.
        const pid_t sleeper = ::fork();
        REQUIRE(sleeper >= 0);
        if (sleeper == 0)
            for (;;) ::pause();
        ScriptedChild child{sleeper};
        auto process = BridgeTestAccess::adopt(-1, BridgeTestAccess::watch(sleeper));
        auto instance = BridgeTestAccess::dataPlane(process, arena, layout);
        // However long the peer takes, it is not a hung bridge.
        instance->setCallDeadlineMs(60'000);
        auto* output =
            reinterpret_cast<float*>(static_cast<std::uint8_t*>(arena) + layout.outAudio);
        auto* aux =
            reinterpret_cast<float*>(static_cast<std::uint8_t*>(arena) + layout.auxOutAudio);
        std::fill_n(output, 128, .5f);
        std::fill_n(aux, 128, .5f);
        // A scripted peer acknowledges corrupt output exactly as a bridge would.
        // The call is made once the peer is waiting for it.
        std::atomic<bool> waiting{false};
        std::thread peer([&] {
            waiting.store(true);
            while (header->request.load(std::memory_order_acquire) == 0) std::this_thread::yield();
            header->outEventCount = bridge::kMaxOutEvents + 1;
            header->result = 1;
            header->done.store(header->request.load(), std::memory_order_release);
            bridge::futexWake(header->done);
        });
        Buffers buffers(64);
        auto block = buffers.block(64);
        std::array<float, 64> auxL{}, auxR{};
        float* auxOut[]{auxL.data(), auxR.data()};
        block.auxOutputs = auxOut;
        block.auxOutputChannels = 2;
        std::vector<OutputEvent> storage(static_cast<std::size_t>(std::max(0, sinkSize)));
        OutputEvents events{storage};
        while (!waiting.load()) std::this_thread::yield();
        const auto ok = instance->process(block, sinkSize < 0 ? nullptr : &events);
        peer.join();
        CHECK(ok);  // failed plug-in is silenced while its session keeps playing
        CHECK(instance->failed());
        CHECK_MESSAGE(instance->failure().find("protocol") != std::string::npos,
                      "failure: " << instance->failure());
        CHECK(events.count == 0);
        CHECK(events.dropped == 0);
        CHECK(std::all_of(buffers.ol.begin(), buffers.ol.end(), [](float x) { return x == 0; }));
        CHECK(std::all_of(auxL.begin(), auxL.end(), [](float x) { return x == 0; }));
        CHECK(instance->process(block, nullptr));  // permanently silent until re-created
        const auto query = requireError(instance->paramValue(0));
        CHECK(query.code == "host.bridge_failed");
        CHECK_MESSAGE(query.message.find("protocol") != std::string::npos,
                      "message: " << query.message);
        CHECK_FALSE(query.hint.empty());
        // Before the instance and its process go: ~BridgeProcess waits for a
        // living child (2 s, then 5 s) that its own kill cannot reach.
        child.stop();
    }
}

TEST_CASE("bridge rejects main layouts beyond its channel limit") {
    setBridgeExecutable(BRIDGE_PATH);
    Signals signals;
    PluginLog log;
    auto remote = requireValue(RemoteInstance::create(
        find("com.suppleaudio.test.gain"), {}, requireValue(createBridgeProcess()), signals, log));
    BridgeTestAccess::setPorts(*remote, {.in = bridge::kMaxChannels + 1, .out = 2});
    const auto activated = remote->activate({48000, 1, 64, false});
    REQUIRE_FALSE(activated);
    CHECK(activated.error().code == "host.layout");
}

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/base/main_thread_wake.h>
#include <supple/base/rt.h>
#include <supple/base/waitable.h>
#include <supple/host/app_paths.h>
#include <supple/host/bridge.h>
#include <supple/host/bridge_live.h>
#include <supple/host/instance.h>
#include <supple/host/scan.h>
#include <supple/test/result.h>
#include <supple/test/wait.h>
#if !defined(_WIN32)
#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
#if defined(__APPLE__)
#include <libproc.h>
#endif
#if defined(__linux__)
#include <sys/syscall.h>
#include <cerrno>
#endif
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>
#include "../src/bridge_transport.h"
#include "../src/remote_instance.h"
#include "lifecycle_gate.h"
#include "process_pause.h"
#include "supple/diagctx/record.h"
// A sanitizer handles its own build's faults: such a bridge describes no crash.
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define SUPPLE_TEST_SANITIZED
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || \
    __has_feature(realtime_sanitizer)
#define SUPPLE_TEST_SANITIZED
#endif
#endif
using namespace supple;
using namespace supple::host;
namespace {
PluginInfo nativePlugin(const std::filesystem::path& module, std::string_view id = {}) {
    ScanOptions options;
    options.forceInProcess = true;
    auto list = requireValue(scan(std::span(&module, 1), options));
    for (const auto& info : list)
        if ((!id.empty() && info.id == id) || (id.empty() && info.name == "Test VST3 Gain"))
            return info;
    FAIL("native bridge fixture not found");
    return {};
}
// A fixture CLAP plug-in in a bridge: its own, or `process` when given.
std::unique_ptr<Instance> bridged(std::string_view id,
                                  std::shared_ptr<BridgeProcess> process = {}) {
    return requireValue(
        Instance::create(nativePlugin(FIXTURE_CLAP_PATH, id), {}, true, std::move(process)));
}
void activateAndStart(Instance& p) {
    REQUIRE(p.activate(48000, 1, 64));
    REQUIRE(p.startProcessing());
}
void stopAndDeactivate(Instance& p) {
    p.stopProcessing();
    p.deactivate();
}
// The process-wide bridge deadline, restored to what the test found.
struct RestoreDeadline {
    const int ms = bridgeDeadlineMs();
    ~RestoreDeadline() { setBridgeDeadlineMs(ms); }
};
// A bridge kill grace for the test, then the product's again.
struct KillGrace {
    explicit KillGrace(long long ns) { setBridgeKillGraceForTests(ns); }
    ~KillGrace() { setBridgeKillGraceForTests(-1); }
};
struct Audio {
    std::array<float, 64> left{}, right{}, outLeft{}, outRight{};
    const float* in[2]{left.data(), right.data()};
    float* out[2]{outLeft.data(), outRight.data()};
    explicit Audio(float level = 0) {
        left.fill(level);
        right.fill(level);
    }
    bool silent() const {
        return std::all_of(outLeft.begin(), outLeft.end(), [](float v) { return v == 0; });
    }
    ProcessBlock block() {
        ProcessBlock b;
        b.inputs = in;
        b.outputs = out;
        b.inputChannels = b.outputChannels = 2;
        b.frames = 64;
        return b;
    }
};
// How many descriptors (POSIX) or handles (Windows) process `pid` holds open; -1 when this
// platform cannot say. The attach tests compare it before and after a refused request: a
// refusal that leaks the resource it was sent would show here.
long openResourcesOf(int pid) {
#if defined(__linux__)
    long count = 0;
    DIR* dir = ::opendir(("/proc/" + std::to_string(pid) + "/fd").c_str());
    if (!dir) return -1;
    while (const dirent* entry = ::readdir(dir))
        if (entry->d_name[0] != '.') ++count;
    ::closedir(dir);
    return count;
#elif defined(__APPLE__)
    const int bytes = proc_pidinfo(pid, PROC_PIDLISTFDS, 0, nullptr, 0);
    return bytes < 0 ? -1 : static_cast<long>(bytes / static_cast<int>(sizeof(proc_fdinfo)));
#elif defined(_WIN32)
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    if (!process) return -1;
    DWORD count = 0;
    const BOOL ok = GetProcessHandleCount(process, &count);
    CloseHandle(process);
    return ok ? static_cast<long>(count) : -1;
#else
    (void)pid;
    return -1;
#endif
}
// A file of this process's own, open for a bridge to keep its run in; it has no name any more, or
// loses it with its last handle.
bridge::Resource makeRunFile() {
    const auto path = std::filesystem::temp_directory_path() /
                      ("bridge-run-" +
                       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
#if defined(_WIN32)
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE | DELETE,
                                    FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, CREATE_NEW,
                                    FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    REQUIRE(file != INVALID_HANDLE_VALUE);
    return reinterpret_cast<bridge::Resource>(file);
#else
    const int fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    REQUIRE(fd >= 0);
    REQUIRE(::unlink(path.c_str()) == 0);
    return fd;
#endif
}
bridge::Bytes runRequest(std::uint32_t version = diagctx::kRunVersion) {
    return bridge::encode(bridge::msg::KeepRun{version});
}
// Whether a child process is gone, observed without reaping it and without waiting. POSIX asks
// waitid(WNOWAIT), where a zombie counts as gone. Windows has no zombies: a process handle opened
// while the process lives stays signalled once it ends, and keeps the pid from being reused, so
// the answer cannot be about another process. Open it while the bridge is known to be there.
class ExitWatch {
  public:
    explicit ExitWatch(int pid) : pid_(pid) {
#if defined(_WIN32)
        handle_ = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
#endif
    }
    ExitWatch(const ExitWatch&) = delete;
    ExitWatch& operator=(const ExitWatch&) = delete;
    ~ExitWatch() {
#if defined(_WIN32)
        if (handle_) CloseHandle(handle_);
#endif
    }
    bool valid() const {
#if defined(_WIN32)
        return handle_ != nullptr;
#else
        return pid_ > 0;
#endif
    }
    bool exited() const {
#if defined(_WIN32)
        return handle_ && WaitForSingleObject(handle_, 0) == WAIT_OBJECT_0;
#else
        siginfo_t info{};
        return ::waitid(P_PID, static_cast<id_t>(pid_), &info, WEXITED | WNOHANG | WNOWAIT) == 0 &&
               info.si_pid == pid_;
#endif
    }

  private:
    [[maybe_unused]] int pid_;  // Windows watches the handle, not the number
#if defined(_WIN32)
    HANDLE handle_ = nullptr;
#endif
};
void awaitWake(MainThreadWake& wake) {
    WaitItem item{wake.waitable()};
    REQUIRE(waitFor(std::span(&item, 1), 60000) ==
            1);  // guard against a lost event, not a timing assertion
    REQUIRE(wake.drain());
}
// The bridged crash fixture told to hang in its next block, then given blocks whose live
// deadlines have already passed (none waits) until their lateness fails it, which takes 50 ms
// of them; the guard only keeps a broken build from looping.
struct LateFailure {
    std::unique_ptr<Instance> instance = bridged("com.suppleaudio.test.crash");
    int blocks = 0;
    bool silent = true;  // every late block was silence
    explicit LateFailure(MainThreadWake* wake = nullptr) {
        Instance& c = *instance;
        if (wake) c.setMainThreadWake(*wake);
        activateAndStart(c);
        REQUIRE(c.setParam(1, 2));  // hangs in the next block
        Audio audio;
        supple::test::waitFor(
            "the plug-in to be given up", [&] { return c.failed(); },
            [&] {
                LiveBridgeDeadline deadline(steadyNanoseconds());
                REQUIRE(c.process(audio.block()));
                ++blocks;
                silent = silent && audio.silent();
            });
    }
};
// Services main, as each reap of a failure does, until the watched bridge has exited.
void awaitReaped(Instance& c, const ExitWatch& watch) {
    supple::test::waitFor(
        "the bridge to exit", [&] { return watch.exited(); }, [&] { c.serviceMainThread(); });
}
}  // namespace
#if defined(__linux__)
TEST_CASE("Linux bridge memory cannot shrink or grow but remains writable") {
    struct Memory {
        bridge::Resource fd = bridge::createMemory(4096);
        void* map = nullptr;
        ~Memory() {
            bridge::unmapMemory(map, 4096);
            bridge::closeResource(fd);
        }
    } memory;
    REQUIRE(memory.fd != bridge::noResource);
    const int seals = ::fcntl(memory.fd, F_GET_SEALS);
    REQUIRE(seals >= 0);
    CHECK((seals & (F_SEAL_SHRINK | F_SEAL_GROW)) == (F_SEAL_SHRINK | F_SEAL_GROW));
    CHECK(::ftruncate(memory.fd, 0) == -1);
    CHECK(errno == EPERM);
    CHECK(::ftruncate(memory.fd, 8192) == -1);
    CHECK(errno == EPERM);
    memory.map = bridge::mapMemory(memory.fd, 4096);
    REQUIRE(memory.map);
    auto* bytes = static_cast<unsigned char*>(memory.map);
    bytes[0] = 17;
    bytes[4095] = 23;
    CHECK(bytes[0] == 17);
    CHECK(bytes[4095] == 23);
}
#endif
TEST_CASE("bridge lookup resolves the platform executable suffix") {
    const std::filesystem::path executable(BRIDGE_PATH);
    setBridgeExecutable({});
    REQUIRE(locateBridgeExecutable(executable.stem().string()));
    CHECK(std::filesystem::equivalent(bridgeExecutable(), executable));
    setBridgeExecutable(BRIDGE_PATH);
}
#if defined(_WIN32)
TEST_CASE("Windows bridge initializes DPI awareness before creating plugins") {
    setBridgeExecutable(BRIDGE_PATH);
    const auto info = nativePlugin(FIXTURE_CLAP_PATH, "com.suppleaudio.test.edge");
    auto made = Instance::create(info, {}, true);
    REQUIRE(made);
    const auto aware = (*made)->paramValue(13);
    REQUIRE(aware);
    CHECK(*aware == 1);
}
#endif
#if !defined(_WIN32)
TEST_CASE("native bridge launch uses the helper private process group") {
    setBridgeExecutable(BRIDGE_PATH);
    auto process = requireValue(BridgeProcess::spawn());
    CHECK(::getpgid(process->pid()) == process->pid());
    CHECK(::getpgid(process->pid()) != ::getpgrp());
}
#endif
TEST_CASE("native bridge shared memory and wakes preserve exact CLAP and VST3 audio and state") {
    setBridgeExecutable(BRIDGE_PATH);
    for (const std::filesystem::path& module :
         {std::filesystem::path(FIXTURE_CLAP_PATH), std::filesystem::path(FIXTURE_VST3_PATH)}) {
        const auto info = nativePlugin(module, module == std::filesystem::path(FIXTURE_CLAP_PATH)
                                                   ? "com.suppleaudio.test.gain"
                                                   : "");
        auto local = Instance::create(info, {});
        auto remote = Instance::create(info, {}, true);
        REQUIRE(local);
        REQUIRE(remote);
        CHECK((*remote)->isolated());
        const auto params = (*local)->params();
        REQUIRE_FALSE(params.empty());
        REQUIRE((*remote)->setParam(params[0].id, params[0].def));
        auto state = requireValue((*remote)->saveState());
        REQUIRE((*local)->loadState(state));
        REQUIRE((*local)->activate(48000, 1, 64));
        REQUIRE((*remote)->activate(48000, 1, 64));
        REQUIRE((*local)->startProcessing());
        REQUIRE((*remote)->startProcessing());
        Audio a, b;
        for (std::size_t i = 0; i < a.left.size(); ++i) {
            a.left[i] = b.left[i] = static_cast<float>(i) / 128.0f;
            a.right[i] = b.right[i] = -a.left[i];
        }
        for (int cycle = 0; cycle < 200; ++cycle) {
            auto first = a.block(), second = b.block();
            Event change{.kind = Event::Kind::Param,
                         .time = 17,
                         .paramId = params[0].id,
                         .value = (*local)->paramsNormalized() ? 0.5 : params[0].def};
            first.events = second.events = std::span(&change, 1);
            REQUIRE((*local)->process(first));
            REQUIRE((*remote)->process(second));
            CHECK(a.outLeft == b.outLeft);
            CHECK(a.outRight == b.outRight);
        }
        (*remote)->reset();
        (*remote)->stopProcessing();
        (*local)->stopProcessing();
        CHECK_FALSE((*remote)->failed());
        (*remote)->deactivate();
        (*local)->deactivate();
    }
}
TEST_CASE("a plug-in's large state passes its bridge unchanged, and the others there play on") {
    setBridgeExecutable(BRIDGE_PATH);
    auto process = requireValue(createBridgeProcess());
    auto sampler = bridged("com.suppleaudio.test.memory", process);
    auto other = bridged("com.suppleaudio.test.gain", process);
    REQUIRE(sampler->bridgePid() == other->bridgePid());
    activateAndStart(*other);
    // Several parts of a frame, and not a whole number of them.
    std::vector<std::uint8_t> state((std::size_t{70} << 20) + 3);
    std::uint32_t word = 1;
    for (auto& byte : state) byte = static_cast<std::uint8_t>((word = word * 1664525 + 7) >> 24);
    REQUIRE(sampler->loadState(state));
    const auto saved = requireValue(sampler->saveState());
    CHECK(bool(saved == state));
    CHECK_FALSE(sampler->failed());
    Audio audio(0.25f);
    REQUIRE(other->process(audio.block()));
    CHECK(audio.outLeft[0] == doctest::Approx(0.25));
    stopAndDeactivate(*other);
}
TEST_CASE("native bridge crashes isolate shared members and preserve a dedicated process") {
    setBridgeExecutable(BRIDGE_PATH);
    auto shared = requireValue(createBridgeProcess());
    auto first = bridged("com.suppleaudio.test.gain", shared);
    auto second = bridged("com.suppleaudio.test.crash", shared);
    auto dedicated = bridged("com.suppleaudio.test.gain");
    CHECK(first->bridgePid() == second->bridgePid());
    CHECK(first->bridgePid() != dedicated->bridgePid());
    for (auto* instance : {first.get(), second.get(), dedicated.get()}) activateAndStart(*instance);
    Audio audio(0.25f);
    REQUIRE(second->setParam(1, 1));
    REQUIRE(second->process(audio.block()));
    CHECK(first->failed());
    CHECK(second->failed());
    CHECK_FALSE(dedicated->failed());
    CHECK(audio.silent());
    REQUIRE(dedicated->process(audio.block()));
    CHECK(audio.outLeft[0] == doctest::Approx(0.25));
    auto failure = requireError(second->paramValue(1));
    CHECK(failure.code == "host.bridge_failed");
    for (auto* instance : {first.get(), second.get(), dedicated.get()})
        stopAndDeactivate(*instance);
}
TEST_CASE("native bridge deadlines kill a hung audio worker and return silence") {
    setBridgeExecutable(BRIDGE_PATH);
    // The deadline is process-wide, and tests that compare bridged renders raise it: a hang fails
    // at whatever it is set to.
    const RestoreDeadline restore;
    CHECK(restore.ms >= 1);
    setBridgeDeadlineMs(0);
    CHECK(bridgeDeadlineMs() == 1);
    setBridgeDeadlineMs(restore.ms);
    auto remote = bridged("com.suppleaudio.test.crash");
    activateAndStart(*remote);
    REQUIRE(remote->setParam(1, 2));
    // Only the call that hangs meets the short deadline: the lifecycle commands before it keep
    // theirs, so that a stall cannot fail them.
    setBridgeDeadlineMs(100);
    Audio audio;
    REQUIRE(remote->process(audio.block()));
    CHECK(remote->failed());
    CHECK(remote->failure().find("stopped responding") != std::string::npos);
    CHECK(audio.silent());
    // A failed bridge's blocks are Late, with or without a sink to mark.
    audio.outLeft.fill(1.0f);
    CHECK(remote->processBlock(audio.block()) == Instance::ProcessResult::Late);
    CHECK(audio.silent());
}
TEST_CASE("a plug-in that restarts is known by its new latency, in a bridge too") {
    setBridgeExecutable(BRIDGE_PATH);
    bool inBridge = false;
    SUBCASE("in this process") {}
    SUBCASE("in a bridge") { inBridge = true; }
    const auto made = requireValue(Instance::create(
        nativePlugin(FIXTURE_CLAP_PATH, "com.suppleaudio.test.gain"), {}, inBridge));
    Instance& p = *made;
    activateAndStart(p);
    CHECK(p.activeLatency() == 0);
    const auto activations = p.activations();
    REQUIRE(p.setParam(1, 1));  // its latency, for which it asks to be restarted
    Audio audio;
    REQUIRE(p.process(audio.block()));
    (void)p.serviceMainThread();
    CHECK(p.activeLatency() == 0);
    CHECK(p.activations() == activations);
    p.stopProcessing();
    (void)p.serviceMainThread();
    REQUIRE(p.latency() == 64);
    CHECK(p.activeLatency() == 64);
    CHECK(p.activations() == activations + 1);
    (void)p.serviceMainThread();
    CHECK(p.activations() == activations + 1);
    p.deactivate();
    REQUIRE(p.activate(48000, 1, 64));
    (void)p.serviceMainThread();
    CHECK(p.activeLatency() == 64);
    CHECK(p.activations() == activations + 2);
    p.deactivate();
}
TEST_CASE("a bridged instance's own call deadline outlasts a stall the process-wide one fails") {
    // An instance's own deadline replaces the process-wide one. The bridge
    // stops for 1.5 s, three times the process-wide deadline here and far
    // inside the instance's own; the outcome decides.
    setBridgeExecutable(BRIDGE_PATH);
    const RestoreDeadline restore;
    for (const bool own : {false, true}) {
        CAPTURE(own);
        setBridgeDeadlineMs(restore.ms);
        auto remote = bridged("com.suppleaudio.test.crash");
        Instance& c = *remote;
        activateAndStart(c);
        if (own) c.setCallDeadlineMs(60'000);
        setBridgeDeadlineMs(500);
        Audio audio(0.25f);
        const int pid = c.bridgePid();
        REQUIRE(pid > 0);
        std::mutex lock;
        std::condition_variable answered;
        bool done = false;
        REQUIRE(supple::test::pauseProcess(pid));
        // Where the instance's own deadline outlasts the stall, the bridge is
        // resumed after 1.5 s, unless the call came back first (then it was
        // killed, and its pid is not signalled again). Where the process-wide
        // 500 ms decides, nothing resumes it: a timer started here could
        // resume it inside the 500 ms if this thread were held for a second
        // before the call.
        std::thread resume;
        if (own)
            resume = std::thread([&] {
                std::unique_lock held(lock);
                if (!answered.wait_for(held, std::chrono::milliseconds(1500), [&] { return done; }))
                    supple::test::resumeProcess(pid);
            });
        const bool processed = c.process(audio.block());
        {
            std::lock_guard held(lock);
            done = true;
        }
        answered.notify_all();
        if (resume.joinable()) resume.join();
        REQUIRE(processed);
        CHECK(c.failed() == !own);
        if (own) {
            CHECK(audio.outLeft[0] == doctest::Approx(0.25));
            stopAndDeactivate(c);
        }
    }
}
TEST_CASE("a bridged plug-in late for the callback's deadline is silent for that block only") {
    // A block not answered by the live deadline is silence, the request stays
    // outstanding and is answered before the next one; the process is not
    // checked or killed by the audio thread.
    setBridgeExecutable(BRIDGE_PATH);
    auto remote = bridged("com.suppleaudio.test.crash");
    Instance& c = *remote;
    activateAndStart(c);
    Audio audio(0.25f);
    REQUIRE(c.process(audio.block()));
    REQUIRE(audio.outLeft[0] == doctest::Approx(0.25));
    const auto before = bridgeLateCalls();
    REQUIRE(c.setParam(1, 3));  // 20 ms over the next block
    {
        LiveBridgeDeadline deadline(steadyNanoseconds() + 1'000'000);
        CHECK(c.processBlock(audio.block()) == Instance::ProcessResult::Late);  // no sink
    }
    CHECK(audio.silent());
    CHECK(bridgeLateCalls() == before + 1);
    CHECK_FALSE(c.failed());
    REQUIRE(c.setParam(1, 0));  // passes again from the next block
    OutputEvents stale;  // a caller's `lost` left from an earlier block says nothing of this one
    stale.lost = true;
    {
        // Waits for the late block's answer, then answers this one.
        LiveBridgeDeadline deadline(steadyNanoseconds() + 5'000'000'000);
        CHECK(c.processBlock(audio.block(), &stale) == Instance::ProcessResult::Ok);
    }
    CHECK(audio.outLeft[0] == doctest::Approx(0.25));
    CHECK(bridgeLateCalls() == before + 1);
    CHECK_FALSE(c.failed());
    stopAndDeactivate(c);
}
TEST_CASE("a hung bridged plug-in fails after 50 ms of late blocks; main kills its process") {
    setBridgeExecutable(BRIDGE_PATH);
    const auto before = bridgeLateCalls();
    const LateFailure late;
    Instance& c = *late.instance;
    CHECK(late.silent);
    // It failed through late blocks, none of which waited for the hang.
    CHECK(late.blocks > 1);
    CHECK(bridgeLateCalls() - before == static_cast<std::uint64_t>(late.blocks));
    CHECK(c.failure().find("stopped responding") != std::string::npos);
    const int pid = c.bridgePid();
    REQUIRE(pid > 0);
    ExitWatch watch(pid);  // opened while the bridge is hung and not yet killed
    REQUIRE(watch.valid());
    CHECK_FALSE(watch.exited());  // the audio thread killed nothing
    awaitReaped(c, watch);        // main reaps the failure, killing the bridge
}
TEST_CASE(
    "a bridge failed by late blocks is left alone for a moment, to finish describing a crash") {
    // Late blocks fail a bridge after 50 ms, the shortest deadline the host has on one; the main
    // thread's kill follows at its next reap. A bridge that faulted as it was failed would be cut
    // off while it describes that, so the kill waits a grace. The grace is set by the test, not
    // measured by the clock: with a long one nothing kills it however often main looks, and with
    // none the next look does.
    setBridgeExecutable(BRIDGE_PATH);
    const KillGrace grace(3600LL * 1'000'000'000);
    const LateFailure late;
    Instance& c = *late.instance;
    const int pid = c.bridgePid();
    REQUIRE(pid > 0);
    ExitWatch watch(pid);
    REQUIRE(watch.valid());
    // Main looks for long enough that a kill, which takes a moment to show as an exit, would have
    // shown (the time only makes the check stricter: it cannot make it fail).
    for (const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
         std::chrono::steady_clock::now() < until;) {
        c.serviceMainThread();
        std::this_thread::yield();
    }
    CHECK_FALSE(watch.exited());  // main looked for 300 ms and killed nothing
    setBridgeKillGraceForTests(0);
    awaitReaped(c, watch);
}

TEST_CASE("a hung bridge in an engine nobody queries is killed once the grace is over") {
    // The engine's main thread services every instance on each tick and nothing else; an
    // instance with a main-thread wake pulls only when the bridge announced something. The
    // failure is announced once, inside the grace; the kill must not wait for anyone to ask
    // (engine.status, a restart) after that.
    setBridgeExecutable(BRIDGE_PATH);
    const KillGrace grace(50LL * 1'000'000);
    MainThreadWake wake;
    const LateFailure late(&wake);
    Instance& c = *late.instance;
    const int pid = c.bridgePid();
    REQUIRE(pid > 0);
    ExitWatch watch(pid);
    REQUIRE(watch.valid());
    // Ticks, as the engine makes them, and nothing else.
    supple::test::waitFor(
        "the bridge to exit", [&] { return watch.exited(); },
        [&] {
            c.serviceMainThread();
            (void)c.takeNotifications();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        });
}

TEST_CASE("native bridge notifications ACK and rearm without periodic parent polling") {
    setBridgeExecutable(BRIDGE_PATH);
    MainThreadWake wake;
    auto remote = bridged("com.suppleaudio.test.edge");
    remote->setMainThreadWake(wake);
    awaitWake(wake);
    remote->serviceMainThread();
    (void)remote->takeNotifications();
    activateAndStart(*remote);
    Audio audio;
    for (int round = 0; round < 3; ++round) {
        REQUIRE(remote->loadState(std::array<std::uint8_t, 4>{44, 0, 0, 0}));
        REQUIRE(remote->process(audio.block()));
        bool dirty = false;
        while (!dirty) {
            awaitWake(wake);
            remote->serviceMainThread();
            dirty = remote->takeNotifications().stateDirty;
        }
        CHECK_FALSE(remote->failed());
    }
    stopAndDeactivate(*remote);
}

TEST_CASE("removing one plug-in from a stalled shared bridge leaves the others alive") {
    // Destroy waits for a stalled bridge to go on, since killing it would take every plug-in in it
    // along. The bridge stops for 3 s while one of its two instances is destroyed; the other must
    // still play.
    setBridgeExecutable(BRIDGE_PATH);
    auto process = requireValue(createBridgeProcess());
    auto x = bridged("com.suppleaudio.test.crash", process);
    auto y = bridged("com.suppleaudio.test.crash", process);
    Instance& kept = *y;
    const int pid = kept.bridgePid();
    REQUIRE(pid > 0);
    REQUIRE(supple::test::pauseProcess(pid));
    std::thread resume([&kept, pid] {
        std::this_thread::sleep_for(std::chrono::milliseconds(3000));
        if (!kept.failed()) supple::test::resumeProcess(pid);  // a killed one stays killed
    });
    x.reset();  // Destroy, answered once the bridge goes on
    resume.join();
    CHECK_FALSE(kept.failed());
    activateAndStart(kept);
    Audio audio(0.25f);
    REQUIRE(kept.process(audio.block()));
    CHECK(audio.outLeft[0] == doctest::Approx(0.25));
    stopAndDeactivate(kept);
}
TEST_CASE("a publication from a bridged audio thread reaches its instance through the named ACK") {
    // Every other test that sees a bridge-side publication also holds a pull of the same
    // instance's own, which carries the data. Here X publishes from its audio thread (edge mode
    // 44: process -> request_callback -> on_main_thread marks the state dirty) after its own pulls
    // are consumed, so only an ACK that names X brings the change. Passes by completing; with an
    // ACK that names nobody no further wake comes and awaitWake fails at its lost-event guard.
    setBridgeExecutable(BRIDGE_PATH);
    MainThreadWake wake;
    auto process = requireValue(createBridgeProcess());
    auto x = bridged("com.suppleaudio.test.edge", process);
    auto y = bridged("com.suppleaudio.test.edge", process);
    x->setMainThreadWake(wake);
    y->setMainThreadWake(wake);
    REQUIRE(x->loadState(std::array<std::uint8_t, 4>{44, 0, 0, 0}));
    activateAndStart(*x);
    awaitWake(wake);
    for (Instance* i : {x.get(), y.get()}) {  // consumes the queued own-request pulls
        i->serviceMainThread();
        (void)i->takeNotifications();
    }
    Audio audio;
    REQUIRE(x->process(audio.block()));
    bool dirty = false;
    while (!dirty) {
        awaitWake(wake);
        y->serviceMainThread();  // another member's consumer runs the pass first
        (void)y->takeNotifications();
        x->serviceMainThread();
        dirty = x->takeNotifications().stateDirty;
    }
    CHECK_FALSE(x->failed());
    stopAndDeactivate(*x);
}

// The edge fixture in a mode that says how it may rest, asked about it in every block.
struct Resting {
    std::unique_ptr<Instance> plugin;
    Resting(std::array<std::uint8_t, 4> mode, bool isolated)
        : plugin(requireValue(Instance::create(
              nativePlugin(FIXTURE_CLAP_PATH, "com.suppleaudio.test.edge"), {}, isolated))) {
        REQUIRE(plugin->loadState(mode));
        activateAndStart(*plugin);
    }
    ~Resting() { stopAndDeactivate(*plugin); }
    // After so many frames of a level, or of an event and nothing: for how long it may rest.
    std::uint64_t after(std::uint32_t frames, float level = 0, std::span<const Event> events = {}) {
        Audio audio(level);
        ProcessBlock b = audio.block();
        b.frames = frames;
        b.events = events;
        b.askRest = true;
        REQUIRE(plugin->process(b));
        return plugin->restsFor();
    }
    // The blocks of 64 silent frames until it may.
    int blocks(int most = 1000) {
        int n = 1;
        while (after(64) == 0 && n < most) ++n;
        return n;
    }
};

TEST_CASE("a plug-in that asks to rest may, in process and in a bridge") {
    setBridgeExecutable(BRIDGE_PATH);
    for (const bool isolated : {false, true}) {
        CAPTURE(isolated);
        Resting sleeps({11, 0, 0, 0}, isolated);  // it answers CLAP_PROCESS_SLEEP
        CHECK(sleeps.after(64) == 64);
        CHECK(sleeps.after(32) == 96);
        CHECK(sleeps.after(64, .5f) == 0);
        CHECK(sleeps.after(16) == 16);
        Resting other({0, 0, 0, 0}, isolated);
        CHECK(other.after(64) == 0);
        // Nobody asked.
        Audio audio;
        REQUIRE(sleeps.plugin->process(audio.block()));
        CHECK(sleeps.plugin->restsFor() == 0);
    }
}

TEST_CASE("a plug-in may rest once it was quiet for a second or its tail is over, as it says") {
    setBridgeExecutable(BRIDGE_PATH);
    for (const bool isolated : {false, true}) {
        CAPTURE(isolated);
        // It rings: .5 / (1 - .95) falls below -120 dBFS after 315 frames.
        Resting rings({21, 0, 0, 0}, isolated);
        CHECK(rings.after(64, .5f) == 0);
        CHECK(rings.blocks() == (315 + 48000 + 63) / 64);
        Resting echoes({22, 200, 0, 0}, isolated);  // 200 frames of tail
        CHECK(echoes.after(64, .5f) == 0);
        CHECK(echoes.blocks() == 4);
        CHECK(echoes.after(64, .5f) == 0);
        CHECK(echoes.after(64) == 0);
        Event release;
        release.kind = Event::Kind::NoteOff;
        CHECK(echoes.after(64, 0, {&release, 1}) == 0);
        CHECK(echoes.blocks() == 3);  // it came with the first frame
    }
}

TEST_CASE("a plug-in doesn't rest while a key is down that it may still sound for") {
    setBridgeExecutable(BRIDGE_PATH);
    const auto note = [](Event::Kind kind, std::int16_t channel, std::int16_t key,
                         std::int32_t id) {
        Event e;
        e.kind = kind;
        e.channel = channel;
        e.key = key;
        e.noteId = id;
        return e;
    };
    const auto midi = [](std::uint8_t status, std::uint8_t first, std::uint8_t second) {
        Event e;
        e.kind = Event::Kind::Midi;
        e.midi[0] = status;
        e.midi[1] = first;
        e.midi[2] = second;
        return e;
    };
    using Kind = Event::Kind;
    const Event down = note(Kind::NoteOn, 0, 60, 7), up = note(Kind::NoteOff, 0, 60, 7);
    struct Case {
        std::string what;
        std::vector<Event> down, stays, up;  // `stays`: it is still down after these
    };
    const Case cases[] = {
        {"a note", {down}, {note(Kind::NoteOff, 0, 61, -1), note(Kind::NoteOff, 1, 60, -1)}, {up}},
        {"by its number", {down}, {note(Kind::NoteOff, 0, 60, 8)}, {up}},
        {"two of them",
         {down, note(Kind::NoteOn, 0, 64, 8)},
         {up},
         {note(Kind::NoteOff, 0, 64, 8)}},
        {"all let go", {down, note(Kind::NoteOn, 3, 64, 8)}, {}, {note(Kind::NoteOff, -1, -1, -1)}},
        {"choked", {down}, {}, {note(Kind::NoteChoke, -1, -1, -1)}},
        {"MIDI", {midi(0x92, 60, 1)}, {midi(0x81, 60, 0), midi(0x92, 61, 0)}, {midi(0x82, 60, 64)}},
        {"MIDI at velocity 0", {midi(0x92, 60, 1)}, {}, {midi(0x92, 60, 0)}},
        {"MIDI's all notes off", {midi(0x92, 60, 1)}, {midi(0xb1, 123, 0)}, {midi(0xb2, 123, 0)}},
        {"a pedal", {down, midi(0xb0, 64, 127)}, {up, midi(0xb1, 64, 0)}, {midi(0xb0, 64, 0)}},
        {"a pedal, and choked", {down, midi(0xb0, 64, 127)}, {up}, {midi(0xb0, 120, 0)}},
        {"sostenuto", {down, midi(0xb0, 66, 127)}, {up}, {midi(0xb0, 121, 0)}},
    };
    for (const bool isolated : {false, true})
        for (const Case& x : cases) {
            CAPTURE(isolated);
            CAPTURE(x.what);
            Resting echoes({22, 200, 0, 0}, isolated);
            echoes.after(64, 0, x.down);
            CHECK(echoes.blocks(50) == 50);
            for (const Event& e : x.stays) {
                echoes.after(64, 0, {&e, 1});
                CHECK(echoes.blocks(50) == 50);
            }
            CHECK(echoes.after(64, 0, x.up) == 0);
            CHECK(echoes.blocks() == 3);  // 200 frames of tail since the block's first
            // It was reset with a key down.
            echoes.after(64, 0, {&down, 1});
            echoes.plugin->reset();
            CHECK(echoes.blocks() == 4);
        }
    // One that says that it sleeps is done with the key.
    Resting sleeps({11, 0, 0, 0}, false);
    CHECK(sleeps.after(64, 0, {&down, 1}) == 63);
}

TEST_CASE("how long a plug-in was quiet is a time, however short the calls") {
    setBridgeExecutable(BRIDGE_PATH);
    // Every other frame of what it rings is 0, so half of all calls of one frame are.
    for (const bool isolated : {false, true}) {
        CAPTURE(isolated);
        Resting rings({28, 0, 0, 0}, isolated);
        CHECK(rings.after(64, .5f) == 0);
        for (int i = 0; i < 300; ++i) REQUIRE(rings.after(1) == 0);
    }
    std::vector<std::uint64_t> may;
    for (const std::uint32_t frames : {1u, 7u, 64u}) {
        Resting rings({28, 0, 0, 0}, false);
        rings.after(64, .5f);
        std::uint64_t rest = 0;
        for (std::uint32_t at = 0; at < 90000; at += frames)
            rest = rings.after(std::min(frames, 90000 - at));
        may.push_back(rest);
    }
    CHECK(may[0] > 48000);
    CHECK(may[1] == may[0]);
    CHECK(may[2] == may[0]);
}

TEST_CASE("a CLAP plug-in's sample counter goes back only when it is reset") {
    setBridgeExecutable(BRIDGE_PATH);
    const auto info = nativePlugin(FIXTURE_CLAP_PATH, "com.suppleaudio.test.edge");
    for (const bool isolated : {false, true}) {
        CAPTURE(isolated);
        const auto instance = requireValue(Instance::create(info, {}, isolated));
        REQUIRE(instance->loadState(std::array<std::uint8_t, 4>{23, 0, 0, 0}));
        activateAndStart(*instance);
        Audio audio;
        std::array<OutputEvent, 8> events;
        OutputEvents out{events};
        // What a block of 64 frames at this place of the song gave it.
        const auto at = [&](std::int64_t place) {
            ProcessBlock b = audio.block();
            b.steadyTime = place;
            out.clear();
            REQUIRE(instance->process(b, &out));
            REQUIRE(out.count == 1);
            return std::int64_t(events[0].value);
        };
        CHECK(at(1000) == 1000);
        CHECK(at(1064) == 1064);
        CHECK(at(5000) == 5000);  // moved ahead
        CHECK(at(200) == 5064);   // a loop's start, or the playhead moved back
        CHECK(at(200) == 5128);   // and stopped there
        CHECK(at(5192) == 5192);
        CHECK(at(-64) == -1);  // the song hasn't begun: CLAP has no such time
        CHECK(at(0) == 5256);
        const auto rested = [&](std::int64_t place, std::uint64_t frames) {
            ProcessBlock b = audio.block();
            b.steadyTime = place;
            b.leftOut = frames;
            out.clear();
            REQUIRE(instance->process(b, &out));
            return std::int64_t(events[0].value);
        };
        CHECK(rested(200, 1000) == 6320);  // it was not called for so long, and the song went round
        CHECK(rested(7384, 1000) == 7384);
        instance->reset();
        CHECK(at(200) == 200);
        stopAndDeactivate(*instance);
        activateAndStart(*instance);
        CHECK(at(0) == 0);
        stopAndDeactivate(*instance);
    }
}

TEST_CASE("a destroyed bridged instance is not named by the next ACK") {
    setBridgeExecutable(BRIDGE_PATH);
    auto process = requireValue(createBridgeProcess());
    auto x = bridged("com.suppleaudio.test.edge", process);
    auto y = bridged("com.suppleaudio.test.edge", process);
    for (auto* i : {x.get(), y.get()})  // each requests a flush: a publication
        REQUIRE(i->loadState(std::array<std::uint8_t, 4>{0, 0, 0, 0}));
    x.reset();
    const auto named = requireValue(process->ask(bridge::msg::Acknowledge{}));
    CHECK(named == std::vector<std::uint32_t>{2});  // y; x (id 1) was destroyed
}

TEST_CASE("native bridge malformed payloads and unexpected resources close cleanly") {
    setBridgeExecutable(BRIDGE_PATH);
    auto process = requireValue(createBridgeProcess());
    auto instance = bridged("com.suppleaudio.test.gain", process);
    const auto memory = bridge::createMemory(sizeof(bridge::Header));
    REQUIRE(memory != bridge::noResource);
    auto malformed = requireError(process->exchange(bridge::Op::Activate, 1, {}, memory));
    CHECK(malformed.code == "bridge.malformed");
    auto unexpected = process->exchange(bridge::Op::Params, 1, {}, memory);
    bridge::closeResource(memory);
    REQUIRE_FALSE(unexpected);
    CHECK(unexpected.error().code == "bridge.fd");
    CHECK_FALSE(process->failed());
    REQUIRE(instance->paramValue(0));
}
TEST_CASE("a bridge takes its run file once, and every damaged request is refused cleanly") {
    setBridgeExecutable(BRIDGE_PATH);
    auto made = requireValue(createBridgeProcess());
    auto& process = made;
    // A refusal that leaks what it was sent leaks it once per request, so each request is repeated
    // and the bridge's open-resource count may not grow with the repeats. It is not compared with
    // a count taken before the first request: a bridge's count moves by a few for reasons of its
    // own (on Windows 103 at start and 104 to 106 while it sat idle), and a count read
    // at one moment says nothing about a leak. The first request is the warm-up (it may start
    // things the bridge keeps); a leak adds one per repeat after it. POSIX counts are exact and
    // must not move at all; Windows's may drift by a few (+3 was the most seen), so it is allowed
    // 15 over 128 repeats: a refusal that leaks one request in eight or more shows.
    constexpr int kRepeats = 128;
#if defined(_WIN32)
    constexpr long kAllowedGrowth = 15;
#else
    constexpr long kAllowedGrowth = 0;
#endif
    const auto refused =
        [&](const char* label, bridge::Op op, std::uint32_t instance, const bridge::Bytes& request,
            const std::function<bridge::Resource()>& makeResource, std::string_view code) {
            INFO("refusal: " << std::string(label));
            long baseline = -1;
            for (int i = 0; i < kRepeats; ++i) {
                const bridge::Resource resource = makeResource();
                auto reply = process->exchange(op, instance, request, resource);
                if (resource != bridge::noResource)
                    bridge::closeResource(resource);  // the sender's copy
                REQUIRE_FALSE(reply);
                CHECK(reply.error().code == code);
                CHECK_FALSE(process->failed());
                if (i == 0) baseline = openResourcesOf(process->pid());
            }
            // The bridge closed what it was sent: its own open-resource count is where it was.
            if (baseline >= 0) CHECK(openResourcesOf(process->pid()) - baseline <= kAllowedGrowth);
        };
    refused("wrong version", bridge::Op::KeepRun, 0, runRequest(diagctx::kRunVersion + 1),
            makeRunFile, "bridge.run");
    refused(
        "no file", bridge::Op::KeepRun, 0, runRequest(), [] { return bridge::noResource; },
        "bridge.run");
    refused("a request for an instance", bridge::Op::KeepRun, 1, runRequest(), makeRunFile,
            "bridge.instance");
    bridge::Bytes trailing = runRequest();
    trailing.push_back(0);
    refused("trailing payload", bridge::Op::KeepRun, 0, trailing, makeRunFile, "bridge.malformed");
    refused("short payload", bridge::Op::KeepRun, 0, {}, makeRunFile, "bridge.malformed");
    refused(
        "an event or a pipe is no file", bridge::Op::KeepRun, 0, runRequest(),
        [] {
#if defined(_WIN32)
            const HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            REQUIRE(event);
            return reinterpret_cast<bridge::Resource>(event);
#else
            int ends[2];
            REQUIRE(::pipe(ends) == 0);
            ::close(ends[1]);
            return static_cast<bridge::Resource>(ends[0]);
#endif
        },
        "bridge.run");
    // A request that may carry no resource still refuses one (an existing rule, kept for it).
    refused("a resource on another operation", bridge::Op::Acknowledge, 0, {}, makeRunFile,
            "bridge.fd");
    // None of that was taken: a good one is, and a second is refused.
    const auto file = makeRunFile();
    CHECK(process->exchange(bridge::Op::KeepRun, 0, runRequest(), file));
    bridge::closeResource(file);
    refused("a second file", bridge::Op::KeepRun, 0, runRequest(), makeRunFile, "bridge.run");
    CHECK_FALSE(process->failed());
}

#if !defined(_WIN32)
TEST_CASE("two descriptors on a request for one are refused and both closed") {
    setBridgeExecutable(BRIDGE_PATH);
    bridge::Resource pair[2];
    REQUIRE(bridge::controlPair(pair));
    auto child = bridge::NativeChild::launch(BRIDGE_PATH, pair[1]);
    bridge::closeResource(pair[1]);
    REQUIRE(child);
    {
        // The bridge is up once it has answered anything (it may still be opening its own files
        // before that, which would move the count under the comparison below).
        REQUIRE(
            bridge::sendFrame(pair[0], static_cast<std::uint32_t>(bridge::Op::Acknowledge), 0, {}));
        std::uint32_t status = 0, id = 0;
        std::vector<std::uint8_t> bytes;
        REQUIRE(bridge::recvFrame(pair[0], status, id, bytes, nullptr, supple::test::kPatienceMs));
        CHECK(status ==
              static_cast<std::uint32_t>(bridge::ReplyStatus::Error));  // no subscription yet
    }
    const long before = openResourcesOf((*child)->pid());
    int first = makeRunFile(), second = makeRunFile();
    std::uint32_t prefix[3] = {4, static_cast<std::uint32_t>(bridge::Op::KeepRun), 0};
    std::uint32_t version = diagctx::kRunVersion;
    iovec parts[2] = {{prefix, sizeof prefix}, {&version, sizeof version}};
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int) * 2)]{};
    msghdr message{};
    message.msg_iov = parts;
    message.msg_iovlen = 2;
    message.msg_control = control;
    message.msg_controllen = sizeof control;
    cmsghdr* header = CMSG_FIRSTHDR(&message);
    header->cmsg_level = SOL_SOCKET;
    header->cmsg_type = SCM_RIGHTS;
    header->cmsg_len = CMSG_LEN(sizeof(int) * 2);
    const int both[2] = {first, second};
    std::memcpy(CMSG_DATA(header), both, sizeof both);
    REQUIRE(::sendmsg(pair[0], &message, 0) ==
            static_cast<ssize_t>(sizeof prefix + sizeof version));
    ::close(first);
    ::close(second);
    std::uint32_t status = 0, id = 0;
    std::vector<std::uint8_t> bytes;
    REQUIRE(bridge::recvFrame(pair[0], status, id, bytes, nullptr, supple::test::kPatienceMs));
    CHECK(status == static_cast<std::uint32_t>(bridge::ReplyStatus::Error));
    const auto error = bridge::decode<Error>(bytes);
    REQUIRE(error);
    CHECK(error->code == "bridge.fd");
    if (before >= 0) CHECK(openResourcesOf((*child)->pid()) == before);
    bridge::closeResource(pair[0]);
}

TEST_CASE("a bridge that faults writes its crash to the file it was handed") {
    setBridgeExecutable(BRIDGE_PATH);
    auto process = requireValue(createBridgeProcess());
    const auto file = makeRunFile();
    REQUIRE(process->exchange(bridge::Op::KeepRun, 0, runRequest(), file));
    // The handler runs as for a fault. A signal to the process may go to any of its threads, so
    // where the system can, it is sent to the main one, whose role is checked below.
#if defined(__linux__)
    REQUIRE(::syscall(SYS_tgkill, process->pid(), process->pid(), SIGSEGV) == 0);
#else
    REQUIRE(::kill(process->pid(), SIGSEGV) == 0);
#endif
    // The loop ends the moment the bridge is gone. The deadline is a safety stop against a lost
    // fault, not a timing assertion.
    const auto stop = std::chrono::steady_clock::now() + std::chrono::seconds(120);
    while (process->alive() && std::chrono::steady_clock::now() < stop) (void)waitFor({}, 5);
    REQUIRE_FALSE(process->alive());
    auto record = std::make_unique<diagctx::RunRecord>();
    (void)::pread(file, record.get(), sizeof(*record), 0);
    bridge::closeResource(file);
#if defined(SUPPLE_TEST_SANITIZED)
    CHECK(record->crash.end == 0);  // a sanitizer owns the signals: no handler
#else
    CHECK(record->crash.begin == diagctx::kCrashMagic);
    CHECK(record->crash.end == diagctx::kCrashMagic);
    CHECK(record->crash.code == SIGSEGV);
    CHECK(record->crash.threads[0].role == diagctx::ThreadRole::BridgeControl);
#endif
}
#endif

TEST_CASE("native idle process death wakes every subscribed parent") {
    setBridgeExecutable(BRIDGE_PATH);
    MainThreadWake firstWake, secondWake;
    auto process = requireValue(createBridgeProcess());
    auto first = bridged("com.suppleaudio.test.gain", process);
    auto second = bridged("com.suppleaudio.test.gain", process);
    first->setMainThreadWake(firstWake);
    second->setMainThreadWake(secondWake);
    awaitWake(firstWake);
    awaitWake(secondWake);
    first->serviceMainThread();
    second->serviceMainThread();
    process->killBridge();
    awaitWake(firstWake);
    awaitWake(secondWake);
    CHECK(first->failed());
    CHECK(second->failed());
}
#if defined(_WIN32)
TEST_CASE("Windows bridge reads enforce deadlines even with buffered input") {
    bridge::Resource pair[2];
    REQUIRE(bridge::controlPair(pair));
    bridge::NativeControl parent(reinterpret_cast<HANDLE>(pair[0]));
    bridge::NativeControl child(reinterpret_cast<HANDLE>(pair[1]), true);
    const std::array<char, 2> sent{'a', 'b'};
    REQUIRE(child.write(sent.data(), sent.size(), bridge::deadlineAfter(1000)));
    char received = 0;
    REQUIRE(parent.read(&received, 1, bridge::deadlineAfter(1000)));
    CHECK(received == 'a');
    // The second byte is already buffered: expiry must not depend on whether
    // the next native read would block. No elapsed-time assertion is needed.
    CHECK_FALSE(parent.read(&received, 1, bridge::Deadline::min()));
    CHECK(received == 'a');
    REQUIRE(parent.read(&received, 1, bridge::deadlineAfter(1000)));
    CHECK(received == 'b');
}

TEST_CASE("a numeric handle in an untrusted bridge reply never closes a parent handle") {
    bridge::Resource pair[2];
    REQUIRE(bridge::controlPair(pair));
    bridge::NativeControl parent(reinterpret_cast<HANDLE>(pair[0]));
    bridge::NativeControl child(reinterpret_cast<HANDLE>(pair[1]), true);
    WakeEvent retained;
    REQUIRE(retained.waitable().valid());
    const auto handle = reinterpret_cast<bridge::Resource>(retained.waitable().nativeHandle());
    REQUIRE(bridge::sendFrame(&child, 0, 1, {}, handle));
    std::uint32_t status = 0, id = 0;
    std::vector<std::uint8_t> bytes;
    bridge::Resource received = bridge::noResource;
    CHECK_FALSE(bridge::recvFrame(&parent, status, id, bytes, &received, 1000));
    CHECK(parent.rejectedResource());
    retained.notify();
    CHECK(retained.drain());
}
#endif

TEST_CASE("native missing bridge executable preserves the structured host error") {
    const auto missing =
        std::filesystem::path(BRIDGE_PATH).parent_path() / "missing-bridge-test-executable";
    setBridgeExecutable(missing);
    auto remote =
        Instance::create(nativePlugin(FIXTURE_CLAP_PATH, "com.suppleaudio.test.gain"), {}, true);
    setBridgeExecutable(BRIDGE_PATH);
    REQUIRE_FALSE(remote);
    CHECK(remote.error().code == "host.bridge");
    CHECK_FALSE(remote.error().hint.empty());
}

TEST_CASE("abandoning a bridge returns a call waiting on it from another thread") {
    // A stopped offline render kills its own bridges from a watch thread. The
    // gain holds the call at a gate; the instance's deadline is 60 s, so only
    // the abandonment can end the wait within the test, and the failure says
    // which did.
    setBridgeExecutable(BRIDGE_PATH);
    using supple::test::GatedCall;
    for (const GatedCall call : {GatedCall::Activate, GatedCall::Process}) {
        const bool activating = call == GatedCall::Activate;
        CAPTURE(activating);
        std::optional<supple::test::LifecycleGate> gate(std::in_place, call);
        REQUIRE(gate->mapped());
        auto remote = bridged("com.suppleaudio.test.gain");
        gate->hide();
        Instance& gain = *remote;
        gain.setCallDeadlineMs(60'000);
        std::thread watch([&] {
            if (gate->entered()) gain.abandonBridge();
        });
        Audio audio(0.25f);
        if (activating) {
            // A control request: its socket closes.
            CHECK_FALSE(gain.activate(48000, 1, 64));
        } else {
            // A data-plane wait: it sees the bridge failed at its next step.
            activateAndStart(gain);
            CHECK(gain.process(audio.block()));
            CHECK(audio.silent());
        }
        watch.join();
        REQUIRE(gate->entered());
        CHECK_FALSE(gate->passed());
        CHECK(gain.failed());
        CHECK(gain.failure().find("the host abandoned the plugin's bridge") != std::string::npos);
        CHECK(gain.callDeadlineMs() == 60'000);
        gate.reset();
    }
}

TEST_CASE("a Create reply cut short or with something behind it is refused") {
    const auto valid = [](const bridge::Bytes& bytes) {
        return bridge::decode<bridge::msg::Created>(bytes).has_value();
    };
    bridge::msg::Created created{.instance = 3};
    created.ports = {.in = 2, .out = 2, .aux = {{"Aux", 2}}, .acceptsNotes = true};
    const auto reply = bridge::encode(created);
    CHECK(valid(reply));
    CHECK_FALSE(valid(bridge::Bytes(reply.begin(), reply.end() - 1)));
    auto longer = reply;
    longer.push_back(0);
    CHECK_FALSE(valid(longer));
    created.instance = 0;  // never an id
    CHECK_FALSE(valid(bridge::encode(created)));
    created.instance = 3;
    created.ports.aux.resize(bridge::kMaxAuxPorts + 1);
    CHECK_FALSE(valid(bridge::encode(created)));
}

TEST_CASE("CLAP note names travel through both in-process and bridged instances") {
    const auto stock = sessionPluginDir();
    if (!stock || !std::filesystem::exists(*stock / "Drumlin.clap")) {
        MESSAGE("Drumlin.clap not built: skipping Drumlin note-name test");
        return;
    }
    const PluginInfo drumlin = nativePlugin(*stock / "Drumlin.clap", "com.suppleaudio.drumlin");
    const PluginInfo gain = nativePlugin(FIXTURE_CLAP_PATH, "com.suppleaudio.test.gain");

    auto checkInstance = [&](Instance& inst) {
        auto before = requireValue(inst.noteNames());
        CHECK(before.size() == 38);
        auto findKey = [](const std::vector<NoteNameInfo>& list, int key) -> const NoteNameInfo* {
            for (const auto& n : list)
                if (n.key == key) return &n;
            return nullptr;
        };
        const auto* kick = findKey(before, 36);
        REQUIRE(kick != nullptr);
        CHECK(kick->name == "Kick (Hard)");
        CHECK(findKey(before, 43) != nullptr);  // GM alias for Floor Tom

        REQUIRE(inst.setPatch(R"({"params":{"map_kick":60,"map_snare":-1,"map_tom_floor":72}})",
                              CLAP_SUPPLE_SET_MERGE));
        auto after = requireValue(inst.noteNames());
        CHECK(after.size() == 36);
        CHECK(findKey(after, 36) == nullptr);
        CHECK(findKey(after, 38) == nullptr);
        CHECK(findKey(after, 41) == nullptr);
        CHECK(findKey(after, 43) == nullptr);
        const auto* movedKick = findKey(after, 60);
        REQUIRE(movedKick != nullptr);
        CHECK(movedKick->name == "Kick (Hard)");
        const auto* movedTom = findKey(after, 72);
        REQUIRE(movedTom != nullptr);
        CHECK(movedTom->name == "Floor Tom");
    };

    SUBCASE("in process") {
        auto in = requireValue(Instance::create(drumlin, {}));
        checkInstance(*in);
        auto plain = requireValue(Instance::create(gain, {}));
        auto empty = requireValue(plain->noteNames());
        CHECK(empty.empty());
    }
    SUBCASE("bridged") {
        setBridgeExecutable(BRIDGE_PATH);
        auto in = requireValue(Instance::create(drumlin, {}, true));
        checkInstance(*in);
        auto plain = requireValue(Instance::create(gain, {}, true));
        auto empty = requireValue(plain->noteNames());
        CHECK(empty.empty());
    }
}

TEST_CASE("process fault quarantine is sticky, wakes main, stops cleanly and spares shared peers") {
    using Fault = Instance::ProcessFault;
    setBridgeExecutable(BRIDGE_PATH);

    SUBCASE("in-process lifecycle and sticky fault state") {
        MainThreadWake wake;
        auto inst = requireValue(
            Instance::create(nativePlugin(FIXTURE_CLAP_PATH, "com.suppleaudio.test.crash"), {}));
        inst->setMainThreadWake(wake);
        awaitWake(wake);
        activateAndStart(*inst);

        Audio audio(0.25f);
        REQUIRE(inst->setParam(1, 10));  // CLAP_PROCESS_ERROR; no auto-quarantine
        CHECK_FALSE(inst->process(audio.block()));
        CHECK(inst->processBlock(audio.block()) == Instance::ProcessResult::Fault);
        CHECK(inst->processFault() == Fault::None);
        CHECK_FALSE(inst->failed());

        REQUIRE(inst->setParam(1, 11));  // NaN / +inf; no auto-quarantine
        REQUIRE(inst->process(audio.block()));
        CHECK(std::isnan(audio.outLeft[0]));
        CHECK(std::isinf(audio.outRight[0]));
        CHECK(inst->processFault() == Fault::None);
        CHECK_FALSE(inst->failed());

        CHECK_FALSE(inst->quarantine(Fault::None));
        CHECK(inst->quarantine(Fault::Error));
        CHECK_FALSE(inst->quarantine(Fault::NonFinite));  // sticky: first fault wins
        CHECK(inst->processFault() == Fault::Error);
        CHECK(inst->failed());
        CHECK_FALSE(inst->failure().empty());
        awaitWake(wake);

        audio.outLeft.fill(1.0f);
        audio.outRight.fill(1.0f);
        CHECK_FALSE(inst->process(audio.block()));
        CHECK(audio.silent());
        CHECK(std::all_of(audio.outRight.begin(), audio.outRight.end(),
                          [](float v) { return v == 0.0f; }));
        CHECK_FALSE(inst->startProcessing());
        inst->reset();
        inst->flushParams();
        CHECK_FALSE(inst->setParam(1, 0).ok());

        // Still processing: serviceMainThread must not deactivate yet.
        CHECK_FALSE(inst->serviceMainThread());
        CHECK(inst->active());

        // Balanced stop wakes main, then serviceMainThread deactivates cleanly.
        inst->stopProcessing();
        CHECK_FALSE(inst->processing());
        awaitWake(wake);
        CHECK(inst->serviceMainThread());
        CHECK_FALSE(inst->active());
        CHECK_FALSE(inst->activate(48000, 1, 64).ok());
    }

    SUBCASE("shared bridge fault injection and peer isolation") {
        MainThreadWake wake;
        auto process = requireValue(createBridgeProcess());
        auto faulty = bridged("com.suppleaudio.test.crash", process);
        auto peer = bridged("com.suppleaudio.test.gain", process);
        faulty->setMainThreadWake(wake);
        awaitWake(wake);
        faulty->serviceMainThread();
        activateAndStart(*faulty);
        activateAndStart(*peer);

        Audio bad(0.5f), good(0.5f);
        REQUIRE(faulty->setParam(1, 10));
        CHECK_FALSE(faulty->process(bad.block()));
        CHECK(faulty->processBlock(bad.block()) == Instance::ProcessResult::Fault);
        CHECK(faulty->processFault() == Fault::None);
        CHECK_FALSE(bridgeProcessFailed(process));

        REQUIRE(faulty->setParam(1, 11));
        REQUIRE(faulty->process(bad.block()));
        CHECK(std::isnan(bad.outLeft[0]));
        CHECK(std::isinf(bad.outRight[0]));
        CHECK(faulty->processFault() == Fault::None);
        CHECK_FALSE(bridgeProcessFailed(process));

        CHECK(faulty->quarantine(Fault::NonFinite));
        CHECK_FALSE(faulty->quarantine(Fault::Error));
        awaitWake(wake);
        CHECK(faulty->failed());
        CHECK_FALSE(peer->failed());
        CHECK_FALSE(bridgeProcessFailed(process));

        CHECK(faulty->processBlock(bad.block()) == Instance::ProcessResult::Skipped);
        CHECK(bad.silent());
        faulty->stopProcessing();
        awaitWake(wake);
        CHECK(faulty->serviceMainThread());
        CHECK_FALSE(faulty->active());

        // Healthy peer on the same shared bridge keeps processing unaffected.
        REQUIRE(peer->process(good.block()));
        CHECK(good.outLeft[0] == doctest::Approx(0.5));
        CHECK(good.outRight[0] == doctest::Approx(0.5));
        stopAndDeactivate(*peer);
    }
}

#if defined(_WIN32)
TEST_CASE("a Windows bridge wait ends at its timeout or its wake, with or without the timer") {
    // Outcomes only: a wait nothing wakes times out, a woken one returns
    // before its long timeout. How late a timed wait ends is measured (the
    // hung-bridge case prints it), not asserted.
    struct Restore {
        ~Restore() { bridge::SharedSignals::withoutHighResolutionTimer = false; }
    } restore;
    for (const bool sliced : {false, true}) {
        INFO("without the high-resolution timer " << sliced);
        bridge::SharedSignals::withoutHighResolutionTimer = sliced;
        bridge::SharedSignals signals;
        REQUIRE(signals.create());
        CHECK(signals.highResolution() == !sliced);
        std::atomic<std::uint32_t> word{0};
        for (const long long timeoutNs : {3'000'000LL, 40'000'000LL}) {  // spun; sliced, then spun
            INFO("timeout " << timeoutNs << " ns");
            errno = 0;
            CHECK(signals.waitNs(word, 0, timeoutNs, true) == -1);
            CHECK(errno == ETIMEDOUT);
        }
        std::thread waker([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            word.store(1, std::memory_order_release);
            signals.wake(word, true);
        });
        errno = 0;
        const long woken = signals.waitNs(word, 0, 30'000'000'000LL, true);
        const int why = errno;
        waker.join();
        // Woken, or the word had moved before it waited; never timed out.
        CHECK((woken == 0 || (woken == -1 && why == EAGAIN)));
    }
}
#endif

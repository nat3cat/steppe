// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/host/bridge.h>
#include <supple/host/instance.h>
#include <supple/host/scan.h>
#include <supple/test/result.h>
#if !defined(_WIN32)
#include <signal.h>
#endif
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include "../src/bridge_diagnostics.h"
#include "../src/remote_instance.h"
#include "supple/diagctx/inventory.h"
#include "supple/diagctx/scope.h"
#include "supple/diagctx/table.h"
using namespace supple;
using namespace supple::host;
namespace {
std::mutex gEndsMutex;
std::map<std::uint16_t, std::vector<bridge::BridgeEnd>> gEnds;  // by the bridge's ordinal
// Collects how each bridge ended, as the host saw it, for the length of a test.
struct Ends {
    Ends() {
        {
            std::lock_guard lock(gEndsMutex);
            gEnds.clear();
        }
        watchBridgeEndsForTests([](std::uint16_t ordinal, const bridge::BridgeEnd& end) {
            std::lock_guard lock(gEndsMutex);
            gEnds[ordinal].push_back(end);
        });
    }
    ~Ends() { watchBridgeEndsForTests(nullptr); }
    static std::size_t count(std::uint16_t ordinal) {
        std::lock_guard lock(gEndsMutex);
        return gEnds[ordinal].size();
    }
    // The one end of bridge `ordinal`.
    static bridge::BridgeEnd of(std::uint16_t ordinal) {
        std::lock_guard lock(gEndsMutex);
        REQUIRE(gEnds[ordinal].size() == 1);
        return gEnds[ordinal].front();
    }
};
const char* howName(diagctx::BridgeHow how) {
    switch (how) {
        case diagctx::BridgeHow::Exit:
            return "exit";
        case diagctx::BridgeHow::Signal:
            return "signal";
        case diagctx::BridgeHow::Exception:
            return "exception";
        case diagctx::BridgeHow::Host:
            return "host";
        case diagctx::BridgeHow::None:
        case diagctx::BridgeHow::Count_:
            break;
    }
    return "none";
}
[[maybe_unused]] bool died(const bridge::BridgeEnd& end) {
    return end.how == diagctx::BridgeHow::Signal || end.how == diagctx::BridgeHow::Exception;
}
// The live plug-ins the crash record says are in bridge `ordinal`.
std::vector<diagctx::PluginRecord> membersOf(std::uint16_t ordinal) {
    std::vector<diagctx::PluginRecord> found;
    for (std::uint32_t cell = 0; cell < diagctx::kMaxInstances; ++cell)
        if (const auto plugin = diagctx::announced(cell);
            plugin.ordinal != 0 && plugin.mode == diagctx::InstanceMode::Bridged &&
            plugin.bridge == ordinal)
            found.push_back(plugin);
    return found;
}
// A guard against a lost event, not a timing assertion: the bridge is gone well before this.
void awaitEnded(const BridgeProcess& process, const char* why = "the bridge is still alive") {
    const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (process.alive() && std::chrono::steady_clock::now() < limit)
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    REQUIRE_MESSAGE(!process.alive(), why);
}

// The process-wide deadline for a bridged call, raised for a case that decides by what a bridge
// did, not by how fast a loaded machine answered; restored when the case ends.
struct LongDeadline {
    int previous = bridgeDeadlineMs();
    LongDeadline() { setBridgeDeadlineMs(120000); }
    ~LongDeadline() { setBridgeDeadlineMs(previous); }
};
}  // namespace

TEST_CASE("a bridge's ordinals count from one and are never reused") {
    bridge::BridgeOrdinals ordinals;
    CHECK(ordinals.take() == 1);
    CHECK(ordinals.take() == 2);
    for (int i = 3; i <= 65535; ++i) (void)ordinals.take();
    CHECK(ordinals.take() == 0);  // the 65536th has none: a report reads 0 as "this process"
    CHECK(ordinals.take() == 0);
    CHECK(bridge::bridgeOrdinals().take() != bridge::bridgeOrdinals().take());
}

TEST_CASE("how a bridge ended is told from the host's own kill and from the status") {
    using diagctx::BridgeHow;
    // A kill by the host is the host's: it ends a bridge with SIGKILL (exit code 1 on Windows).
    CHECK(bridge::classifyBridgeEnd(0, true).how == BridgeHow::Host);
#if defined(_WIN32)
    CHECK(bridge::classifyBridgeEnd(1, true).how == BridgeHow::Host);
    CHECK(bridge::classifyBridgeEnd(1, true).status == 1);
    // A bridge that was already dying of its own fault when the host killed it keeps the fault's
    // status (the kill only cut its dump short): its own end.
    const auto dying = bridge::classifyBridgeEnd(static_cast<int>(0xC0000005U), true);
    CHECK(dying.how == BridgeHow::Exception);
    CHECK(dying.status == static_cast<std::int32_t>(0xC0000005U));
#else
    CHECK(bridge::classifyBridgeEnd(9, true).how == BridgeHow::Host);
    CHECK(bridge::classifyBridgeEnd(9, true).status == 9);
    CHECK(bridge::classifyBridgeEnd(11, true).how == BridgeHow::Signal);
    CHECK(bridge::classifyBridgeEnd(11, true).status == 11);
    CHECK(bridge::classifyBridgeEnd(6, true).how == BridgeHow::Signal);
#endif
#if defined(_WIN32)
    const auto fault = bridge::classifyBridgeEnd(static_cast<int>(0xC0000005U), false);
    CHECK(fault.how == BridgeHow::Exception);
    CHECK(fault.status == static_cast<std::int32_t>(0xC0000005U));
    CHECK(bridge::classifyBridgeEnd(0, false).how == BridgeHow::Exit);
    CHECK(bridge::classifyBridgeEnd(3, false).how == BridgeHow::Exit);
    CHECK(bridge::classifyBridgeEnd(static_cast<int>(0x40000015U), false).how == BridgeHow::Exit);
#else
    CHECK(bridge::classifyBridgeEnd(11, false).how == BridgeHow::Signal);
    CHECK(bridge::classifyBridgeEnd(11, false).status == 11);
    CHECK(bridge::classifyBridgeEnd(9, false).how == BridgeHow::Signal);
    CHECK(bridge::classifyBridgeEnd(0, false).how ==
          BridgeHow::Exit);  // exitStatus() is 0 for an exit
#endif
}

TEST_CASE("a bridge the host kills ends as the host's, once, when it is reaped") {
    setBridgeExecutable(BRIDGE_PATH);
    const Ends ends;
    auto process = requireValue(createBridgeProcess());
    const auto ordinal = process->ordinal();
    REQUIRE(ordinal >= 1);
    process->killBridge();
    awaitEnded(*process);
    CHECK(Ends::count(ordinal) == 0);  // a kill is not yet an end
    process->reap();
    process->reap();
    CHECK(Ends::of(ordinal).how == diagctx::BridgeHow::Host);
    process.reset();  // the destructor does not say it again
    CHECK(Ends::count(ordinal) == 1);
}

TEST_CASE("a bridge that broke its protocol under a block is killed when it is reaped") {
    // The audio thread only fails it (remote_audio.cpp): the kill is the main thread's.
    setBridgeExecutable(BRIDGE_PATH);
    const Ends ends;
    auto process = requireValue(createBridgeProcess());
    const auto ordinal = process->ordinal();
    process->fail(BridgeProcess::kProtocolViolation);
    CHECK(process->alive());
    process->reap();
    awaitEnded(*process);
    process->reap();
    CHECK(Ends::of(ordinal).how == diagctx::BridgeHow::Host);
    CHECK(process->failure() == "the plugin's bridge broke its protocol and was killed");
}

namespace {
PluginInfo fixture(std::string_view id) {
    ScanOptions options;
    options.forceInProcess = true;
    const std::filesystem::path module = FIXTURE_CLAP_PATH;
    auto list = requireValue(scan(std::span(&module, 1), options));
    for (const auto& info : list)
        if (info.id == id) return info;
    FAIL("fixture plug-in not found");
    return {};
}
}  // namespace

TEST_CASE("the crash record says which bridge a plug-in runs in") {
    setBridgeExecutable(BRIDGE_PATH);
    auto process = requireValue(createBridgeProcess());
    const auto info = fixture("com.suppleaudio.test.edge");
    auto first = requireValue(Instance::create(info, {}, true, process));
    auto second = requireValue(Instance::create(info, {}, true, process));  // the same bridge
    auto third = requireValue(Instance::create(info, {}, true));            // one of its own
    auto local = requireValue(Instance::create(info, {}, false));
    const auto members = membersOf(process->ordinal());
    REQUIRE(members.size() == 2);
    for (const auto& member : members) {
        CHECK(member.kind == diagctx::InstanceKind::Clap);
        CHECK(member.state == diagctx::InstanceState::Inactive);
        CHECK(member.build.length == 0);  // its binary is not loaded here
        CHECK(std::string(member.text[3], member.length[3]) == info.id);
    }
    CHECK(membersOf(process->ordinal() + 1).size() == 1);
    first.reset();
    second.reset();
    CHECK(membersOf(process->ordinal()).empty());
}

// Runs the crash fixture in a bridge of its own with `mode` (the fixture's parameter 1) until the
// plug-in's next process() ends the bridge, and returns how the host saw it end.
static bridge::BridgeEnd endBridgeWith(double mode) {
    // The bridge ends in its own time: a loaded machine can be slow to take its core or finish its
    // handler, long enough for the process() call to give up on it as hung. The host would then
    // kill it after the grace and the end would be its own, not the one under test.
    struct Grace {
        Grace() { setBridgeKillGraceForTests(3600LL * 1'000'000'000); }
        ~Grace() { setBridgeKillGraceForTests(-1); }
    } grace;
    setBridgeExecutable(BRIDGE_PATH);
    const Ends ends;
    auto process = requireValue(createBridgeProcess());
    const auto ordinal = process->ordinal();
    auto made =
        requireValue(Instance::create(fixture("com.suppleaudio.test.crash"), {}, true, process));
    Instance& instance = *made;
    REQUIRE(instance.activate(48000.0, 1, 64));
    REQUIRE(instance.startProcessing());
    REQUIRE(instance.setParam(1, mode));
    std::array<float, 64> in{}, out{};
    const float* inputs[1]{in.data()};
    float* outputs[1]{out.data()};
    ProcessBlock block;
    block.inputs = inputs;
    block.outputs = outputs;
    block.inputChannels = block.outputChannels = 1;
    block.frames = 64;
    (void)instance.process(block);
    awaitEnded(*process,
               "the bridge did not end by itself in a minute: a hang, for example abort()'s "
               "dialog on Windows, which the host would have killed and read as its own");
    process->reap();
    const auto end = Ends::of(ordinal);
    std::fprintf(stderr, "mode %g ended a bridge as how=%s status=%d (0x%x)\n", mode,
                 howName(end.how), end.status, static_cast<unsigned>(end.status));
    CHECK(end.how != diagctx::BridgeHow::Host);
    // Nothing keeps crash reports here (no runFrontend), so there is none to name.
    CHECK(instance.bridgeIncident().empty());
    made.reset();
    return end;
}

// POSIX ends an aborting bridge with SIGABRT. On Windows the bridge sets its runtime so that
// abort() ends it at once with a fast-fail's status: the debug runtime would otherwise wait for an
// answer to its dialog until the host's deadline, and the end would read as the host's.
TEST_CASE("a bridge ended by abort() is told as the system ended it") {
    const auto end = endBridgeWith(6.0);  // abort() in the next process()
#if defined(_WIN32)
    CHECK_MESSAGE(end.how == diagctx::BridgeHow::Exception,
                  "abort() ended the bridge as "
                      << howName(end.how) << ", status " << end.status
                      << " (host, status 1: it hung until the host killed it)");
    CHECK(static_cast<std::uint32_t>(end.status) == 0xC0000409u);
#else
    CHECK(end.how == diagctx::BridgeHow::Signal);
    CHECK(end.status == SIGABRT);
#endif
}

// AddressSanitizer and ThreadSanitizer end a faulting bridge with their own exit (after their
// report), not with the signal: the host rightly reads that as an exit, so there is no signal for
// this case to observe in those builds.
#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define SUPPLE_TEST_SANITIZER_EXITS 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define SUPPLE_TEST_SANITIZER_EXITS 1
#endif
#if !defined(SUPPLE_TEST_SANITIZER_EXITS)
// raise(SIGSEGV) from a plug-in. POSIX: the signal. Windows: the C runtime's default for a raised
// SIGSEGV is _exit(3), which is no crash to the host (an exit, no report); the bridge installs a
// SIGSEGV handler that captures and ends the process with an access violation's status, so it
// reads as the exception it stands for (diagnostics.md, "A report when the worker lives").
TEST_CASE("a bridge ended by raise(SIGSEGV) is told as a crash, not as an exit") {
    const auto end = endBridgeWith(1.0);  // raise(SIGSEGV) in the next process()
#if defined(_WIN32)
    CHECK_MESSAGE(end.how == diagctx::BridgeHow::Exception,
                  "raise(SIGSEGV) ended the bridge as "
                      << howName(end.how) << ", status " << end.status
                      << " (exit, status 3: the runtime's default)");
    CHECK(static_cast<std::uint32_t>(end.status) == 0xC0000005u);
#else
    CHECK(end.how == diagctx::BridgeHow::Signal);
    CHECK(end.status == SIGSEGV);
#endif
}

// An uncaught std::terminate reaches abort() through the plug-in's runtime, so it ends the bridge
// as abort() does. Not under RealtimeSanitizer: libstdc++'s terminate handler writes its message
// with fwrite on the bridge's audio thread, which rtsan flags, and halt_on_error ends the bridge
// with exit 0 before it reaches abort(). That is the sanitizer's verdict on the plug-in's call, not
// the host's classification this case is about.
#if defined(__has_feature)
#if __has_feature(realtime_sanitizer)
#define SUPPLE_TEST_RTSAN 1
#endif
#endif
#if !defined(SUPPLE_TEST_RTSAN)
TEST_CASE("a bridge ended by std::terminate is told as the system ended it") {
    const auto end = endBridgeWith(9.0);  // std::terminate() in the next process()
#if defined(_WIN32)
    CHECK(end.how == diagctx::BridgeHow::Exception);
    CHECK(static_cast<std::uint32_t>(end.status) == 0xC0000409u);
#else
    CHECK(end.how == diagctx::BridgeHow::Signal);
    CHECK(end.status == SIGABRT);
#endif
}
#endif

// A bridge whose plug-in faults only once the host lets go of it is the bridge's own end, not the
// host's: the destructor reads the status after it waits. The host fails the bridge
// without killing it, so the instance is never destroyed by a request: the bridge destroys it when
// the socket closes, and the fixture faults in its destructor. No timing decides this: the bridge
// is alive when the host lets go, and what it did next is what the end reads as.
TEST_CASE("a bridge that faults as the host lets go is its own end, not the host's") {
    setBridgeExecutable(BRIDGE_PATH);
    // The host waits for the end of the bridge, not for a clock: a bridge starved for two seconds
    // before it reaches the fault would be killed by the host and read as its own kill, rightly.
    setBridgeExitWaitForTests(120000);
    struct Restore {
        ~Restore() { setBridgeExitWaitForTests(-1); }
    } restore;
    // Nor does a clock decide the process() that starts it: a bridge starved past its deadline
    // would answer late and the call would fail.
    const LongDeadline deadline;
    const Ends ends;
    auto process = requireValue(createBridgeProcess());
    const auto ordinal = process->ordinal();
    {
        auto made = requireValue(
            Instance::create(fixture("com.suppleaudio.test.crash"), {}, true, process));
        Instance& instance = *made;
        REQUIRE(instance.activate(48000.0, 1, 64));
        REQUIRE(instance.startProcessing());
        REQUIRE(instance.setParam(1, 5.0));  // faults at its destruction, processes until then
        std::array<float, 64> in{}, out{};
        const float* inputs[1]{in.data()};
        float* outputs[1]{out.data()};
        ProcessBlock block;
        block.inputs = inputs;
        block.outputs = outputs;
        block.inputChannels = block.outputChannels = 1;
        block.frames = 64;
        REQUIRE(instance.process(block));
        REQUIRE(process->alive());
        process->fail(0);  // no more requests: Destroy is not sent
    }
    process.reset();  // the host lets go; the bridge destroys the instance it still holds
    const auto end = Ends::of(ordinal);
    CHECK(died(end));
    CHECK(end.status != 0);
}

#if !defined(_WIN32)
// A bridge the host lets go of that is still there once the wait for its end has run out is
// ended by the host, and its status is read: the kill's. Before, the wait running out left the
// end as "the host's, status 0", so a bridge that was dying of a fault all along (its dump
// outlasting the wait) read as the host's end too. The state of dying in a dump cannot be held
// by a test (nothing here makes a dump take longer than a wait), so the case that is held is the
// one beside it: a bridge that cannot end by itself, stopped with SIGSTOP, so that it outlasts
// any wait. Whatever the wait, the host ends it, and the end says how (the host's, with the
// kill's status); the rule that a fault's status wins over a kill's is classifyBridgeEnd's, by
// the first case of this file. Windows has no counterpart (no stop here that cannot be
// answered); the shared code is the same.
TEST_CASE("a bridge still there after the wait is ended by the host, and its status is read") {
    setBridgeExecutable(BRIDGE_PATH);
    setBridgeExitWaitForTests(0);
    struct Restore {
        ~Restore() { setBridgeExitWaitForTests(-1); }
    } restore;
    const Ends ends;
    auto process = requireValue(createBridgeProcess());
    const auto ordinal = process->ordinal();
    REQUIRE(::kill(process->pid(), SIGSTOP) == 0);  // alive, and cannot end by itself
    process.reset();
    const auto end = Ends::of(ordinal);
    CHECK(end.how == diagctx::BridgeHow::Host);
    CHECK(end.status == SIGKILL);  // the kill's status, read after it: not 0
}
#endif

// The host kills a bridge that is already dying of its own fault when a request finds its socket
// closed before the process is gone (the liveness check says "alive": call() fails the bridge as
// hung and kills it, which does nothing to a process that is exiting). The bridge's status is
// still the fault's, and the host letting go of it must announce that, not the host's end. No
// clock decides it: the request is in flight when the bridge faults (the instance's destruction is
// what faults), and the liveness answers are set by the seam.
TEST_CASE("a bridge killed by the host while it died of its own fault is still its own end") {
    setBridgeExecutable(BRIDGE_PATH);
    const LongDeadline deadline;  // process() is answered however late a loaded machine is
    const Ends ends;
    auto process = requireValue(createBridgeProcess());
    const auto ordinal = process->ordinal();
    {
        auto made = requireValue(
            Instance::create(fixture("com.suppleaudio.test.crash"), {}, true, process));
        Instance& instance = *made;
        REQUIRE(instance.activate(48000.0, 1, 64));
        REQUIRE(instance.startProcessing());
        REQUIRE(instance.setParam(1, 5.0));  // faults at its destruction, processes until then
        std::array<float, 64> in{}, out{};
        const float* inputs[1]{in.data()};
        float* outputs[1]{out.data()};
        ProcessBlock block;
        block.inputs = inputs;
        block.outputs = outputs;
        block.inputChannels = block.outputChannels = 1;
        block.frames = 64;
        REQUIRE(instance.process(block));
        // The Destroy request's failed reply is read as "the process is still there" (the first
        // answer), and the host letting go finds it there too (the second). The stop and the
        // deactivation the instance's destruction sends first wait on the command channel, which
        // looks at the process itself and never takes an answer.
        setBridgeLivenessForTests(2);
        // A plain look at the process (what the command channel's waits do on every timeout)
        // takes no answer, however often it is made.
        for (int i = 0; i < 3; ++i) CHECK(!bridgeProcessFailed(process));
        CHECK(bridgeLivenessLeftForTests() == 2);
        made.reset();  // sends Destroy; the bridge faults inside it
    }
    // The failed request asked whether the bridge was alive (and the host killed it, the branch
    // under test); the first answer is used. The host letting go takes the second.
    CHECK(bridgeLivenessLeftForTests() == 1);
    process.reset();
    CHECK(bridgeLivenessLeftForTests() == 0);
    setBridgeLivenessForTests(0);
    const auto end = Ends::of(ordinal);
    CHECK(died(end));
    CHECK(end.status != 0);
}
#endif

// Windows has no case like these: the classification above covers its statuses, and a bridge that
// really ends by an exception is in the cases before it.
#if !defined(_WIN32)
TEST_CASE("a bridge that dies of a signal ends as that signal") {
    setBridgeExecutable(BRIDGE_PATH);
    const Ends ends;
    auto process = requireValue(createBridgeProcess());
    const auto ordinal = process->ordinal();
    REQUIRE(::kill(process->pid(), SIGKILL) == 0);  // not the host's kill: the system's
    awaitEnded(*process);
    SUBCASE("seen when it is reaped") { process->reap(); }
    SUBCASE("seen when it is destroyed, which nobody reaped") { process.reset(); }
    CHECK(Ends::of(ordinal).how == diagctx::BridgeHow::Signal);
    CHECK(Ends::of(ordinal).status == SIGKILL);
}

// The engine does not pull a failed bridge (it has a wake instead), so nothing else would observe
// the end of a bridge that died: asking for the incident does.
TEST_CASE("asking a failed instance for its incident observes the bridge's end") {
    setBridgeExecutable(BRIDGE_PATH);
    const Ends ends;
    auto process = requireValue(createBridgeProcess());
    const auto ordinal = process->ordinal();
    auto instance =
        requireValue(Instance::create(fixture("com.suppleaudio.test.edge"), {}, true, process));
    REQUIRE(::kill(process->pid(), SIGKILL) == 0);
    // The parent's watcher fails the bridge as it dies; nobody calls reap(). A bridge that is only
    // dying (its core still being written) has not ended yet, so it is asked until it has.
    const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (Ends::count(ordinal) == 0 && std::chrono::steady_clock::now() < limit) {
        (void)instance->bridgeIncident();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    CHECK(instance->failed());
    CHECK(Ends::of(ordinal).status == SIGKILL);
    instance.reset();
}
#endif

TEST_CASE("a bridge that is shut down in order is the host's end, not a crash") {
    setBridgeExecutable(BRIDGE_PATH);
    const Ends ends;
    auto process = requireValue(createBridgeProcess());
    const auto ordinal = process->ordinal();
    process.reset();  // the host lets go of a bridge that is still running
    CHECK(Ends::of(ordinal).how == diagctx::BridgeHow::Host);
}

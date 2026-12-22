// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/imageid/image.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <functional>
#include <iterator>
#include <map>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include "../src/images.h"
#include "bounded.h"
#include "run_file.h"
#include "supple/diagctx/crash.h"
#include "supple/diagctx/inventory.h"
#include "supple/diagctx/scope.h"
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdlib>
#include <exception>
#endif
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#if defined(__linux__)
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#endif

using namespace supple::diagctx;
using detail::Image;
using detail::Registers;

namespace {

// ---- A stack made up in memory ----------------------------------------------------------

std::map<std::uint64_t, std::uint64_t> gMemory;
bool readMade(std::uint64_t address, void* out, std::size_t bytes) noexcept {
    for (std::size_t at = 0; at < bytes; at += 8) {
        const auto word = gMemory.find(address + at);
        if (word == gMemory.end()) return false;
        std::memcpy(static_cast<char*>(out) + at, &word->second, 8);
    }
    return true;
}
struct Walk {
    std::uint64_t out[kMaxFrames]{};
    WalkStop stop = WalkStop::End;
    std::uint32_t count = 0;
    explicit Walk(const Registers& from) {
        count = detail::walkFramePointers(&readMade, from, out, stop);
    }
};
void frame(std::uint64_t at, std::uint64_t callersFrame, std::uint64_t returnsTo) {
    gMemory[at] = callersFrame;
    gMemory[at + 8] = returnsTo;
}
Registers from(std::uint64_t pc, std::uint64_t sp, std::uint64_t fp) {
    Registers r;
    r.pc = pc;
    r.sp = sp;
    r.fp = fp;
    return r;
}

// ---- This process -----------------------------------------------------------------------

struct Recording {
    Recording() {
        detail::resetCrashForTests();
        detail::listImages();
        setRunFile(disk.file());
    }
    ~Recording() { detail::resetCrashForTests(); }
    testing::RunFileOnDisk disk;
};

#if defined(_WIN32)
using Context = CONTEXT;
#else
struct Context {};
#endif
[[gnu::always_inline]] inline Registers hereIn(Context& context) {
    Registers r;
#if defined(_WIN32)
    RtlCaptureContext(&context);
    r.native = &context;
#if defined(_M_ARM64)
    r.pc = context.Pc, r.sp = context.Sp, r.fp = context.Fp;
#else
    r.pc = context.Rip, r.sp = context.Rsp, r.fp = context.Rbp;
#endif
#else
    (void)context;
    const auto frame = reinterpret_cast<std::uintptr_t>(__builtin_frame_address(0));
#if defined(__x86_64__)
    asm volatile("leaq (%%rip), %0" : "=r"(r.pc));
#else
    asm volatile("adr %0, ." : "=r"(r.pc));
#endif
    r.sp = r.fp = frame;
#endif
    return r;
}

std::atomic<unsigned> gAfterCall{0};  // work after a call keeps it from being a tail call
[[gnu::noinline]] bool failHere() {
    Context context;
    const Registers registers = hereIn(context);
    const bool written = detail::recordCrash(CrashCause::Signal, 11, &registers, registers);
    gAfterCall.fetch_add(1);
    return written;
}
[[gnu::noinline]] bool callsFailHere() {
    const bool written = failHere();
    gAfterCall.fetch_add(1);
    return written;
}

const Image* imageOf(const void* function) {
    return detail::imageAt(reinterpret_cast<std::uint64_t>(function));
}

// The frame is in `function`, whose code is no longer than `most`.
template <class Function>
bool isIn(const FrameRecord& frame, Function* function, std::uint64_t most = 1024) {
    const auto start = reinterpret_cast<std::uint64_t>(function);
    const Image* image = imageOf(reinterpret_cast<const void*>(function));
    return image && frame.module >= 0 && frame.offset + image->bias >= start &&
           frame.offset + image->bias < start + most;
}

std::string programPath() {
#if defined(_WIN32)
    wchar_t path[MAX_PATH];
    const DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
    return std::filesystem::path(std::wstring(path, n)).string();
#elif defined(__APPLE__)
    char path[4096];
    std::uint32_t size = sizeof(path);
    return _NSGetExecutablePath(path, &size) == 0 ? path : "";
#else
    return std::filesystem::read_symlink("/proc/self/exe").string();
#endif
}
std::string hex(const BuildId& id) {
    std::string out;
    for (std::size_t i = 0; i < id.length; ++i) {
        out += "0123456789abcdef"[id.bytes[i] >> 4];
        out += "0123456789abcdef"[id.bytes[i] & 15];
    }
    return out;
}

}  // namespace

TEST_CASE("the walker follows a frame-pointer chain to its end") {
    gMemory.clear();
    frame(0x1000, 0x1100, 0xa1);
    frame(0x1100, 0x1200, 0xa2);
    frame(0x1200, 0, 0);
    const Walk walk(from(0xa0, 0xff0, 0x1000));
    REQUIRE(walk.count == 3);
    CHECK(walk.out[0] == 0xa0);
    CHECK(walk.out[1] == 0xa1);
    CHECK(walk.out[2] == 0xa2);
    CHECK(walk.stop == WalkStop::End);
    // No frame pointer at all: the failing instruction is still known.
    const Walk none(from(0xa0, 0xff0, 0));
    CHECK(none.count == 1);
    CHECK(none.stop == WalkStop::End);
}

TEST_CASE("the walker stops on every kind of corrupt chain, and says why") {
    gMemory.clear();
    frame(0x1000, 0x1100, 0xa1);
    CHECK(Walk(from(1, 0xff0, 0x1000)).stop == WalkStop::Unreadable);
    CHECK(Walk(from(1, 0xff0, 0x1000)).count == 2);
    CHECK(Walk(from(1, 0xff0, 0x1001)).stop == WalkStop::BadFramePointer);   // misaligned
    CHECK(Walk(from(1, 0x2000, 0x1000)).stop == WalkStop::BadFramePointer);  // below the stack
    frame(0x1000, 0x1000, 0xa1);
    CHECK(Walk(from(1, 0xff0, 0x1000)).stop == WalkStop::Cycle);
    frame(0x1000, 0x800, 0xa1);
    CHECK(Walk(from(1, 0xff0, 0x1000)).stop == WalkStop::Cycle);  // goes back
    frame(0x1000, 0x1000 + (std::uint64_t{1} << 31), 0xa1);
    CHECK(Walk(from(1, 0xff0, 0x1000)).stop == WalkStop::BadFramePointer);  // a huge jump
    frame(0x1000, 0xffff'ffff'ffff'fff8ULL, 0xa1);
    CHECK(Walk(from(1, 0xff0, 0x1000)).count == 2);
}

TEST_CASE("the walker is capped") {
    gMemory.clear();
    for (std::uint64_t i = 0; i < 2 * kMaxFrames; ++i)
        frame(0x1000 + i * 16, 0x1000 + (i + 1) * 16, 0xa000 + i);
    const Walk walk(from(1, 0xff0, 0x1000));
    CHECK(walk.count == kMaxFrames);
    CHECK(walk.stop == WalkStop::Depth);
}

TEST_CASE("memory that is not there is refused, not faulted on") {
    std::uint64_t word = 0x1234, out = 0;
    CHECK(detail::readOwnMemory(reinterpret_cast<std::uint64_t>(&word), &out, sizeof(out)));
    CHECK(out == 0x1234);
    CHECK_FALSE(detail::readOwnMemory(0, &out, sizeof(out)));
    CHECK_FALSE(detail::readOwnMemory(0xffff'ffff'ffff'f000ULL, &out, sizeof(out)));
}

TEST_CASE("the listed images are the loaded ones, each with the id its file has") {
    detail::listImages();
    const Image* own = imageOf(reinterpret_cast<const void*>(&failHere));
    REQUIRE(own != nullptr);
    CHECK(detail::imageAt(8) == nullptr);
    namespace imageid = supple::diagnostics::resolver;
    imageid::FileSource source(programPath());
    REQUIRE(source.ok());
    const auto identities = imageid::identify(source);
    CHECK(std::any_of(identities.begin(), identities.end(),
                      [&](const auto& identity) { return identity.id == hex(own->build); }));
    // Another one: the C library's, which this program is not.
    const Image* other = imageOf(reinterpret_cast<const void*>(&std::fopen));
    if (other && other != own) CHECK(hex(other->build) != hex(own->build));
}

TEST_CASE("a crash records the failing stack as modules and offsets") {
    Recording recording;
    REQUIRE(detail::beginCrash());
    CHECK(callsFailHere());
    detail::endCrash();
    const auto record = recording.disk.read();
    const CrashRecord& crash = record->crash;
    CHECK(crash.begin == kCrashMagic);
    CHECK(crash.end == kCrashMagic);
    CHECK(crash.cause == CrashCause::Signal);
    CHECK(crash.code == 11);
    CHECK(crash.registers == 1);
    REQUIRE(crash.frameCount >= 3);
    CHECK(isIn(crash.frames[0], &failHere));
    CHECK(isIn(crash.frames[1], &callsFailHere));
    REQUIRE(crash.moduleCount >= 1);
    const Image* own = imageOf(reinterpret_cast<const void*>(&failHere));
    CHECK(hex(crash.modules[crash.frames[0].module]) == hex(own->build));
    for (std::uint32_t i = 0; i < crash.frameCount; ++i) {
        CHECK(crash.frames[i].module >= -1);
        CHECK(crash.frames[i].module < static_cast<std::int32_t>(crash.moduleCount));
        // No address: an offset is less than the image is long.
        if (crash.frames[i].module == crash.frames[0].module)
            CHECK(crash.frames[i].offset <= own->end - own->bias);
    }
    CHECK(crash.threadCount >= 1);
    CHECK(crash.commandCount == 0);
}

// Every thread is inside an entry of an instance of its own when one of them fails. One is not
// registered, as the audio driver's callback thread is not; one is inside two, the inner one of
// another instance; and what the failing thread left open further down its stack is not on it.
TEST_CASE("a crash records what every registered thread was inside") {
    Recording recording;
    std::uint32_t cells[5];
    for (auto& cell : cells) cell = acquireCell();
    const auto [render, live, outer, inner, stranger] =
        std::tuple(cells[0], cells[1], cells[2], cells[3], cells[4]);
    std::atomic<unsigned> parked{0};
    std::atomic<bool> release{false};
    const auto park = [&] {
        parked.fetch_add(1);
        testing::waitFor([&] { return release.load(); }, "the crash to be recorded");
    };
    std::thread liveThread([&] {
        (void)registerThread(ThreadRole::AudioLive, 2);
        AudioScope scope(live, Entry::Reset);
        park();
    });
    struct Nested {
        [[gnu::noinline]] static void run(std::uint32_t cell, const std::function<void()>& then) {
            MainScope scope(cell, Entry::LibraryOpen);
            then();
            gAfterCall.fetch_add(1);
        }
    };
    std::thread nestedThread([&] {
        (void)registerThread(ThreadRole::AudioBackground, 1);
        MainScope scope(outer, Entry::State);
        Nested::run(inner, park);
    });
    std::thread strangerThread([&] {
        MainScope scope(stranger, Entry::Gui);
        park();
    });
    testing::waitFor([&] { return parked.load() == 3; }, "the threads to park");
    std::thread failing([&] {
        (void)registerThread(ThreadRole::AudioRender);
        AudioScope scope(render, Entry::Process);
        REQUIRE(detail::beginCrash());
        CHECK(callsFailHere());
        detail::endCrash();
    });
    failing.join();
    release.store(true);
    for (auto* thread : {&liveThread, &nestedThread, &strangerThread}) thread->join();
    const auto record = recording.disk.read();
    const CrashRecord& crash = record->crash;
    REQUIRE(crash.threadCount >= 3);
    CHECK(crash.threads[0].role == ThreadRole::AudioRender);
    CHECK(crash.threads[0].entry == Entry::Process);
    CHECK(crash.threads[0].cell == render);
    const auto thread = [&](ThreadRole role) {
        const auto* end = crash.threads + crash.threadCount;
        const auto* found =
            std::find_if(crash.threads + 1, end, [&](const auto& t) { return t.role == role; });
        REQUIRE(found != end);
        return *found;
    };
    CHECK(thread(ThreadRole::AudioLive).entry == Entry::Reset);
    CHECK(thread(ThreadRole::AudioLive).ordinal == 2);
    CHECK(thread(ThreadRole::AudioLive).cell == live);
    CHECK(thread(ThreadRole::AudioBackground).entry == Entry::LibraryOpen);
    CHECK(thread(ThreadRole::AudioBackground).cell == inner);
    CHECK(crash.entriesUnplaced == 1);  // the stranger's
    for (const auto cell : cells) releaseCell(cell);
}

TEST_CASE("a thread that fails while another is recorded waits for it") {
    detail::resetCrashForTests();
    REQUIRE(detail::beginCrash());
    CHECK_FALSE(detail::beginCrash());  // the first one again, from inside its handler: no wait
    std::atomic<bool> asked{false}, returned{false};
    bool first = true;
    std::thread second([&] {
        asked.store(true);
        first = detail::beginCrash();
        returned.store(true);
    });
    testing::waitFor([&] { return asked.load(); }, "the second thread");
    detail::endCrash();
    second.join();
    CHECK_FALSE(first);
    // And one that comes after the end does not wait at all.
    std::thread([&] { first = detail::beginCrash(); }).join();
    CHECK_FALSE(first);
    detail::resetCrashForTests();
}

#if !defined(_WIN32)
// ---- Children that really fail --------------------------------------------------------------

namespace {
constexpr int kSkip = 77, kNoFault = 80;

[[gnu::noinline]] void failReally() {
    *static_cast<volatile int*>(nullptr) = 1;
    gAfterCall.fetch_add(1);
}

// A child with the handlers in and `disk` as its run file. The signals doctest handles are put
// back to their defaults first, since the handlers go in only over a default action. SIGALRM
// ends a child that hangs.
template <class Body>
int runChild(const testing::RunFileOnDisk& disk, Body body) {
    const pid_t pid = ::fork();
    REQUIRE(pid >= 0);
    if (pid == 0) {
        for (const int s : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT}) ::signal(s, SIG_DFL);
        ::alarm(60);
        detail::resetCrashForTests();
        (void)registerThread(ThreadRole::BridgeControl);
        if (!installCrashHandlers(CrashHandlers::Bridge)) ::_exit(kSkip);
        setRunFile(disk.file());
        body();
        ::_exit(kNoFault);
    }
    int status = 0;
    REQUIRE(::waitpid(pid, &status, 0) == pid);
    return status;
}
bool skipped(int status) {
    if (!WIFEXITED(status) || WEXITSTATUS(status) != kSkip) return false;
    MESSAGE("no handler here (a sanitizer owns the signals): skipped");
    return true;
}

#if defined(__linux__)
// Ends the process on any system call but those the handler may make: no memory, no lock
// (futex), one write to the open file.
bool restrictSystemCalls() {
    static const unsigned allowed[] = {SYS_process_vm_readv, SYS_getpid,       SYS_gettid,
                                       SYS_pwrite64,         SYS_rt_sigaction, SYS_rt_sigprocmask,
                                       SYS_tgkill,           SYS_tkill,        SYS_kill,
                                       SYS_exit_group,       SYS_exit,         SYS_rt_sigreturn};
#if defined(__x86_64__)
    constexpr unsigned arch = AUDIT_ARCH_X86_64;
#elif defined(__aarch64__)
    constexpr unsigned arch = AUDIT_ARCH_AARCH64;
#else
    return false;
#endif
    std::vector<sock_filter> program;
    const auto add = [&](sock_filter f) { program.push_back(f); };
    add(BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, arch)));
    add(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, arch, 1, 0));
    add(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS));
    add(BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr)));
    for (const unsigned nr : allowed) {
        add(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, nr, 0, 1));
        add(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW));
    }
    add(BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS));
    sock_fprog fprog{static_cast<unsigned short>(program.size()), program.data()};
    return ::prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0 &&
           ::syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, 0, &fprog) == 0;
}
#endif
}  // namespace

TEST_CASE("a real fault is recorded, and the process still ends by it") {
    const testing::RunFileOnDisk disk;
    const auto cell = acquireCell();
    const int status = runChild(disk, [&] {
        MainScope inside(cell, Entry::Create);
        failReally();
    });
    releaseCell(cell);
    if (skipped(status)) return;
    REQUIRE(WIFSIGNALED(status));
    CHECK((WTERMSIG(status) == SIGSEGV || WTERMSIG(status) == SIGBUS));
    const CrashRecord crash = disk.read()->crash;
    CHECK(crash.begin == kCrashMagic);
    CHECK(crash.end == kCrashMagic);
    CHECK(crash.cause == CrashCause::Signal);
    CHECK(crash.code == static_cast<std::uint32_t>(WTERMSIG(status)));
    REQUIRE(crash.frameCount >= 1);
    CHECK(isIn(crash.frames[0], &failReally));
    CHECK(crash.threads[0].role == ThreadRole::BridgeControl);
    CHECK(crash.threads[0].entry == Entry::Create);
    CHECK(crash.threads[0].cell == cell);
}

#if defined(__linux__)
TEST_CASE("the handler makes only the system calls an async-signal-safe one may") {
    const testing::RunFileOnDisk disk;
    const int status = runChild(disk, [&] {
        if (!restrictSystemCalls()) ::_exit(kSkip);
        failReally();
    });
    if (skipped(status)) return;
    // A forbidden call would have ended the child with SIGSYS.
    REQUIRE(WIFSIGNALED(status));
    CHECK(WTERMSIG(status) == SIGSEGV);
    CHECK(disk.read()->crash.end == kCrashMagic);
}
#endif

TEST_CASE("abort, a raised signal and std::terminate are recorded too") {
    struct Case {
        const char* name;
        int signal;
        CrashCause cause;
        void (*fail)();
    };
    for (const Case& c :
         {Case{"abort", SIGABRT, CrashCause::Abort, [] { std::abort(); }},
          Case{"raise", SIGFPE, CrashCause::Signal, [] { (void)::raise(SIGFPE); }},
          Case{"terminate", SIGABRT, CrashCause::Terminate, [] { std::terminate(); }}}) {
        CAPTURE(c.name);
        const testing::RunFileOnDisk disk;
        const int status = runChild(disk, c.fail);
        if (skipped(status)) return;
        REQUIRE(WIFSIGNALED(status));
        CHECK(WTERMSIG(status) == c.signal);
        const CrashRecord crash = disk.read()->crash;
        CHECK(crash.end == kCrashMagic);
        CHECK(crash.cause == c.cause);
        CHECK(crash.frameCount >= 2);
    }
}

TEST_CASE("a second thread that fails does not end the process under the first one's record") {
    const testing::RunFileOnDisk disk;
    // The first thread stops at the start of its record until the second one has failed too.
    static std::atomic<bool> held, secondFails;
    held = secondFails = false;
    const int status = runChild(disk, [&] {
        detail::setCrashHoldForTests([]() noexcept {
            held.store(true);
            while (!secondFails.load()) ::usleep(100);
            ::usleep(20'000);  // it is in its handler, or on its way there
        });
        std::thread second([] {
            (void)registerThread(ThreadRole::BridgeAudio, 1);
            while (!held.load()) ::usleep(100);
            secondFails.store(true);
            failReally();
        });
        failReally();
        second.join();
    });
    if (skipped(status)) return;
    REQUIRE(WIFSIGNALED(status));
    const CrashRecord crash = disk.read()->crash;
    CHECK(crash.end == kCrashMagic);
    CHECK(crash.threads[0].role == ThreadRole::BridgeControl);
}
#endif

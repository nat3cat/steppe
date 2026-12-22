// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <signal.h>
#include <sys/mman.h>
#include <unistd.h>

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <exception>

#include "images.h"
#include "sanitized.h"
#include "supple/diagctx/crash.h"
#include "supple/diagctx/table.h"
#if defined(__APPLE__)
// <ucontext.h> is refused without _XOPEN_SOURCE; the struct definitions come from here.
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <pthread.h>
#include <sys/ucontext.h>
#else
#include <sys/uio.h>
#include <ucontext.h>
#endif

namespace supple::diagctx {
namespace {
using detail::Registers;

std::terminate_handler gPriorTerminate = nullptr;

// The signal's default action, delivered again: the process ends with the signal as its
// status, as if nothing had been installed.
[[noreturn]] void reraise(int signal) {
    struct sigaction action{};
    action.sa_handler = SIG_DFL;
    (void)sigemptyset(&action.sa_mask);
    (void)::sigaction(signal, &action, nullptr);
    sigset_t one;
    (void)sigemptyset(&one);
    (void)sigaddset(&one, signal);
    (void)::sigprocmask(SIG_UNBLOCK, &one, nullptr);
    (void)::raise(signal);
    ::_exit(128 + signal);  // only if raising it could not end the process
}

bool registersOf(const void* context, Registers& out) noexcept {
    const auto* state = static_cast<const ucontext_t*>(context);
    if (!state) return false;
#if defined(__APPLE__)
    if (!state->uc_mcontext) return false;
    const auto& thread = state->uc_mcontext->__ss;
#if defined(__aarch64__)
    out.pc = arm_thread_state64_get_pc(thread);
    out.fp = arm_thread_state64_get_fp(thread);
    out.sp = arm_thread_state64_get_sp(thread);
#else
    out.pc = thread.__rip;
    out.fp = thread.__rbp;
    out.sp = thread.__rsp;
#endif
#elif defined(__x86_64__)
    out.pc = static_cast<std::uint64_t>(state->uc_mcontext.gregs[REG_RIP]);
    out.fp = static_cast<std::uint64_t>(state->uc_mcontext.gregs[REG_RBP]);
    out.sp = static_cast<std::uint64_t>(state->uc_mcontext.gregs[REG_RSP]);
#elif defined(__aarch64__)
    out.pc = state->uc_mcontext.pc;
    out.fp = state->uc_mcontext.regs[29];
    out.sp = state->uc_mcontext.sp;
#else
    return false;
#endif
    return true;
}

// The caller of this, from its frame: where the walk starts without a signal's registers.
[[gnu::always_inline]] inline Registers callersRegisters() noexcept {
    const auto frame = reinterpret_cast<std::uintptr_t>(__builtin_frame_address(0));
    Registers here;
    here.pc = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0));
#if defined(__aarch64__)
    here.pc &= 0x0000ffffffffffffULL;
#endif
    here.sp = frame;
    here.fp = *reinterpret_cast<const std::uintptr_t*>(frame);
    return here;
}

[[maybe_unused]] void onFatalSignal(int signal, siginfo_t*, void* context) {
    if (detail::beginCrash()) {
        Registers registers;
        const bool known = registersOf(context, registers);
        // abort() is the program's own decision, not a fault at an instruction.
        const auto cause = signal == SIGABRT ? CrashCause::Abort : CrashCause::Signal;
        (void)detail::recordCrash(cause, static_cast<std::uint32_t>(signal),
                                  known ? &registers : nullptr, callersRegisters());
        detail::endCrash();
    }
    reraise(signal);
}

[[noreturn, gnu::noinline]] void onTerminate() noexcept {
    if (detail::beginCrash()) {
        (void)detail::recordCrash(CrashCause::Terminate, 0, nullptr, callersRegisters());
        detail::endCrash();
        // The program's own handler runs as it would have.
        if (gPriorTerminate) gPriorTerminate();
    }
    std::abort();
}

// The alternate signal stack of a registered thread, without which a stack overflow would
// find no stack to run the handler on.
struct SignalStack {
    static constexpr std::size_t kBytes = 64 * 1024;
    void* memory = nullptr;
    std::size_t bytes = 0;
    stack_t previous{};
    SignalStack() noexcept {
        if (::sigaltstack(nullptr, &previous) != 0 || !(previous.ss_flags & SS_DISABLE)) return;
        const auto page = static_cast<std::size_t>(::sysconf(_SC_PAGESIZE));
        void* mapped =
            ::mmap(nullptr, kBytes + 2 * page, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (mapped == MAP_FAILED) return;
        memory = mapped;
        bytes = kBytes + 2 * page;
        auto* stack = static_cast<char*>(memory) + page;
        if (::mprotect(stack, kBytes, PROT_READ | PROT_WRITE) != 0) return;
        std::memset(stack, 0, kBytes);  // the pages are there before a fault needs them
        stack_t replacement{};
        replacement.ss_sp = stack;
        replacement.ss_size = kBytes;
        (void)::sigaltstack(&replacement, nullptr);
    }
    ~SignalStack() {
        // While ours may still be the one in force it stays mapped: the kernel answers a
        // signal it cannot push a frame for with a SIGILL no handler sees. 64 KiB at the end
        // of a thread are the smaller loss.
        if (memory && ::sigaltstack(&previous, nullptr) == 0) (void)::munmap(memory, bytes);
    }
    SignalStack(const SignalStack&) = delete;
    SignalStack& operator=(const SignalStack&) = delete;
};
void onThreadRegistered() noexcept { thread_local const SignalStack stack; }

}  // namespace

bool installCrashHandlers(CrashHandlers) noexcept {
    detail::listImages();
    if (kSanitized) return false;
    setThreadHook(&onThreadRegistered);
    onThreadRegistered();
    bool installed = false;
    for (const int signal : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT}) {
        struct sigaction prior{}, action{};
        if (::sigaction(signal, nullptr, &prior) != 0 || prior.sa_handler != SIG_DFL) continue;
        action.sa_sigaction = onFatalSignal;
        // Not reset when it runs: a second thread's fault must reach the handler, and wait
        // there, while the first one's is recorded. A fault inside the handler finds the
        // signal blocked, which the kernel answers by ending the process.
        action.sa_flags = SA_SIGINFO | SA_ONSTACK;
        (void)sigemptyset(&action.sa_mask);
        installed |= ::sigaction(signal, &action, nullptr) == 0;
    }
    if (installed) gPriorTerminate = std::set_terminate(onTerminate);
    return installed;
}

bool writeRun(RunFile file, std::size_t offset, const void* data, std::size_t bytes) noexcept {
    return file >= 0 && ::pwrite(static_cast<int>(file), data, bytes, static_cast<off_t>(offset)) ==
                            static_cast<ssize_t>(bytes);
}

namespace detail {
#if defined(__APPLE__)
bool readOwnMemory(std::uint64_t address, void* out, std::size_t bytes) noexcept {
    mach_vm_size_t got = 0;
    return mach_vm_read_overwrite(mach_task_self(), address, bytes,
                                  reinterpret_cast<mach_vm_address_t>(out), &got) == KERN_SUCCESS &&
           got == bytes;
}
std::uint64_t stackEnd(std::uint64_t) noexcept {
    return reinterpret_cast<std::uint64_t>(::pthread_get_stackaddr_np(::pthread_self()));
}
#else
bool readOwnMemory(std::uint64_t address, void* out, std::size_t bytes) noexcept {
    iovec local{out, bytes};
    iovec remote{reinterpret_cast<void*>(static_cast<std::uintptr_t>(address)), bytes};
    return ::process_vm_readv(::getpid(), &local, 1, &remote, 1, 0) == static_cast<ssize_t>(bytes);
}
std::uint64_t stackEnd(std::uint64_t sp) noexcept {
    // The system will not say without allocating, so the pages above are tried: a guard page
    // that cannot be read, or a hole, lies between one thread's stack and the next.
    constexpr std::uint64_t kPage = 4096, kMost = 16 * 1024 * 1024;
    std::uint64_t end = sp / kPage * kPage + kPage;
    char byte;
    while (end - sp < kMost && readOwnMemory(end, &byte, 1)) end += kPage;
    return end;
}
#endif

std::uint32_t walkStack(const Registers& from, std::uint64_t (&out)[kMaxFrames],
                        WalkStop& stop) noexcept {
    return walkFramePointers(&readOwnMemory, from, out, stop);
}
}  // namespace detail

}  // namespace supple::diagctx

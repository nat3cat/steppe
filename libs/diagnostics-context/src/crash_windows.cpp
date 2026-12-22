// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <csignal>
#include <cstdlib>
#include <exception>

#include "images.h"
#include "sanitized.h"
#include "supple/diagctx/crash.h"
#include "supple/diagctx/table.h"

// A handler here runs in ordinary thread context, not a signal's, but keeps the same rule:
// static storage, system calls and arithmetic, so that a heap or a lock the failing thread
// held cannot stop it.
namespace supple::diagctx {
namespace {
using detail::Registers;

CrashHandlers gKind = CrashHandlers::Application;
LPTOP_LEVEL_EXCEPTION_FILTER gPriorFilter = nullptr;
std::terminate_handler gPriorTerminate = nullptr;
std::atomic<bool> gInstalled{false};
// The code the MSVC runtime gives an escaping C++ exception: the runtime's own filter (the
// prior one) turns it into std::terminate, whose handler records it.
constexpr DWORD kCppExceptionCode = 0xE06D7363;
constexpr UINT kFailFast = 0xC0000409u;  // STATUS_FAIL_FAST_EXCEPTION, fatal by its severity
constexpr ULONG kHandlerStack = 64 * 1024;

Registers registersOf(const CONTEXT& context) noexcept {
    Registers out;
    out.native = &context;
#if defined(_M_X64) || defined(__x86_64__)
    out.pc = context.Rip;
    out.fp = context.Rbp;
    out.sp = context.Rsp;
#elif defined(_M_ARM64)
    out.pc = context.Pc;
    out.fp = context.Fp;
    out.sp = context.Sp;
#endif
    return out;
}

// `context` null: the failure has no registers of its own.
void record(CrashCause cause, DWORD code, const CONTEXT* context) noexcept {
    if (!detail::beginCrash()) return;
    CONTEXT here{};
    RtlCaptureContext(&here);
    const Registers own = context ? registersOf(*context) : Registers{};
    (void)detail::recordCrash(cause, code, context ? &own : nullptr, registersOf(here));
    detail::endCrash();
}

LONG WINAPI lastChance(EXCEPTION_POINTERS* exception) {
    LONG chained = EXCEPTION_CONTINUE_SEARCH;
    bool asked = false;
    if (exception && exception->ExceptionRecord &&
        exception->ExceptionRecord->ExceptionCode == kCppExceptionCode && gPriorFilter) {
        // Does not come back for a real C++ exception. If it does, somebody else raised the
        // number and nobody handles it.
        chained = gPriorFilter(exception);
        asked = true;
    }
    record(CrashCause::Exception,
           exception && exception->ExceptionRecord ? exception->ExceptionRecord->ExceptionCode : 0,
           exception ? exception->ContextRecord : nullptr);
    if (!asked && gPriorFilter) chained = gPriorFilter(exception);
    // The fault stays fatal: a chained filter that asks to resume it is refused.
    return chained == EXCEPTION_CONTINUE_EXECUTION ? EXCEPTION_CONTINUE_SEARCH : chained;
}

void onAbort(int) {
    // The status abort() ends a process with, not the runtime's own number for the signal: every
    // code of a Windows report is an NT status.
    record(CrashCause::Abort, kFailFast, nullptr);
    if (gKind == CrashHandlers::Bridge) TerminateProcess(GetCurrentProcess(), kFailFast);
    // The application's abort goes on to the system's own report.
}

// A bridge's SIGSEGV, SIGILL and SIGFPE, which the C runtime delivers from two places.
// `raise()` calls the handler with the thread's exception pointers cleared; without a handler
// it would end the process with exit code 3, which the host could not read as a crash. The
// runtime's filter around `main` and the threads it started calls it for a hardware fault,
// with the pointers set, and would then resume the faulting code. So the handler never
// returns: the process ends with the status the fault itself has.
// `__pxcptinfoptrs()` gives the address of those pointers. The runtime's headers have it, the
// Windows SDK's do not, so it is found by name while cold.
using ExceptionPointersOfThread = void** (*)();
ExceptionPointersOfThread gExceptionPointers = nullptr;
ExceptionPointersOfThread findExceptionPointers() noexcept {
    for (const wchar_t* name : {L"ucrtbased.dll", L"ucrtbase.dll"})
        if (const HMODULE runtime = GetModuleHandleW(name))
            if (void* found = reinterpret_cast<void*>(GetProcAddress(runtime, "__pxcptinfoptrs")))
                return reinterpret_cast<ExceptionPointersOfThread>(found);
    return nullptr;
}

void onFaultSignal(int signal) {
    const auto* exception = static_cast<const EXCEPTION_POINTERS*>(*gExceptionPointers());
    DWORD status = signal == SIGILL   ? 0xC000001Du   // STATUS_ILLEGAL_INSTRUCTION
                   : signal == SIGFPE ? 0xC0000094u   // STATUS_INTEGER_DIVIDE_BY_ZERO
                                      : 0xC0000005u;  // STATUS_ACCESS_VIOLATION
    const CONTEXT* context = nullptr;
    if (exception && exception->ContextRecord && exception->ExceptionRecord) {
        context = exception->ContextRecord;
        status = exception->ExceptionRecord->ExceptionCode;
    }
    record(CrashCause::Exception, status, context);
    TerminateProcess(GetCurrentProcess(), status);
}

[[noreturn]] void onTerminate() noexcept {
    record(CrashCause::Terminate, 0, nullptr);
    if (gPriorTerminate) gPriorTerminate();
    std::abort();
}

// The runtime keeps the terminate handler and those three signals' actions per thread, and
// the room a handler has after a stack overflow is the thread's too.
void onThreadRegistered() noexcept {
    ULONG bytes = kHandlerStack;
    (void)SetThreadStackGuarantee(&bytes);
    if (!gInstalled.load(std::memory_order_acquire)) return;
    (void)std::set_terminate(onTerminate);
    if (!gExceptionPointers) return;
    for (const int signal : {SIGSEGV, SIGILL, SIGFPE}) (void)std::signal(signal, onFaultSignal);
}

}  // namespace

bool installCrashHandlers(CrashHandlers kind) noexcept {
    detail::listImages();
    if (kSanitized) return false;
    gKind = kind;
    if (kind == CrashHandlers::Bridge) gExceptionPointers = findExceptionPointers();
    // The runtime's startup has set a filter of its own, which is chained.
    gPriorFilter = SetUnhandledExceptionFilter(lastChance);
    (void)std::signal(SIGABRT, onAbort);
    gPriorTerminate = std::set_terminate(onTerminate);
    gInstalled.store(true, std::memory_order_release);
    setThreadHook(&onThreadRegistered);
    onThreadRegistered();
    return true;
}

bool writeRun(RunFile file, std::size_t offset, const void* data, std::size_t bytes) noexcept {
    if (file == -1) return false;
    OVERLAPPED at{};
    at.Offset = static_cast<DWORD>(offset);
    DWORD written = 0;
    return WriteFile(reinterpret_cast<HANDLE>(file), data, static_cast<DWORD>(bytes), &written,
                     &at) != FALSE &&
           written == bytes;
}

namespace detail {
bool readOwnMemory(std::uint64_t address, void* out, std::size_t bytes) noexcept {
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(),
                             reinterpret_cast<LPCVOID>(static_cast<std::uintptr_t>(address)), out,
                             bytes, &got) != FALSE &&
           got == bytes;
}

std::uint64_t stackEnd(std::uint64_t) noexcept {
    ULONG_PTR low = 0, high = 0;
    GetCurrentThreadStackLimits(&low, &high);
    return high;
}

std::uint32_t walkStack(const Registers& from, std::uint64_t (&out)[kMaxFrames],
                        WalkStop& stop) noexcept {
    std::uint32_t count = 0;
    out[count++] = from.pc;
    stop = WalkStop::End;
#if defined(_M_X64) || defined(__x86_64__)
    // x64 code keeps no frame-pointer chain: the system unwinds by each function's own table.
    static CONTEXT context;
    context = *static_cast<const CONTEXT*>(from.native);
    ULONG_PTR low = 0, high = 0;
    GetCurrentThreadStackLimits(&low, &high);
    DWORD64 below = 0;
    for (;;) {
        // The unwinder reads the frame at the stack pointer, which must be on the stack.
        if (count == kMaxFrames) {
            stop = WalkStop::Depth;
            break;
        }
        if (context.Rsp % 8 != 0 || context.Rsp < low || context.Rsp + 16 > high) {
            stop = WalkStop::BadFramePointer;
            break;
        }
        if (context.Rsp <= below) {
            stop = WalkStop::Cycle;
            break;
        }
        below = context.Rsp;
        DWORD64 base = 0;
        if (PRUNTIME_FUNCTION entry = RtlLookupFunctionEntry(context.Rip, &base, nullptr)) {
            PVOID data = nullptr;
            DWORD64 establisher = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, context.Rip, entry, &context, &data,
                             &establisher, nullptr);
        } else {
            // A leaf function, or a call to nowhere: the return address is at the stack pointer.
            context.Rip = *reinterpret_cast<const DWORD64*>(context.Rsp);
            context.Rsp += 8;
        }
        if (context.Rip == 0) break;
        out[count++] = context.Rip;
    }
#endif
    return count;
}
}  // namespace detail

}  // namespace supple::diagctx

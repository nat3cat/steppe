// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
// A process describes its own crash (ADR-0083): fault handlers fill the static CrashRecord of
// the run (record.h) and write it to the run's open file, then let the process die as it would
// have. Nothing here is read by another process while this one lives.
//
// What a handler runs is async-signal-safe on POSIX and allocation- and lock-free on Windows:
// static storage, system calls, arithmetic and atomic loads of the execution table; every loop
// is bounded by a constant. It reads its stack through the system, which refuses an address
// that a plain read would fault on.
#include <cstdint>

#include "supple/diagctx/record.h"

namespace supple::diagctx {

// Whether this process's crashes were set up to be recorded.
enum class CrashHandlers : std::uint8_t {
    // The application: the end that follows is the system's own, core dump or error report
    // included.
    Application,
    // A bridge: the host reads how it ended, so on Windows the process ends at once with a
    // fatal status, no dialog and no report to wait for, whatever raised the failure.
    Bridge
};
// Cold; once, on the main thread, before any plug-in is loaded. Installs the handlers (POSIX:
// SIGSEGV, SIGBUS, SIGILL, SIGFPE and SIGABRT where the signal still has its default action,
// on an alternate stack for each thread that registers; Windows: the last-chance filter and
// SIGABRT, for a bridge the runtime's SIGSEGV, SIGILL and SIGFPE too; everywhere the terminate
// handler). Each chains to what it replaced. False where nothing was installed: a sanitizer
// owns the signals.
bool installCrashHandlers(CrashHandlers kind) noexcept;

// Cold. The file this run's record goes to, its header already there: the plug-ins announced
// so far are written now, later ones as they come, and a crash by the handlers. -1 stops it.
void setRunFile(RunFile file) noexcept;

namespace detail {
// The failing thread's registers. `native` is Windows' CONTEXT, which its unwinder needs
// whole.
struct Registers {
    std::uint64_t pc = 0, sp = 0, fp = 0;
    const void* native = nullptr;
};
// One crash is recorded per process, by the first thread that fails. A thread that fails while
// it is being recorded waits for that, for a second at most, before it lets the process die:
// true for the first, who must call endCrash; false for the others, after the wait. A failure
// inside the first one's own handler does not wait for itself.
bool beginCrash() noexcept;
void endCrash() noexcept;
// Fills the record from `registers` and the execution table, and writes it. `registers` null:
// the failure has none of its own (terminate, abort), and the caller's are given in `here`.
// Whether it was written.
bool recordCrash(CrashCause cause, std::uint32_t code, const Registers* registers,
                 const Registers& here) noexcept;
const CrashRecord& crashRecord() noexcept;  // what recordCrash filled
void setCrashFile(RunFile file) noexcept;   // what setRunFile gives the handlers
// Tests: forgets the claim, so the handlers' parts can run again in one process.
void resetCrashForTests() noexcept;
// Tests: called by the first thread once it has claimed the crash.
void setCrashHoldForTests(void (*hold)() noexcept) noexcept;

// ---- What each platform supplies ----------------------------------------------------------

// Reads `bytes` of this process, all or nothing: an address that cannot be read is refused.
// Async-signal-safe.
bool readOwnMemory(std::uint64_t address, void* out, std::size_t bytes) noexcept;
// Follows the calling thread's stack from `from`: code addresses, the exact one first, then
// return addresses. Returns how many it put in `out`.
std::uint32_t walkStack(const Registers& from, std::uint64_t (&out)[kMaxFrames],
                        WalkStop& stop) noexcept;
// The frame-pointer chain, over an injected reader: what walkStack is on POSIX.
using MemoryReader = bool (*)(std::uint64_t address, void* out, std::size_t bytes) noexcept;
std::uint32_t walkFramePointers(MemoryReader read, const Registers& from,
                                std::uint64_t (&out)[kMaxFrames], WalkStop& stop) noexcept;
// The end of the calling thread's stack above `sp`, for a thread that registered none.
std::uint64_t stackEnd(std::uint64_t sp) noexcept;
}  // namespace detail

}  // namespace supple::diagctx

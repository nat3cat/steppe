#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#if defined(__linux__)
#include <cstdlib>

namespace {
// The plug-in scans and peaks of the tests stay out of the caches of whoever runs them. (macOS and
// Windows have no variable for the cache alone.)
[[maybe_unused]] const int kOwnCache = setenv("XDG_CACHE_HOME", SUPPLE_TEST_CACHE, 1);
}  // namespace
#elif defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// (After it: this one needs its types.)
#include <dbghelp.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>

namespace {
// Doctest names the test that crashed, no more. The machine that ran it is gone by the time
// somebody reads the log, so the log also says where in the code it was.
struct Crash {
    HANDLE thread;
    CONTEXT context;
};

DWORD WINAPI writeTrace(void* of) {
    auto& crash = *static_cast<Crash*>(of);
    CONTEXT& at = crash.context;
    const HANDLE process = GetCurrentProcess();
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_DEFERRED_LOADS | SYMOPT_UNDNAME);
    SymInitialize(process, nullptr, TRUE);
    STACKFRAME64 frame{};
    frame.AddrPC.Mode = frame.AddrFrame.Mode = frame.AddrStack.Mode = AddrModeFlat;
#if defined(_M_ARM64)
    constexpr DWORD kMachine = IMAGE_FILE_MACHINE_ARM64;
    frame.AddrPC.Offset = at.Pc;
    frame.AddrFrame.Offset = at.Fp;
    frame.AddrStack.Offset = at.Sp;
#else
    constexpr DWORD kMachine = IMAGE_FILE_MACHINE_AMD64;
    frame.AddrPC.Offset = at.Rip;
    frame.AddrFrame.Offset = at.Rbp;
    frame.AddrStack.Offset = at.Rsp;
#endif
    for (int k = 0; k < 64; ++k) {
        if (!StackWalk64(kMachine, process, crash.thread, &frame, &at, nullptr,
                         SymFunctionTableAccess64, SymGetModuleBase64, nullptr) ||
            frame.AddrPC.Offset == 0)
            break;
        // Every frame but the first returns to behind its call, which may be another line.
        const DWORD64 pc = frame.AddrPC.Offset - (k > 0 ? 1 : 0);
        constexpr ULONG kName = 512;
        alignas(SYMBOL_INFO) char room[sizeof(SYMBOL_INFO) + kName] = {};
        auto* const symbol = reinterpret_cast<SYMBOL_INFO*>(room);
        symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
        symbol->MaxNameLen = kName;
        const bool named = SymFromAddr(process, pc, nullptr, symbol) != FALSE;
        IMAGEHLP_LINE64 line{};
        line.SizeOfStruct = sizeof(line);
        DWORD column = 0;
        const bool lined = SymGetLineFromAddr64(process, pc, &column, &line) != FALSE;
        std::fprintf(stderr, "  %s (%s:%lu)\n", named ? symbol->Name : "?",
                     lined ? line.FileName : "?", lined ? line.LineNumber : 0UL);
    }
    std::fflush(stderr);
    return 0;
}

LONG WINAPI onException(EXCEPTION_POINTERS* what) {
    const EXCEPTION_RECORD& record = *what->ExceptionRecord;
    static std::atomic<bool> wrote{false};
    if ((record.ExceptionCode != EXCEPTION_ACCESS_VIOLATION &&
         record.ExceptionCode != EXCEPTION_STACK_OVERFLOW &&
         record.ExceptionCode != EXCEPTION_ILLEGAL_INSTRUCTION) ||
        wrote.exchange(true))
        return EXCEPTION_CONTINUE_SEARCH;
    std::fprintf(stderr, "crash %08lx, at address %p:\n", record.ExceptionCode,
                 record.NumberParameters > 1
                     ? reinterpret_cast<void*>(record.ExceptionInformation[1])
                     : record.ExceptionAddress);
    static Crash crash;  // what is left of an overflown stack may not hold it
    crash.context = *what->ContextRecord;
    crash.thread = OpenThread(THREAD_ALL_ACCESS, FALSE, GetCurrentThreadId());
    if (const HANDLE writer = CreateThread(nullptr, 0, writeTrace, &crash, 0, nullptr)) {
        WaitForSingleObject(writer, 60000);
        CloseHandle(writer);
    }
    if (crash.thread) CloseHandle(crash.thread);
    // Doctest reports it next, and leaves through exit(): what the crash left locked or half done
    // may hold that up until the test's time is over.
    std::atexit([] {
        std::fflush(nullptr);
        std::_Exit(EXIT_FAILURE);
    });
    return EXCEPTION_CONTINUE_SEARCH;
}
[[maybe_unused]] void* const kTraced = AddVectoredExceptionHandler(1, onException);
}  // namespace
#endif

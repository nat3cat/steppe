// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A program under the diagnostics frontend that ends in the way it is told to, for lifecycle.py:
//   <diagnostics folder> <mode> [argument]
// and, with the mode `read`, the reader a later start is: it lists the folder.
#include <supple/cmd/bus.h>

#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>

#include "supple/base/rt.h"
#include "supple/diagctx/inventory.h"
#include "supple/diagctx/record.h"
#include "supple/diagctx/scope.h"
#include "supple/diagctx/table.h"
#include "supple/diagnostics/frontend.h"
#include "supple/diagnostics/reports.h"
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <pthread.h>
#include <sys/resource.h>
#include <unistd.h>

#include <cerrno>
#endif

namespace {

namespace dc = supple::diagctx;

std::atomic<std::uintptr_t> badAddress{0};
// A function of its own in optimized builds too: the reports are read for its name.
[[gnu::noinline]] void actualFault() SUPPLE_RT {
    *reinterpret_cast<volatile int*>(badAddress.load()) = 1;
}

std::atomic<unsigned> depth{0};
#if defined(__clang__)
[[clang::optnone]]
#elif defined(__GNUC__)
[[gnu::optimize("O0")]]
#endif
[[gnu::noinline]] unsigned exhaustStack() {
    volatile char data[8192];
    data[0] = 1;
    const unsigned next = depth.fetch_add(1);
    return next < 1000000 ? exhaustStack() + static_cast<unsigned>(data[0]) : 0;
}

void priorTerminate() {
    std::fputs("prior terminate handler\n", stderr);
    std::_Exit(44);
}

#if defined(_WIN32)
// An earlier handler that deals with the exception, so it never reaches the last-chance
// filter. A vectored handler, not __try: clang-cl rejects the language extension under -Werror.
std::atomic<bool> expectFault{false};
LONG CALLBACK priorHandler(EXCEPTION_POINTERS* info) {
    if (expectFault.load() && info->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION)
        return EXCEPTION_CONTINUE_EXECUTION;
    return EXCEPTION_CONTINUE_SEARCH;
}
int handledFault() {
    void* const handle = AddVectoredExceptionHandler(1, priorHandler);
    if (!handle) return 9;
    expectFault = true;
    RaiseException(EXCEPTION_ACCESS_VIOLATION, 0, 0, nullptr);  // continuable
    expectFault = false;
    RemoveVectoredExceptionHandler(handle);
    return 0;
}
// A top-level filter that was already in place, as the MSVC runtime's always is.
bool filterResumes = false;
LONG WINAPI priorFilter(EXCEPTION_POINTERS*) {
    std::fputs("prior filter ran\n", stderr);
    return filterResumes ? EXCEPTION_CONTINUE_EXECUTION : EXCEPTION_CONTINUE_SEARCH;
}
#else
volatile sig_atomic_t handled = 0;
void priorSignal(int) { handled = 1; }
int handledFault() {
    ::raise(SIGSEGV);
    return handled == 1 ? 0 : 9;
}
#endif

// A thread whose body throws out of it: the exception reaches std::terminate on that thread. A
// std::thread's entry and a raw one differ in how the runtime gets there, and the terminate
// handler is per thread under the MSVC runtime, so both are tried, with and without the thread
// having registered.
void throwOut(bool registered) {
    if (registered) (void)dc::registerThread(dc::ThreadRole::AudioBackground, 1);
    throw std::runtime_error("thread body");
}
#if defined(_WIN32)
DWORD WINAPI rawThreadMain(LPVOID argument) {
    throwOut(argument != nullptr);
    return 0;
}
void runRawThread(bool registered) {
    HANDLE thread =
        CreateThread(nullptr, 0, rawThreadMain, registered ? &registered : nullptr, 0, nullptr);
    if (thread) WaitForSingleObject(thread, INFINITE);
}
#else
void* rawThreadMain(void* argument) {
    throwOut(argument != nullptr);
    return nullptr;
}
void runRawThread(bool registered) {
    pthread_t thread;
    if (::pthread_create(&thread, nullptr, rawThreadMain, registered ? &registered : nullptr) == 0)
        ::pthread_join(thread, nullptr);
}
#endif

// Commands through a real registry and dispatcher: a few run from different origins, then one
// faults inside its handler.
//   commands-real   the faulting command is called directly
//   commands-batch  it is the second step of a batch
//   commands-other  it is run from a helper thread (not the model thread): no entry for it
void runCommands(const std::string& mode) {
    namespace cmd = supple::cmd;
    struct Count {
        int count = 0;
    };
    struct Host : cmd::Host {
        cmd::Context makeContext(const cmd::Origin& origin) override {
            return cmd::Context(origin);
        }
        supple::Result<std::uint64_t> beginTransaction(const cmd::Origin&,
                                                       std::string_view) override {
            return std::uint64_t{1};
        }
        supple::Status commitTransaction(std::uint64_t) override { return {}; }
        supple::Status rollbackTransaction(std::uint64_t) override { return {}; }
        void log(cmd::LogRecord) override {}
        void emit(std::string_view, supple::json::Value) override {}
    };
    const auto count = supple::schema::object<Count>("count")
                           .field("count", &Count::count, supple::schema::integerOf<int>())
                           .build();
    cmd::Registry registry;
    for (const char* name : {"fixture.fine", "fixture.note-secret", "fixture.crash"}) {
        cmd::Command<cmd::NoArgs, Count> command;
        command.name = name;
        command.kind = cmd::Kind::Query;
        command.exposure = cmd::Exposure::Internal;
        command.summary = "A fixture command.";
        command.args = supple::schema::object<cmd::NoArgs>("no_args").build();
        command.result = count;
        const std::string_view which = name;
        command.run = [which](const cmd::NoArgs&, cmd::Context&) -> supple::Result<Count> {
            if (which == "fixture.crash") actualFault();
            return Count{1};
        };
        registry.add(std::move(command));
    }
    Host host;
    cmd::Dispatcher dispatcher(registry, host);
    const auto run = [&dispatcher](const char* name, cmd::Origin::Type type) {
        (void)dispatcher.execute({name, supple::json::Value::object(),
                                  cmd::Origin{type, "client-canary", "agent-canary"}});
    };
    run("fixture.fine", cmd::Origin::Type::Ui);
    run("fixture.no-such-command", cmd::Origin::Type::Mcp);  // unknown: never recorded
    run("fixture.note-secret", cmd::Origin::Type::Lua);
    if (mode == "commands-real") run("fixture.crash", cmd::Origin::Type::Agent);
    if (mode == "commands-batch") {
        auto steps = supple::json::Value::array();
        for (const char* name : {"fixture.fine", "fixture.crash"})
            steps.push_back(supple::json::Value::object(
                {{"command", name}, {"args", supple::json::Value::object()}}));
        auto args =
            supple::json::Value::object({{"label", "canary label"}, {"steps", std::move(steps)}});
        (void)dispatcher.execute(
            {"batch", std::move(args), cmd::Origin{cmd::Origin::Type::Rpc, "", ""}});
    }
    if (mode == "commands-other")
        std::thread([&] { run("fixture.crash", cmd::Origin::Type::Mcp); }).join();
}

// Plug-ins announced as the host does, with strings that must reach the report only bounded and
// clean, then a fault while a thread is inside an entry of one of them.
//   inventory-process      a registered helper thread faults inside `process`
//   inventory-state        the main thread faults inside `state`
//   inventory-constructor  the main thread faults inside `create`, the instance still loading
//   inventory-other        the main thread faults inside `params` while a helper is inside
//                          `process` of the same instance
void runPlugins(const std::string& mode) {
    const auto image = reinterpret_cast<std::uint64_t>(&actualFault);
    const auto describe = [image](dc::InstanceState state, std::uint32_t cell,
                                  std::string_view name) {
        dc::announce(cell, dc::InstanceKind::Clap, dc::InstanceOrigin::Foreign,
                     dc::InstanceMode::InProcess, state, image,
                     {name, std::string(100, 'V'), "1.0\x01\x7f", "com.canary.reverb"});
    };
    // One that came and went: it is listed as destroyed, and its cell is handed out again.
    const auto gone = dc::acquireCell();
    describe(dc::InstanceState::Active, gone, "Retired Canary");
    dc::announceRemove(gone);
    dc::releaseCell(gone);
    const auto cell = dc::acquireCell();
    describe(dc::InstanceState::Loading, cell, "Canary Reverb\x1b[31m");
    if (mode == "inventory-constructor") {
        dc::MainScope scope(cell, dc::Entry::Create);
        actualFault();
    }
    dc::announceState(cell, dc::InstanceState::Inactive);
    dc::announceState(cell, dc::InstanceState::Active);
    if (mode == "inventory-state") {
        dc::MainScope scope(cell, dc::Entry::State);
        actualFault();
    }
    if (mode == "inventory-process")
        std::thread([cell] {
            (void)dc::registerThread(dc::ThreadRole::AudioRender);
            dc::AudioScope scope(cell, dc::Entry::Process);
            actualFault();
        }).join();
    if (mode == "inventory-other") {
        static std::atomic<bool> inside{false};
        std::thread([cell] {
            (void)dc::registerThread(dc::ThreadRole::AudioLive, 1);
            dc::AudioScope scope(cell, dc::Entry::Process);
            inside.store(true);
            for (;;) supple::rt::relax();
        }).detach();
        while (!inside.load()) supple::rt::relax();
        dc::MainScope scope(cell, dc::Entry::Params);
        actualFault();
    }
}

// Bridges that die, as their host tells it: of each status given in turn, with a plug-in named by
// the text before it. Prints whether each leaves a report.
void endBridges(int argc, char** argv) {
    for (int i = 3; i + 1 < argc; i += 2) {
        const auto run = supple::diagnostics::BridgeRun::start();
        if (!run) std::_Exit(3);
        dc::PluginRecord plugin{};
        plugin.ordinal = 1;
        plugin.kind = dc::InstanceKind::Clap;
        plugin.origin = dc::InstanceOrigin::Foreign;
        plugin.mode = dc::InstanceMode::InProcess;
        plugin.state = dc::InstanceState::Active;
        const std::string_view name = argv[i];
        std::copy(name.begin(), name.end(), plugin.text[0]);
        plugin.length[0] = static_cast<std::uint8_t>(name.size());
        (void)dc::writeRun(run->file(), offsetof(dc::RunRecord, plugins), &plugin, sizeof(plugin));
        const auto incident = run->ended(dc::BridgeHow::Signal, std::atoi(argv[i + 1]));
        std::cout << (incident.empty() ? "none" : "report") << std::endl;
    }
}

int body(int argc, char** argv) {
    const std::string mode = argv[2];
    if (mode == "bridges") {
        endBridges(argc, argv);
        return 0;
    }
    if (mode == "normal") return 7;
    if (mode == "negative-return") return -1;
    if (mode == "exit") std::exit(31);  // not the orderly end: main did not return
    if (mode == "hard-exit") std::_Exit(31);
#if !defined(_WIN32)
    if (mode == "fork") {
        // The process ends while a helper it forked, which inherited the open file, lives on.
        const auto helper = ::fork();
        if (helper < 0) return 2;
        if (helper == 0) {
            ::close(STDOUT_FILENO);
            ::close(STDERR_FILENO);
            char release;
            while (::read(STDIN_FILENO, &release, 1) < 0 && errno == EINTR) {
            }
            ::_exit(0);
        }
        std::cout << helper << std::endl;
        std::_Exit(31);
    }
#endif
    if (mode == "abort") std::abort();
    if (mode == "terminate" || mode == "prior-terminate") std::terminate();
    // An exception nobody catches reaches the terminate handler on every platform, and so the
    // program's own handler (on Windows it first meets the top-level filter).
    if (mode == "prior-terminate-throw") throw std::runtime_error("uncaught");
    if (mode == "fault" || mode == "prior-filter") actualFault();
#if defined(_WIN32)
    // A continuable exception whose chained filter asks to resume: the fault must stay fatal, so
    // the code after it must never run.
    if (mode == "prior-filter-resume") {
        RaiseException(0xE0000001, 0, 0, nullptr);
        std::fputs("resumed after the fault\n", stderr);
        return 0;
    }
    // The code of a C++ exception raised by hand, which the prior filter does not turn into
    // std::terminate: nobody handles it, so it is a fault like any other.
    if (mode == "prior-filter-cpp-code")
        RaiseException(0xE06D7363, EXCEPTION_NONCONTINUABLE, 0, nullptr);
    if (mode == "failfast") RaiseFailFastException(nullptr, nullptr, 0);
#endif
    if (mode == "thread-fault")
        std::thread([] {
            (void)dc::registerThread(dc::ThreadRole::Recorder);
            actualFault();
        }).join();
    if (mode == "thread-throw") std::thread([] { throwOut(false); }).join();
    if (mode == "thread-throw-registered") std::thread([] { throwOut(true); }).join();
    if (mode == "raw-thread-throw") runRawThread(false);
    if (mode == "raw-thread-throw-registered") runRawThread(true);
    if (mode.starts_with("commands-")) runCommands(mode);
    if (mode.starts_with("inventory-")) runPlugins(mode);
    if (mode == "stack") return static_cast<int>(exhaustStack());
    if (mode == "concurrent") {
        std::atomic<unsigned> ready{0};
        std::atomic<bool> go{false};
        const auto fault = [&] {
            (void)dc::registerThread(dc::ThreadRole::AudioBackground, 1);
            ++ready;
            while (!go.load()) supple::rt::relax();
            actualFault();
        };
        std::thread a(fault), b(fault);
        while (ready.load() != 2) supple::rt::relax();
        go = true;
        a.join();
        b.join();
    }
    if (mode == "handled") return handledFault();
    if (mode == "killed") {
#if defined(_WIN32)
        TerminateProcess(GetCurrentProcess(), 9);
#else
        ::kill(::getpid(), SIGKILL);
#endif
    }
    if (mode == "teardown") {
        std::atexit([] { std::abort(); });
        return 0;
    }
    if (mode == "echo") {
        // Standard streams are the program's own, byte for byte.
#if defined(_WIN32)
        (void)_setmode(_fileno(stdin), _O_BINARY);
        (void)_setmode(_fileno(stdout), _O_BINARY);
#endif
        if (argc != 4 || std::string(argv[3]) != "argument with spaces \" and slash\\") return 4;
        for (char c; std::cin.get(c);) std::cout << c << std::flush;
        return 0;
    }
    return 2;
}

}  // namespace

int main(int argc, char** argv) {
#if defined(_WIN32)
    SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#else
    rlimit limit{0, 0};
    (void)::setrlimit(RLIMIT_CORE, &limit);
#endif
    if (argc < 3) return 2;
    const std::string_view mode = argv[2];
    if (mode == "read") {
        const auto listing = supple::diagnostics::listReports(argv[1]);
        if (!listing) return 1;
        std::cout << "reports " << listing->reports.size() << " unreported "
                  << listing->unreported.size() << " live " << listing->liveRuns << " ignored "
                  << listing->ignored << std::endl;
        return 0;
    }
#if !defined(_WIN32)
    if (mode == "handled") std::signal(SIGSEGV, priorSignal);
#endif
    if (mode.starts_with("prior-terminate")) std::set_terminate(priorTerminate);
#if defined(_WIN32)
    if (mode.starts_with("prior-filter")) {
        filterResumes = mode == "prior-filter-resume";
        SetUnhandledExceptionFilter(priorFilter);
    }
#endif
    return supple::diagnostics::runFrontend(argc, argv, supple::diagnostics::Role::Fixture, body,
                                            {std::filesystem::path(argv[1])});
}

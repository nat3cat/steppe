// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// <slug>-bridge: hosts isolated fx instances (ADR-0013).
// Started by the host with its end of the control socket on fd 3 (or
// --control-fd N). Main-thread requests arrive on the socket; audio-thread
// commands arrive in per-instance shared memory sent with Activate and run on
// that instance's audio thread. Exits when the host closes the control socket.
// `--scan MODULE` instead reads one plug-in file for the scan (scan_mode.h).
#if defined(_WIN32)
#include <crtdbg.h>
#include <windows.h>
#else
#include <signal.h>
#if defined(__linux__)
#include <sys/prctl.h>
#endif
#endif

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "../src/editor_platform.h"
#include "../src/main_thread_wake.h"
#include "../src/platform.h"
#include "scan_mode.h"
#include "server.h"
#include "supple/diagctx/crash.h"
#include "supple/diagctx/table.h"

using namespace supple;
using namespace supple::host;
using namespace supple::host::bridge;

#if defined(_WIN32)
int bridgeMain(int argc, char** argv) {
#else
int main(int argc, char** argv) {
#endif
    if (auto initialized = initializeEditorPlatform(); !initialized) {
        std::fprintf(stderr, "%s\n", initialized.error().message.c_str());
        return 1;
    }
#if !defined(_WIN32)
    ::signal(SIGPIPE, SIG_IGN);
#if defined(__linux__)
    // As the engine keeps the host (ADR-0084): out of transparent huge pages
    // but where a plug-in advised them (Linux 6.18), or out entirely. A bridge
    // started before the engine did inherits nothing; one that inherited a
    // setting (the host's, or its launcher's stricter one) keeps it. Best
    // effort.
    if (::prctl(PR_GET_THP_DISABLE, 0UL, 0UL, 0UL, 0UL) == 0 &&
        ::prctl(PR_SET_THP_DISABLE, 1UL, 1UL << 1, 0UL, 0UL) != 0)
        (void)::prctl(PR_SET_THP_DISABLE, 1UL, 0UL, 0UL, 0UL);
#endif
#endif
    if (argc == 3 && std::string_view(argv[1]) == "--scan")
        return runScan(platform::pathFromText(argv[2]));
    // The bridge describes its own crash. Before any plug-in is loaded and before the first command
    // is read; the file it writes to comes with KeepRun.
    (void)diagctx::registerThread(diagctx::ThreadRole::BridgeControl);
    (void)diagctx::installCrashHandlers(diagctx::CrashHandlers::Bridge);
    Bridge b;
    for (int i = 1; i + 1 < argc; ++i)
#if defined(_WIN32)
        if (std::string_view(argv[i]) == "--control-handle") {
            const auto handle = reinterpret_cast<HANDLE>(
                static_cast<std::uintptr_t>(std::strtoull(argv[i + 1], nullptr, 10)));
            b.control = std::make_unique<NativeControl>(handle, true);
            b.sock = b.control.get();
        }
#else
        if (std::string_view(argv[i]) == "--control-fd") b.sock = std::atoi(argv[i + 1]);
#endif
#if defined(_WIN32)
    if (!b.sock) return 1;
#endif
    if (!b.wake.waitable().valid()) {
        std::perror("bridge main-thread eventfd");
        return 1;
    }
    std::vector<WaitItem> polled;
    std::vector<std::uint32_t> owners;  // the instance of each editor descriptor
    for (;;) {
#if defined(__APPLE__)
        @autoreleasepool {
#endif
            // Clear the coalesced wake before consuming work: a request made
            // during servicing must schedule another pass. Servicing before every
            // poll also prevents a busy control socket from starving callbacks.
            (void)b.wake.drain();
            for (auto& [id, slot] : b.instances) {
                (void)id;
                std::lock_guard lock(slot->lifecycle);
                (void)slot->instance->serviceMainThread();
                b.collect(*slot);
            }
            if (!b.announce()) break;
            // Timers and descriptors may be registered without an open editor.
            // Host death arrives as control-socket HUP; no periodic probe is needed.
            polled = {{controlWaitable(b.sock), kWaitRead, 0}, {b.wake.waitable(), kWaitRead, 0}};
            owners.assign(2, 0);
            int timeout = -1;
            for (auto& [id, slot] : b.instances) {
                for (const auto& [fd, flags] : slot->instance->watchedFds()) {
                    short events = 0;
                    if (flags & CLAP_POSIX_FD_READ) events |= kWaitRead;
                    if (flags & CLAP_POSIX_FD_WRITE) events |= kWaitWrite;
                    polled.push_back(WaitItem{fd, events, 0});
                    owners.push_back(id);
                }
                timeout = nearestTimeout(timeout, slot->instance->nextTimerMs());
            }
            const int ready = waitEditorEvents(polled, timeout);
            if (ready < 0) {
                if (errno == EINTR) continue;  // rebuild deadlines and service work
                break;
            }
            for (std::size_t i = 2; ready > 0 && i < polled.size(); ++i) {
                if (!polled[i].ready) continue;
                const auto it = b.instances.find(owners[i]);
                if (it == b.instances.end()) continue;
                std::uint32_t flags = 0;
                if (polled[i].ready & kWaitRead) flags |= CLAP_POSIX_FD_READ;
                if (polled[i].ready & kWaitWrite) flags |= CLAP_POSIX_FD_WRITE;
                if (polled[i].ready & (kWaitError | kWaitHangup | kWaitInvalid))
                    flags |= CLAP_POSIX_FD_ERROR;
                std::lock_guard lock(it->second->lifecycle);
                it->second->instance->onFd(polled[i].source.fd(), flags);
            }
            if (polled[0].ready & kWaitInvalid) break;
            if (!(polled[0].ready & (kWaitRead | kWaitHangup | kWaitError))) continue;
            std::uint32_t op = 0;
            std::uint32_t id = 0;
            std::vector<std::uint8_t> payload;
            Resource fd = noResource;
            int descriptorCount = 0;
            if (!recvFrame(b.sock, op, id, payload, &fd, -1, &descriptorCount))
                break;  // the host is gone
            Reader r(payload.data(), payload.size());
            if (!b.handle(static_cast<Op>(op), id, r, fd, descriptorCount)) break;
#if defined(__APPLE__)
        }
#endif
    }
    for (auto& [id, slot] : b.instances) {
        (void)id;
        slot->stopAudio();
        if (slot->instance) slot->instance->closeEditor();
        if (slot->instance && slot->instance->processing()) slot->instance->stopProcessing();
        slot->instance.reset();
        slot->unmap();
    }
    return 0;
}

#if defined(_WIN32)
namespace {
// What a plug-in's abort() ends the process with: a fast-fail's status, at once. The debug
// runtime otherwise shows a dialog nobody answers, and any runtime may wait on error reporting,
// until the host's deadline kills the process and the end is read as the host's. 0xC0000409 is
// STATUS_FAIL_FAST_EXCEPTION, fatal by its severity bits, so the host reads the end as the
// process's own fault. A bridge's crash handlers take its place (diagctx/crash.h).
void endOnAbort(int) { TerminateProcess(GetCurrentProcess(), 0xC0000409u); }
// Nothing the bridge's runtime would ask or report may stop it ending: no dialog from an error,
// an assertion or abort(), no report to wait on. Reaches the runtime the bridge shares with its
// plug-ins (the DLL one); a plug-in with a static runtime has its own abort() and its own state.
void endWithoutAsking() {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    _set_abort_behavior(
        0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);  // if the handler is replaced: _exit(3)
    _set_error_mode(_OUT_TO_STDERR);
#if defined(_DEBUG)
    for (const int kind : {_CRT_WARN, _CRT_ERROR, _CRT_ASSERT}) {
        _CrtSetReportMode(kind, _CRTDBG_MODE_FILE);
        _CrtSetReportFile(kind, _CRTDBG_FILE_STDERR);
    }
#endif
    std::signal(SIGABRT, endOnAbort);
}
}  // namespace
int wmain(int argc, wchar_t** argv) {
    endWithoutAsking();
    std::vector<std::string> text;
    text.reserve(static_cast<std::size_t>(argc));
    for (int i = 0; i < argc; ++i)
        text.push_back(platform::pathText(std::filesystem::path(argv[i])));
    std::vector<char*> utf8;
    for (auto& arg : text) utf8.push_back(arg.data());
    utf8.push_back(nullptr);
    return bridgeMain(argc, utf8.data());
}
#endif

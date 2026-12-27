// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <supple/test/wait.h>
#include <array>
#include <fstream>
#include <iterator>
#include "supple/host/child_process.h"
#if !defined(_WIN32)
#include <signal.h>
#include <sys/wait.h>
#include "../src/child_status.h"
#include "process_pause.h"
#endif
using namespace supple::host;
TEST_CASE("child capture preserves arguments, exit code and bounded output") {
    const std::array<std::string, 5> args{"failure", "space value", "quote\"inside", "trailing\\",
                                          ""};
    auto child = requireValue(ChildProcess::spawn(CHILD_FIXTURE_PATH, args));
    auto output = requireValue(child->collect(supple::test::patientDeadline(), 1024));
    CHECK(output.text == "space value\nquote\"inside\ntrailing\\\n\n");
    CHECK(output.exitCode == 7);
    CHECK_FALSE(output.crashed);
}
TEST_CASE("child stderr is suppressed by default and inherited only when requested") {
    const auto file = std::filesystem::temp_directory_path() /
                      ("supple-child-stderr-" +
                       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    struct Remove {
        std::filesystem::path path;
        ~Remove() {
            std::error_code error;
            std::filesystem::remove(path, error);
        }
    } remove{file};
    for (const std::string inherit : {"0", "1"}) {
        for (const std::string capture : {"0", "1"}) {
            const std::array<std::string, 4> args{"stderr-parent", file.string(), inherit, capture};
            auto child = requireValue(ChildProcess::spawn(CHILD_FIXTURE_PATH, args));
            auto output = requireValue(child->collect(supple::test::patientDeadline(), 32));
            CHECK(output.exitCode == 0);
            CHECK(output.text.empty());
            std::ifstream input(file, std::ios::binary);
            REQUIRE(input);
            const std::string diagnostic((std::istreambuf_iterator<char>(input)), {});
            CHECK(diagnostic == (inherit == "1" ? "child stderr" : ""));
        }
    }
}
TEST_CASE("child timeout and output overflow are structured and clean up the child") {
    for (const std::string mode : {"hang", "flood"}) {
        const std::array<std::string, 1> args{mode};
        auto child = requireValue(ChildProcess::spawn(CHILD_FIXTURE_PATH, args));
        // The flood ends at the output limit, so its deadline only has to
        // outlast a slow child start (500 ms and more on a loaded machine).
        auto output =
            requireError(child->collect(std::chrono::steady_clock::now() +
                                            std::chrono::milliseconds(mode == "hang" ? 500 : 30000),
                                        64));
        CHECK(output.code == (mode == "hang" ? "child.timeout" : "child.output_limit"));
        CHECK_FALSE(output.path.empty());
        CHECK_FALSE(output.hint.empty());
    }
    const std::array<std::string, 0> args{};
    auto missing = requireError(ChildProcess::spawn("/nonexistent/supple-child", args));
    CHECK(missing.code == "child.spawn");
}

#if defined(_WIN32)
#include <windows.h>
TEST_CASE("Windows child job terminates descendants retaining stdout") {
    const auto file = std::filesystem::temp_directory_path() /
                      ("supple-child-descendant-" + std::to_string(GetCurrentProcessId()) + ".pid");
    const std::array<std::string, 2> args{"tree", file.string()};
    auto child = ChildProcess::spawn(CHILD_FIXTURE_PATH, args);
    REQUIRE(child);
    DWORD pid = 0;
    supple::test::waitFor(
        "the descendant's number",
        [&] {
            std::ifstream input(file);
            return static_cast<bool>(input >> pid) && input.get() == '\n';
        },
        supple::test::Nap{});
    auto output =
        (*child)->collect(std::chrono::steady_clock::now() + std::chrono::milliseconds(500), 64);
    REQUIRE_FALSE(output);
    CHECK(output.error().code == "child.timeout");
    HANDLE descendant = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    REQUIRE(descendant);
    struct Close {
        HANDLE value;
        ~Close() { CloseHandle(value); }
    } close{descendant};
    child->reset();
    CHECK(WaitForSingleObject(descendant, supple::test::kPatienceMs) == WAIT_OBJECT_0);
    std::error_code ec;
    std::filesystem::remove(file, ec);
}
#endif

#if !defined(_WIN32)
TEST_CASE("a stopped child is alive; only an exit or a killing signal ends it") {
    // On macOS waitid(WEXITED | WNOHANG | WNOWAIT) also returns the record of a stopped child,
    // which must not read as one that died of SIGSTOP. Linux returns that record only when asked
    // (WSTOPPED), so ask, and judge it.
    const std::array<std::string, 1> args{"hang"};
    auto child = requireValue(ChildProcess::spawn(CHILD_FIXTURE_PATH, args));
    const int pid = child->pid();
    REQUIRE(supple::test::pauseProcess(pid));
    siginfo_t stopped{};
    REQUIRE(::waitid(P_PID, static_cast<id_t>(pid), &stopped,
                     WEXITED | WSTOPPED | WNOHANG | WNOWAIT) == 0);
    REQUIRE(stopped.si_pid == pid);
    CHECK(stopped.si_code == CLD_STOPPED);
    CHECK(stopped.si_status == SIGSTOP);
    CHECK_FALSE(supple::host::childEnded(stopped));
    supple::test::resumeProcess(pid);
    REQUIRE(supple::test::killProcess(pid));
    siginfo_t ended{};
    REQUIRE(::waitid(P_PID, static_cast<id_t>(pid), &ended, WEXITED | WNOWAIT) == 0);
    CHECK(ended.si_code == CLD_KILLED);
    CHECK(supple::host::childEnded(ended));
}

TEST_CASE("child control inheritance preserves stdout capture with closed stdio") {
    const std::array<std::string, 1> args{"control-stdio"};
    auto child = requireValue(ChildProcess::spawn(CHILD_FIXTURE_PATH, args));
    auto output = requireValue(child->collect(supple::test::patientDeadline(), 32));
    CHECK(output.exitCode == 0);
    CHECK_FALSE(output.crashed);
}
#endif

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/diagnostics/frontend.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>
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
#include <unistd.h>
#endif

#include "private_files.h"
#include "report.h"
#include "run_file.h"
#include "storage.h"
#include "supple/diagctx/crash.h"
#include "supple/diagctx/scope.h"
#include "supple/diagnostics/reports.h"

namespace supple::diagnostics {

using namespace detail;

namespace {

struct OwnRun {
    std::filesystem::path directory;
    std::optional<OpenRun> run;
    std::atomic<bool> mainReturned{false};
    std::mutex deathsMutex;
    std::vector<std::string> deaths;  // the bridges' that left a report (deathKey)
};
// Never destroyed: the record is kept until the process is gone.
OwnRun& ownRun() {
    static auto* const own = new OwnRun;
    return *own;
}

// A program that is asked to stop (Ctrl-C, a kill without -9, its terminal closing) and does not
// handle that itself ends at once, and has not failed: its file goes with it. A program that
// handles it replaces this, and ends as it does.
#if defined(_WIN32)
BOOL WINAPI askedToStop(DWORD) {
    if (auto& own = ownRun(); own.run) {
        diagctx::setRunFile(-1);
        own.run->remove();
    }
    return FALSE;  // on to the system's own handler, which ends the process
}
void endWhenAsked(Role, const OpenRun&) { (void)SetConsoleCtrlHandler(askedToStop, TRUE); }
#else
char runPath[4096];  // for a signal handler: static, and written before it is installed
void askedToStop(int signal) {
    (void)::unlink(runPath);
    (void)::raise(signal);  // delivered on return, with the default action
}
void endWhenAsked(Role role, const OpenRun& run) {
    const std::string path = run.path().string();
    if (path.size() >= sizeof(runPath)) return;
    std::memcpy(runPath, path.c_str(), path.size() + 1);
    for (const int signal : {SIGHUP, SIGINT, SIGTERM}) {
        // SDL turns the last two into a request to quit, unless somebody has them already.
        if (role == Role::Gui && signal != SIGHUP) continue;
        struct sigaction action{}, before{};
        if (::sigaction(signal, nullptr, &before) != 0 || before.sa_handler != SIG_DFL) continue;
        action.sa_handler = askedToStop;
        action.sa_flags = SA_RESETHAND;
        (void)sigemptyset(&action.sa_mask);
        (void)::sigaction(signal, &action, nullptr);
    }
}
#endif

// Registered before `main` runs, so it runs after what `main` registered: a crash while the
// program takes itself down is still a crash. An exit() from anywhere else is not an orderly
// end, and leaves the file.
void endOwnRun() {
    auto& own = ownRun();
    if (!own.mainReturned.load(std::memory_order_acquire) || !own.run) return;
    diagctx::setRunFile(-1);
    own.run->remove();
}

// Whether a bridge's death leaves a report: not when one like it did, nor past the limit.
bool firstDeath(std::string key) {
    auto& own = ownRun();
    const std::scoped_lock lock(own.deathsMutex);
    if (own.deaths.size() >= kBridgeReportsPerRun ||
        std::find(own.deaths.begin(), own.deaths.end(), key) != own.deaths.end())
        return false;
    own.deaths.push_back(std::move(key));
    return true;
}

diagctx::RunRole runRole(Role role) {
    return role == Role::Gui      ? diagctx::RunRole::Gui
           : role == Role::Engine ? diagctx::RunRole::Engine
                                  : diagctx::RunRole::Fixture;
}

}  // namespace

int runFrontend(int argc, char** argv, Role role, Main main, Options options) {
    (void)diagctx::registerThread(diagctx::ThreadRole::Model);  // commands run on the main thread
    auto& own = ownRun();
    own.directory = options.directory.empty() ? defaultDirectory() : std::move(options.directory);
    if (prepareDirectory(own.directory)) {
        (void)openFolder(own.directory);  // what earlier runs left becomes reports now
        if (auto run = OpenRun::create(own.directory, runRole(role)))
            own.run.emplace(std::move(*run));
    }
    if (!own.run) {
        std::fputs("crash reports are unavailable: the diagnostics folder cannot be used\n",
                   stderr);
        return main(argc, argv);
    }
    (void)diagctx::installCrashHandlers(diagctx::CrashHandlers::Application);
    diagctx::setRunFile(own.run->file());
    endWhenAsked(role, *own.run);
    (void)std::atexit(endOwnRun);
    const int code = main(argc, argv);  // an exception that leaves it is a crash
    own.mainReturned.store(true, std::memory_order_release);
    return code;
}

struct BridgeRun::Kept {
    OpenRun run;
};

BridgeRun::BridgeRun(std::unique_ptr<Kept> kept) noexcept : kept_(std::move(kept)) {}
BridgeRun::~BridgeRun() {
    if (kept_) kept_->run.remove();
}

std::unique_ptr<BridgeRun> BridgeRun::start() noexcept {
    try {
        const auto& own = ownRun();
        if (!own.run) return nullptr;
        auto run = OpenRun::create(own.directory, diagctx::RunRole::Bridge);
        if (!run) return nullptr;
        return std::unique_ptr<BridgeRun>(
            new BridgeRun(std::make_unique<Kept>(Kept{std::move(*run)})));
    } catch (...) {
        return nullptr;
    }
}

diagctx::RunFile BridgeRun::file() const noexcept { return kept_ ? kept_->run.file() : -1; }

std::string BridgeRun::ended(diagctx::BridgeHow how, int status) noexcept {
    if (!kept_) return {};
    try {
        const auto kept = std::move(kept_);
        const bool died = how == diagctx::BridgeHow::Signal || how == diagctx::BridgeHow::Exception;
        diagctx::RunEnd end{};
        end.how = how;
        end.status = status;
        if (!died || !firstDeath(deathKey(kept->run.record().get(), end))) {
            kept->run.remove();
            return {};
        }
        (void)diagctx::writeRun(kept->run.file(), offsetof(diagctx::RunRecord, ended), &end,
                                sizeof(end));
        return kept->run.incident();
    } catch (...) {
        return {};
    }
}

}  // namespace supple::diagnostics

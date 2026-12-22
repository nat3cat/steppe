// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
// A program that leaves a record of itself (ADR-0083): run through runFrontend, it keeps one
// private file while it lives, writes what it was doing there if it crashes, and removes the
// file when it ends well. What a run leaves behind is read with reports.h.
#include <cstddef>
#include <filesystem>
#include <memory>
#include <string>

#include "supple/diagctx/record.h"

namespace supple::diagnostics {

enum class Role : unsigned { Gui = 1, Engine = 2, Fixture = 3 };
using Main = int (*)(int, char**);
struct Options {
    // Test/embedder override; ordinary frontends use localData/slug/diagnostics.
    std::filesystem::path directory;
};
// Runs `main` with the crash handlers installed. The first thing a program does, before any
// other thread exists; `main` runs all the same where no record can be kept.
int runFrontend(int argc, char** argv, Role role, Main main, Options options = {});

// The run of a bridge process, kept by the host that starts it. The host makes the file and
// hands the process a copy of it (diagctx::setRunFile) to describe its plug-ins and its own
// crash in; how the process ended is the host's to say.
class BridgeRun {
  public:
    // Null when this process keeps no record itself, or it cannot be made.
    static std::unique_ptr<BridgeRun> start() noexcept;
    // The bridge was shut down, or killed by the host: nothing stays.
    ~BridgeRun();
    BridgeRun(const BridgeRun&) = delete;
    BridgeRun& operator=(const BridgeRun&) = delete;

    diagctx::RunFile file() const noexcept;
    // The process is gone, and nobody asked it to. Returns the incident of the report that will
    // be made of it, empty when it leaves none: its end was orderly, a bridge with the same
    // plug-ins ended the same way in this run and has a report, or `kBridgeReportsPerRun` have.
    std::string ended(diagctx::BridgeHow how, int status) noexcept;

  private:
    struct Kept;
    explicit BridgeRun(std::unique_ptr<Kept> kept) noexcept;
    std::unique_ptr<Kept> kept_;
};
inline constexpr std::size_t kBridgeReportsPerRun = 3;

}  // namespace supple::diagnostics

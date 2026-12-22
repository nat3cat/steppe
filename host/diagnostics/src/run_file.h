// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
// The file a run keeps while it lives, `<incident>.run` (supple/diagctx/record.h), and what a
// later reader may do with one that nobody keeps any more. A run is alive for as long as a
// process has its file open: POSIX holds a lock with the descriptor, Windows refuses others
// the right to delete the file. Both end with the process, however it ends.
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

#include "supple/base/result.h"
#include "supple/diagctx/record.h"

namespace supple::diagnostics::detail {

// A run's header, in the running build and on this platform.
diagctx::RunHeader runHeader(const std::string& incident, diagctx::RunRole role);

// The record in a run file's bytes, null when they do not begin with a header.
std::unique_ptr<diagctx::RunRecord> recordIn(const std::string& bytes);

// A run file this process keeps.
class OpenRun {
  public:
    // Makes the file, with its header, in a prepared folder (private_files.h). No reader ever
    // sees it without its keeper.
    static Result<OpenRun> create(const std::filesystem::path& root, diagctx::RunRole role);
    // The same under a given id, with a record of the caller's: for samples and tests.
    static Result<OpenRun> create(const std::filesystem::path& root,
                                  const diagctx::RunHeader& header);
    OpenRun(OpenRun&& other) noexcept;
    OpenRun& operator=(OpenRun&&) = delete;
    ~OpenRun();  // lets go of the file, which stays: a run that ended badly

    diagctx::RunFile file() const { return file_; }
    const std::string& incident() const { return incident_; }
    const std::filesystem::path& path() const { return path_; }
    // What it holds by now, null when it cannot be read.
    std::unique_ptr<diagctx::RunRecord> record() const;
    // The run ended well: the file goes, and at no moment is it there without a keeper.
    void remove();

  private:
    OpenRun(diagctx::RunFile file, std::filesystem::path path, std::string incident)
        : file_(file), path_(std::move(path)), incident_(std::move(incident)) {}
    diagctx::RunFile file_;
    std::filesystem::path path_;
    std::string incident_;
};

// A run file nobody keeps any more, held so that no other reader takes it.
class EndedRun {
  public:
    enum class Refused { Gone, Live, NotOurs };
    // The file, or why not: it is not there, its run is alive (or another reader has it just
    // now), or it is not a file of the user's own.
    static std::optional<EndedRun> take(const std::filesystem::path& path, Refused* why = nullptr);
    EndedRun(EndedRun&& other) noexcept;
    EndedRun& operator=(EndedRun&&) = delete;
    ~EndedRun();
    // All of the file, bounded; empty when it cannot be read.
    std::string read() const;
    bool remove();

  private:
    EndedRun(diagctx::RunFile file, std::filesystem::path path)
        : file_(file), path_(std::move(path)) {}
    diagctx::RunFile file_;
    std::filesystem::path path_;
};

}  // namespace supple::diagnostics::detail

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
// A run file of a test's own, given to this process's record and read back from the disk.
#include <doctest/doctest.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>

#include "supple/diagctx/crash.h"
#include "supple/diagctx/record.h"
#if defined(_WIN32)
#include <io.h>
#endif

namespace supple::diagctx::testing {

class RunFileOnDisk {
  public:
    RunFileOnDisk()
        : path_(std::filesystem::temp_directory_path() /
                ("diagctx-" +
                 std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" +
                 std::to_string(currentThreadId()) + ".run")),
          stream_(std::fopen(path_.string().c_str(), "w+b")) {
        REQUIRE(stream_ != nullptr);
#if defined(_WIN32)
        file_ = _get_osfhandle(_fileno(stream_));
#else
        file_ = ::fileno(stream_);
#endif
    }
    ~RunFileOnDisk() {
        setRunFile(-1);
        std::fclose(stream_);
        std::error_code ignored;
        std::filesystem::remove(path_, ignored);
    }
    RunFileOnDisk(const RunFileOnDisk&) = delete;
    RunFileOnDisk& operator=(const RunFileOnDisk&) = delete;
    RunFile file() const { return file_; }
    // What a later reader finds, zeros where nothing was written.
    std::unique_ptr<RunRecord> read() const {
        auto record = std::make_unique<RunRecord>();
        std::FILE* reader = std::fopen(path_.string().c_str(), "rb");
        REQUIRE(reader != nullptr);
        (void)std::fread(record.get(), 1, sizeof(*record), reader);
        std::fclose(reader);
        return record;
    }

  private:
    std::filesystem::path path_;
    std::FILE* stream_;
    RunFile file_ = -1;
};

}  // namespace supple::diagctx::testing

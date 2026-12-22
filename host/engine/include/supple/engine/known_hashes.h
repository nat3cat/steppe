// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <utility>

#include "supple/base/result.h"

namespace supple::engine {

// What tells one state of a file from another without reading it.
struct FileStamp {
    std::uintmax_t size = 0;
    std::filesystem::file_time_type time;
    bool operator==(const FileStamp&) const = default;
    static std::optional<FileStamp> of(const std::filesystem::path& file);
};

// The hashes of files the engine wrote, by path and stamp: the model thread
// need not read a long file again to know it is the same.
class KnownHashes {
  public:
    void remember(const std::filesystem::path& file, const FileStamp& stamp, std::string hash);
    // Read from the file when it is not known, or not as it was.
    Result<std::string> of(const std::filesystem::path& file) const;

  private:
    std::map<std::filesystem::path, std::pair<FileStamp, std::string>> files_;
};

}  // namespace supple::engine

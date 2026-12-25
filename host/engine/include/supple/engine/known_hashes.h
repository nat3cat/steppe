// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>

#include "supple/audio/audio_file.h"
#include "supple/base/result.h"

namespace supple::engine {

// What tells one state of a file from another without reading it.
struct FileStamp {
    std::uintmax_t size = 0;
    std::filesystem::file_time_type time;
    bool operator==(const FileStamp&) const = default;
    static std::optional<FileStamp> of(const std::filesystem::path& file);
};

// The hashes of files the engine wrote or a worker read, by path and stamp: the
// model thread need not read a long file again to know it is the same.
class KnownHashes {
  public:
    // `info`: what audio::inspect said of it, which for some formats reads all of the file too.
    void remember(const std::filesystem::path& file, const FileStamp& stamp, std::string hash,
                  std::optional<audio::FileInfo> info = {});
    // None when it is not known, or not as it was.
    std::optional<std::string> known(const std::filesystem::path& file) const;
    // Read from the file then.
    Result<std::string> of(const std::filesystem::path& file) const;
    Result<audio::FileInfo> inspect(const std::filesystem::path& file) const;

  private:
    struct Known {
        FileStamp stamp;
        std::string hash;
        std::optional<audio::FileInfo> info;
    };
    const Known* find(const std::filesystem::path& file) const;
    std::map<std::filesystem::path, Known> files_;
};

}  // namespace supple::engine

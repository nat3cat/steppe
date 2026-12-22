// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/known_hashes.h"

#include "supple/base/sha256.h"

namespace supple::engine {
namespace fs = std::filesystem;

std::optional<FileStamp> FileStamp::of(const fs::path& file) {
    std::error_code ec;
    FileStamp stamp;
    stamp.size = fs::file_size(file, ec);
    if (ec) return {};
    stamp.time = fs::last_write_time(file, ec);
    if (ec) return {};
    return stamp;
}

void KnownHashes::remember(const fs::path& file, const FileStamp& stamp, std::string hash) {
    files_.insert_or_assign(file.lexically_normal(), std::pair{stamp, std::move(hash)});
}

Result<std::string> KnownHashes::of(const fs::path& file) const {
    const auto known = files_.find(file.lexically_normal());
    if (known != files_.end() && FileStamp::of(file) == known->second.first)
        return known->second.second;
    return sha256File(file);
}

}  // namespace supple::engine

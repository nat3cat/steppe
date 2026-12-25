// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/known_hashes.h"

#include <utility>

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

void KnownHashes::remember(const fs::path& file, const FileStamp& stamp, std::string hash,
                           std::optional<audio::FileInfo> info) {
    files_.insert_or_assign(file.lexically_normal(), Known{stamp, std::move(hash), info});
}

const KnownHashes::Known* KnownHashes::find(const fs::path& file) const {
    const auto known = files_.find(file.lexically_normal());
    return known != files_.end() && FileStamp::of(file) == known->second.stamp ? &known->second
                                                                               : nullptr;
}

std::optional<std::string> KnownHashes::known(const fs::path& file) const {
    const Known* known = find(file);
    return known ? std::optional(known->hash) : std::nullopt;
}

Result<std::string> KnownHashes::of(const fs::path& file) const {
    if (auto hash = known(file)) return std::move(*hash);
    return sha256File(file);
}

Result<audio::FileInfo> KnownHashes::inspect(const fs::path& file) const {
    const Known* known = find(file);
    return known && known->info ? *known->info : audio::inspect(file);
}

}  // namespace supple::engine

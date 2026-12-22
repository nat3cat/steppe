// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "project/pending_folder.h"

#include <algorithm>
#include <chrono>
#include <mutex>
#include <string>
#include <thread>

#include "project/media_files.h"
#include "supple/base/files.h"

namespace supple::engine {
namespace fs = std::filesystem;
namespace {
constexpr std::chrono::hours kLeftFor{24};

// The last job out removes ".pending". Making a folder in there takes two
// steps, and that must not come between them.
std::mutex& shared() {
    static std::mutex mutex;
    return mutex;
}

bool isLock(const fs::path& file) { return file.filename() == detail::kSessionLockName; }

void removeFiles(const fs::path& folder) {
    std::error_code ec;
    for (const auto& entry : listFolder(folder, ec)) {
        std::error_code ignored;
        if (!isLock(entry.path())) fs::remove_all(entry.path(), ignored);
    }
}
}  // namespace

PendingFolder::PendingFolder(const fs::path& mediaDir)
    : folder_(mediaDir / detail::kPendingFolder / uniqueFileTag()) {}

Status PendingFolder::make() {
    if (made_) return {};
    std::error_code ec;
    // Another running copy of the app can still remove it. That takes a
    // moment, and cannot happen once this folder is in there.
    for (int attempt = 0; attempt < 100; ++attempt) {
        if (attempt) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        std::lock_guard lock(shared());
        fs::create_directories(folder_, ec);
        if (!ec) break;
    }
    if (ec)
        return Error("media.write", "cannot make " + folder_.string() + ": " + ec.message(), {},
                     "make the project's media folder writable");
    made_ = true;
    // Without it (a volume that has no locks) the files wait all the same.
    lock_ = detail::SessionLock::tryAcquire(folder_);
    return {};
}

Result<fs::path> PendingFolder::add() {
    SUPPLE_TRY(make());
    return folder_ / std::to_string(++files_);
}

void PendingFolder::clear() {
    if (!made_) return;
    removeFiles(folder_);
    if (lock_) lock_->releaseAndRemove();
    lock_.reset();
    std::error_code ec;
    fs::remove(folder_ / detail::kSessionLockName, ec);
    std::lock_guard lock(shared());
    fs::remove(folder_, ec);
    fs::remove(folder_.parent_path(), ec);  // when no other job's files wait there
    made_ = false;
}

void removeLeftPending(const fs::path& mediaDir) {
    const fs::path pending = mediaDir / detail::kPendingFolder;
    std::error_code ec;
    if (!fs::is_directory(fs::symlink_status(pending, ec))) return;
    for (const auto& entry : listFolder(pending, ec)) {
        const fs::path& folder = entry.path();
        std::error_code failed;
        if (!fs::is_directory(fs::symlink_status(folder, failed))) continue;
        bool locked = false, files = false;
        auto written = fs::last_write_time(folder, failed);
        if (failed) continue;
        for (const auto& file : listFolder(folder, failed)) {
            (isLock(file.path()) ? locked : files) = true;
            std::error_code gone;
            if (const auto at = file.last_write_time(gone); !gone) written = std::max(written, at);
        }
        // A job takes the lock before its first file. With both there and the
        // lock free, nobody is left to finish them.
        if (!(locked && files) && fs::file_time_type::clock::now() - written < kLeftFor) continue;
        auto lock = detail::SessionLock::tryAcquire(folder);
        if (!lock) continue;
        removeFiles(folder);
        lock->releaseAndRemove();
        fs::remove(folder, failed);
    }
    std::lock_guard lock(shared());
    fs::remove(pending, ec);  // when nothing is left in it
}

}  // namespace supple::engine

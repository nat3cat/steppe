// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Where the unfinished files of a job wait, and where a process has names of its own
// for the cached audio it plays (disk/audio_files.cpp).
#pragma once

#include <filesystem>
#include <optional>

#include "app/session_lock.h"
#include "supple/base/result.h"

namespace supple::engine {

// One command's folder in the media folder's ".pending", made for its first
// file: a command that writes none leaves the disk alone. It is locked as an
// unsaved project's folder is (ADR-0078), so what a crash leaves there can be
// told from what a running copy of the app is writing.
class PendingFolder {
  public:
    explicit PendingFolder(const std::filesystem::path& mediaDir);
    PendingFolder(const PendingFolder&) = delete;
    PendingFolder& operator=(const PendingFolder&) = delete;
    ~PendingFolder() { clear(); }

    // Any thread, one at a time. A free path in the folder, for one more file.
    Result<std::filesystem::path> add();
    // Removes the folder with what is still in it.
    void clear();
    // Whether others can tell that it is in use, once it has been made.
    bool locked() const { return lock_.has_value(); }

  private:
    Status make();

    std::filesystem::path folder_;
    std::optional<detail::SessionLock> lock_;
    bool made_ = false;
    int files_ = 0;
};

// Removes what jobs left in `mediaDir` when their process ended early. A
// folder whose lock is held belongs to a running copy of the app and stays. So
// does one that cannot be judged by its lock (there is none, or no file yet)
// until it is a day old, which no job is.
void removeLeftPending(const std::filesystem::path& mediaDir);

}  // namespace supple::engine

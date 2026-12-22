// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>
#include "session_lock.h"
#include "supple/base/result.h"
#include "supple/engine/app_env.h"
#include "supple/schema/schema.h"

namespace supple::engine {
// The folder an unsaved project keeps its media, recordings and autosaves in until its first save
// (ADR-0078). While the project uses it this run holds its lock, so that another run does not take
// it for one left behind. Model thread, except addReader().
class ScratchSession {
  public:
    // Without a `folder` (a headless engine) everything here does nothing. A folder that holds
    // `workdir` is never deleted.
    ScratchSession(std::filesystem::path folder, std::filesystem::path workdir);
    const std::filesystem::path& folder() const { return folder_; }

    void hold();  // makes the folder and takes its lock
    // The unsaved project is given up, and everything in the folder with it.
    void discard();
    // The project was saved: its autosaves and the lock go, and the folder unless files stay.
    void release();
    // From now on the unsaved project is in `folder`, held by `lock` or by the next hold(). The
    // folder before it stays as it is, without a lock.
    void adopt(std::filesystem::path folder, std::optional<detail::SessionLock> lock = {});

    void addReader(ScratchReader reader);
    // Moves the files under <folder>/<media> to `to`, for a first save. They are copied and checked
    // first, then `publish` writes the project, and only then do the originals go; after an error
    // before that nothing has changed. `named` holds the media paths the project uses, absolute or
    // relative to its media folder. A file that cannot be removed is a warning, and is tried again
    // by the next first save from here.
    Status moveMedia(const std::filesystem::path& media, const std::filesystem::path& to,
                     const std::set<std::string>& named, const std::function<Status()>& publish,
                     std::vector<schema::Warning>* warnings);

  private:
    struct Leftover {  // as it was when it could not be removed: one rewritten since is another
        std::filesystem::path file;
        std::uintmax_t size = 0;
        std::filesystem::file_time_type time;
        bool operator==(const Leftover&) const = default;
    };
    Result<std::vector<std::filesystem::path>> filesToMove(
        const std::filesystem::path& from, const std::filesystem::path& to,
        const std::set<std::string>& named) const;
    void removeMoved(const std::filesystem::path& from, const std::filesystem::path& to,
                     const std::vector<std::filesystem::path>& files,
                     std::vector<schema::Warning>* warnings);

    std::filesystem::path folder_, workdir_;
    std::optional<detail::SessionLock> lock_;
    std::vector<Leftover> leftovers_;
    std::mutex readersMutex_;
    std::vector<ScratchReader> readers_;
};
}  // namespace supple::engine

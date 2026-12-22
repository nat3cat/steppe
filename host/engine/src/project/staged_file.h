// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A file outside the media folder's own that a job writes and an edit names.
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>

#include "project/pending_folder.h"

namespace supple::engine {

// The job writes and syncs it under another name, so the model thread only
// renames it, however long it is. Unless placed it goes away with the last
// copy of this object.
class StagedFile {
  public:
    // Any thread. Waits as `temp`, on the volume of `target`.
    static Result<StagedFile> write(const std::filesystem::path& target,
                                    const std::filesystem::path& temp,
                                    std::span<const std::uint8_t> bytes);
    // Any thread. Waits in `folder`, where it is hidden from what reads the media.
    static Result<StagedFile> write(const std::filesystem::path& target,
                                    std::shared_ptr<PendingFolder> folder,
                                    std::span<const std::uint8_t> bytes);
    // Model thread. "file.exists" when something has the name already.
    Status place() const;

  private:
    struct Waiting;
    std::shared_ptr<const Waiting> file_;
};

}  // namespace supple::engine

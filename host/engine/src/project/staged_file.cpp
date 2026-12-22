// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "project/staged_file.h"

#include "supple/base/files.h"

namespace supple::engine {
namespace fs = std::filesystem;

struct StagedFile::Waiting {
    fs::path target, temp;
    std::shared_ptr<PendingFolder> folder;
    ~Waiting() {
        std::error_code ec;
        fs::remove(temp, ec);  // gone already when it was placed
    }
};

Result<StagedFile> StagedFile::write(const fs::path& target, const fs::path& temp,
                                     std::span<const std::uint8_t> bytes) {
    SUPPLE_TRY(writeFileNew(temp, bytes));
    StagedFile file;
    file.file_ = std::shared_ptr<const Waiting>(new Waiting{target, temp, nullptr});
    return file;
}

Result<StagedFile> StagedFile::write(const fs::path& target, std::shared_ptr<PendingFolder> folder,
                                     std::span<const std::uint8_t> bytes) {
    auto temp = folder->add();
    if (!temp) return std::move(temp).error();
    SUPPLE_TRY(writeFileNew(*temp, bytes));
    StagedFile file;
    file.file_ =
        std::shared_ptr<const Waiting>(new Waiting{target, std::move(*temp), std::move(folder)});
    return file;
}

Status StagedFile::place() const {
    SUPPLE_TRY(moveFileNew(file_->temp, file_->target));
    return syncParentDirectories(file_->target);
}

}  // namespace supple::engine

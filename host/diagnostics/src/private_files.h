// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
// Files and folders that belong to the user alone (0600 in 0700, or their Windows ACL): what
// diagnostics writes, and the only ones it reads or removes. A link, another owner's file or
// one that others may read is refused.
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

#include "supple/base/result.h"

namespace supple::diagnostics::detail {

// The folder is there and the user's alone; made when it is not.
Status prepareDirectory(const std::filesystem::path& root);
// It is the user's alone, or not there. Makes nothing.
Status checkDirectory(const std::filesystem::path& root);

// 32 lowercase hex characters from the system's random source: the id of a run and its report.
Result<std::string> newIncident();
bool isIncident(std::string_view text);

// Writes a new file, whole or not at all; one that is there is not replaced. `written`: the
// modification time it gets.
Status privatePublish(const std::filesystem::path& path, const std::string& text,
                      std::optional<std::filesystem::file_time_type> written = std::nullopt);
Result<std::string> privateRead(const std::filesystem::path& path);
// Removal is idempotent for absent files and for files another remover has already
// condemned; ownership/link and other I/O errors fail.
bool privateRemove(const std::filesystem::path& path);
// Classifies a failed open or delete of the file being removed: true when the file is
// already gone or on its way out, so removal counts as done. Windows reports a file whose
// deletion is pending (condemned by another handle that is still open) as
// ERROR_ACCESS_DENIED, the same Win32 code as a real permission refusal, so that code is
// accepted only together with the NT status STATUS_DELETE_PENDING. `ntStatus` is the
// status of the same failed call; without it ERROR_ACCESS_DENIED stays an error.
// Platform independent so every platform tests it; only Windows calls it.
bool removalTargetGone(std::uint32_t win32Error, std::optional<std::uint32_t> ntStatus);

// The file behind an open descriptor (POSIX) or handle (Windows) is the user's alone.
bool ownedFile(std::intptr_t file);
#if defined(_WIN32)
bool privateDirectoryAcl(const std::filesystem::path& path);
// Creates `path` for the user alone and opens it; -1 when it is there or cannot be made.
std::intptr_t createPrivateFile(const std::filesystem::path& path, std::uint32_t access,
                                std::uint32_t share);
#endif

}  // namespace supple::diagnostics::detail

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include "supple/base/result.h"
#include "supple/model/project_file.h"
#include "supple/schema/schema.h"

namespace supple::engine {
// autosave-<n>.json's n, or none for another name.
std::optional<std::uint64_t> autosaveIndex(std::string_view name);
// The numbered autosaves in `folder`, newest first.
std::vector<std::filesystem::path> autosavesIn(const std::filesystem::path& folder);

// An autosave and what it holds.
struct ReadAutosave {
    std::filesystem::path file;
    std::string text;
    model::OpenedProject project;
    std::vector<schema::Warning> warnings;
};
// The first of `files` in `folder` that opens. `unreadable` hears of each before it that does not,
// with its bytes when it could be read at all.
std::optional<ReadAutosave> firstReadable(
    const std::filesystem::path& folder, const std::vector<std::filesystem::path>& files,
    const std::function<void(const std::filesystem::path& file, const Error& why,
                             const std::string* text)>& unreadable = {});

// Writes `bytes` to a file of its own in `folder`: <base><extension>, or <base>-2<extension> and
// so on when that is taken. Whole or absent after a power loss, and never over a file another app
// is writing.
Result<std::filesystem::path> writeCopy(const std::filesystem::path& folder,
                                        const std::string& base, const std::string& extension,
                                        std::span<const std::uint8_t> bytes);
}  // namespace supple::engine

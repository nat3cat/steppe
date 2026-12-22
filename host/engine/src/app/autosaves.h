// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>
#include <vector>

namespace supple::engine {
// autosave-<n>.json's n, or none for another name.
std::optional<std::uint64_t> autosaveIndex(std::string_view name);
// The numbered autosaves in `folder`, newest first.
std::vector<std::filesystem::path> autosavesIn(const std::filesystem::path& folder);
}  // namespace supple::engine

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>

namespace supple::paths {
// Platform directory roots, without the product slug. No directory creation.
// Empty config/data/cache means no user directory is available. Runtime always
// has a temporary-directory fallback. data/cache allowTemporary preserve the
// CLI fallback when no user directory exists. Call only off audio, before workers start.
std::filesystem::path home();
std::filesystem::path config();
std::filesystem::path data(bool allowTemporary = false);
// Non-roaming data, no temporary fallback (ADR-0083).
std::filesystem::path localData();
std::filesystem::path cache(bool allowTemporary = false);
std::filesystem::path runtime();
// The running program's file, as the system names it (links are not resolved);
// empty if the system does not say.
std::filesystem::path executable();

// Compare the last extension (including its dot) with ASCII case folding.
bool extensionIs(const std::filesystem::path& path, std::string_view extension);

// The most bytes of a portable name. File systems take 255, and a number, an
// extension or a temporary file's tag still has to fit behind it.
inline constexpr std::size_t kLongestName = 200;
// Whether `name` can name a file or folder on every platform, with or without
// an extension: at most kLongestName bytes, no / \ : * ? " < > | or control
// characters, no space or dot at either end, and not a Windows device ("con",
// "LPT1.txt").
bool isPortableName(std::string_view name);
// The nearest such name: a character that cannot be in one becomes '-', spaces
// and dots go from both ends, a device name gets a '_', and a name of more than
// `longest` bytes loses its end but not its extension. Never empty.
std::string portableName(std::string_view text, std::size_t longest = kLongestName);

// A folder name for an identifier (a plugin ID) that is safe on every
// platform and distinct for distinct IDs, also where names ignore case: the
// ID with every character but letters, digits, '.', '-' and '_' made '_'
// (at most 100 of them, after a '_' when it would start with '.' or be
// empty), then '-' and the first 8 hex digits of the whole ID's SHA-256.
std::string idFolder(std::string_view id);
// The name earlier versions gave it: the first part alone, untruncated.
// Distinct IDs can share it, so a reader checks whose files it finds there.
// Read, never written.
std::string legacyIdFolder(std::string_view id);
}  // namespace supple::paths

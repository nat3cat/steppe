// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The folders of DSP scripts (ADR-0032), shared by the engine and the sandbox: a
// script is <folder>/<name>/<name>.cpp, and the script player lists a
// plugin for each one in the folders SUPPLE_SCRIPT_LIBRARY names.
#pragma once

#include <filesystem>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace supple::dsp_commands {

// Names `folders` to the script player, the first one first: read in this
// process, and inherited by the scanner and bridge processes started later.
// The folders the environment named when the process started follow them. The
// first is the library: the only one scripts are written to. A folder whose
// path cannot be named (nameable) is left out. Main thread; returns whether
// that changed anything.
bool nameScriptFolders(std::span<const std::filesystem::path> folders);
// Whether the list can hold this path: the character between two is not in it.
#if defined(_WIN32)
inline constexpr char kFolderSeparator = ';';
#else
inline constexpr char kFolderSeparator = ':';
#endif
bool nameable(const std::filesystem::path& folder);
// What was named, without the environment's own. Any thread.
std::vector<std::filesystem::path> scriptFolders();

// The plug-in ids that both the library and one of `others` have a script for,
// with different sources. The library's plays.
std::vector<std::string> changedInLibrary(const std::filesystem::path& library,
                                          std::span<const std::filesystem::path> others);

// Those of the plug-in `ids` that a script in one of `folders` has.
std::set<std::string> idsIn(std::span<const std::filesystem::path> folders,
                            const std::set<std::string>& ids);

}  // namespace supple::dsp_commands

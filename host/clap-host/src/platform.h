// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>
#include "supple/base/result.h"
#include "supple/host/presets.h"
namespace supple::host::platform {
// All paths crossing plugin ABIs are UTF-8.
std::filesystem::path pathFromText(std::string_view text);
std::string pathText(const std::filesystem::path& path);
// The executable image a plug-in path holds: the path itself, except a macOS bundle's
// Contents/MacOS executable (empty when it has none).
std::filesystem::path bundleExecutable(const std::filesystem::path& path);
Result<void*> openLibrary(const std::filesystem::path& path);
void* symbol(void* library, const char* name);
void closeLibrary(void* library);
std::vector<std::filesystem::path> pluginPaths(bool vst3);
// Where a VST3's .vstpreset files are, the user's first; not all need exist. The documentation of
// the VST 3 format names them ("Preset Locations").
std::vector<PresetFolder> presetFolders();
bool executable(const std::filesystem::path& path);
}  // namespace supple::host::platform

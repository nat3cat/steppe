// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: the parts of a plug-in's presets that are read in different processes. A CLAP's
// discovery is its own code, so it runs in a bridge started for it (`--presets`), whose answer
// the host reads.
#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <vector>

#include "supple/host/presets.h"
#include "supple/json/value.h"

namespace supple::host {

// The most presets of one plug-in, files looked at for them, and folders one inside the other.
inline constexpr std::size_t kMaxPresets = 20000;
inline constexpr std::size_t kMaxPresetFiles = 50000;
inline constexpr int kMaxPresetDepth = 16;

// The files below `folder`, sorted, not through links to other folders. False when there are more
// than `most`, deeper ones, or `over()`, asked at each, said to stop: some are missing then.
bool filesBelow(const std::filesystem::path& folder, std::size_t most,
                const std::function<bool()>& over, std::vector<std::filesystem::path>& files);
// The folder of `file` within `folder`, as a group: "Bass/Deep".
std::string groupBelow(const std::filesystem::path& file, const std::filesystem::path& folder);

// What the discovery factory of a CLAP finds for its plug-in `id`, looking no longer than `budget`.
// Loads the module: only in a process made for it.
Result<PresetListing> discoverPresets(const std::filesystem::path& module, const std::string& id,
                                      std::chrono::milliseconds budget);

// How that process answers.
json::Value presetsReply(const Result<PresetListing>& found);
Result<PresetListing> parsePresetsReply(const json::Value& reply, const Error& invalid);

// Whether a .vstpreset file says it is for `info`; reads its header only.
bool vstPresetIsFor(const std::filesystem::path& file, const PluginInfo& info);
// The state of a VST3 as this program keeps it: the component's, then the controller's.
std::vector<std::uint8_t> encodeVst3State(std::span<const std::uint8_t> component,
                                          std::span<const std::uint8_t> controller);

}  // namespace supple::host

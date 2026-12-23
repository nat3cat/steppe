// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <optional>

#include "supple/host/scan.h"
#include "supple/json/json.h"

namespace supple::host {
// Both directories and the module paths are resolved by the scanner.
void omitRetiredCopies(std::vector<std::filesystem::path>& files,
                       const std::filesystem::path& stock, const std::filesystem::path& sessions);

// Internal, used only for trusted modules and the bridge's --scan mode.
Result<std::vector<PluginInfo>> scanModuleInProcess(const std::filesystem::path& module);
json::Value scanReply(const Result<std::vector<PluginInfo>>& result);
Result<std::vector<PluginInfo>> parseScanReply(const json::Value& reply,
                                               const std::filesystem::path& module,
                                               std::optional<bool> vst3Format = {});
}  // namespace supple::host

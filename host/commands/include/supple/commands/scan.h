// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include "supple/host/scan.h"
#include "supple/schema/schema.h"

namespace supple::plugin_commands {
struct ScanReason {
    std::string code, message, path, hint;
    std::optional<std::vector<json::Value>> details;
};

struct ScanFailure {
    std::string module;
    ScanReason reason;
    bool cached = false;
};

struct ScanReport {
    std::vector<ScanFailure> failures;
    std::vector<ScanReason> warnings;
    std::uint64_t cachedModules = 0;
};

struct PluginEntry {
    std::string id, name, vendor, format, version, path;
    bool instrument = false, semantic = false;
    std::vector<std::string> features;
    std::optional<bool> shadowed;
    std::optional<std::string> description;
};
struct PluginList {
    std::vector<PluginEntry> plugins;
    ScanReport scan;
    std::optional<std::string> job;
};

// The engine advertises format, the sandbox version. Only a background
// scan can include a job ID.
enum class Listing { Engine, Scan, Sandbox };
schema::Schema<PluginList> listSchema(Listing);
// `filter`: part of an id, a name or a vendor, in any case.
PluginList pluginList(std::span<const host::PluginInfo>, const host::ScanReport&,
                      std::string_view filter = {});

}  // namespace supple::plugin_commands

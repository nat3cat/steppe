// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The plug-ins a program offers: found on first use and kept with the report of the scan they came
// from, so that a list and its failures always belong together. Main thread.
#pragma once

#include <filesystem>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "supple/host/scan.h"

namespace supple::host {

class Catalogue {
  public:
    // Where to look; empty is defaultSearchPath().
    explicit Catalogue(std::vector<std::filesystem::path> path = {}) : path_(std::move(path)) {}

    // Scans at the first call, and again when asked. After a scan that failed the list before it
    // stands.
    Result<std::span<const PluginInfo>> plugins(Rescan rescan = Rescan::No);
    // Those of the last scan, without scanning.
    std::span<const PluginInfo> known() const;
    // Whether there was one. It may have found nothing.
    bool scanned() const { return plugins_.has_value(); }
    const ScanReport& report() const { return report_; }
    // The outcome of a scan made elsewhere, on a worker.
    void install(std::vector<PluginInfo> plugins, ScanReport report);

  private:
    std::vector<std::filesystem::path> path_;
    std::optional<std::vector<PluginInfo>> plugins_;
    ScanReport report_;
};

// The plug-in with this id, else the first whose id or name it is ignoring ASCII case; null for
// none.
const PluginInfo* findPlugin(std::span<const PluginInfo> plugins, std::string_view idOrName);
// The same; without one, an error `code` that names the closest id.
Result<PluginInfo> requirePlugin(std::span<const PluginInfo> plugins, std::string_view idOrName,
                                 const char* code);

}  // namespace supple::host

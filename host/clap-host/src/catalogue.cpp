// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/host/catalogue.h"

#include <string>
#include <utility>

#include "supple/base/ascii.h"
#include "supple/base/closest.h"

namespace supple::host {

Result<std::span<const PluginInfo>> Catalogue::plugins(Rescan rescan) {
    if (!plugins_ || rescan != Rescan::No) {
        ScanOptions options;
        options.retryFailed = rescan == Rescan::Failed;
        ScanReport report;
        auto found = scan(path_.empty() ? defaultSearchPath() : path_, options, &report);
        if (!found) return std::move(found).error();
        install(std::move(*found), std::move(report));
    }
    return known();
}

std::span<const PluginInfo> Catalogue::known() const {
    return plugins_ ? std::span<const PluginInfo>(*plugins_) : std::span<const PluginInfo>();
}

void Catalogue::install(std::vector<PluginInfo> plugins, ScanReport report) {
    orderCatalogue(plugins);  // the first location on the path wins an id
    plugins_ = std::move(plugins);
    report_ = std::move(report);
}

const PluginInfo* findPlugin(std::span<const PluginInfo> plugins, std::string_view idOrName) {
    for (const auto& p : plugins)
        if (p.id == idOrName) return &p;
    for (const auto& p : plugins)
        if (!p.sessionOnly &&
            (ascii::equalsIgnoreCase(p.id, idOrName) || ascii::equalsIgnoreCase(p.name, idOrName)))
            return &p;
    return nullptr;
}

Result<PluginInfo> requirePlugin(std::span<const PluginInfo> plugins, std::string_view idOrName,
                                 const char* code) {
    if (const auto* found = findPlugin(plugins, idOrName)) return *found;
    std::vector<std::string_view> ids;
    for (const auto& p : plugins)
        if (!p.sessionOnly) ids.push_back(p.id);
    const std::string best = closestMatch(idOrName, ids);
    return Error(
        code, "no plugin \"" + std::string(idOrName) + "\"", {},
        (best.empty() ? std::string() : "did you mean \"" + best + "\"? ") + "see plugin.list");
}

}  // namespace supple::host

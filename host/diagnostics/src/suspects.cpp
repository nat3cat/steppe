// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <algorithm>
#include <system_error>
#include <utility>

#include "storage.h"
#include "supple/diagnostics/reports.h"

namespace supple::diagnostics {

namespace fs = std::filesystem;
using namespace detail;

Result<std::vector<Suspect>> suspects(const fs::path& directory) {
    const auto folder = openFolder(directory);
    if (!folder) return folder.error();
    // Ordered by file time first, so that only the newest few are read.
    std::vector<std::pair<fs::file_time_type, std::string>> newest;
    for (const auto& [incident, path] : folder->reports) {
        std::error_code ec;
        const auto time = fs::last_write_time(path, ec);
        if (!ec) newest.emplace_back(time, incident);
    }
    std::sort(newest.rbegin(), newest.rend());
    std::vector<Suspect> out;
    std::size_t seen = 0;
    for (const auto& [time, incident] : newest) {
        if (seen == kSuspectReports) break;
        const auto& path = folder->reports.at(incident);
        const auto loaded = loadReport(path);
        // A bridged plug-in that died neither names a suspect nor takes a place in the window,
        // even when its report is certain: the application did not close, and the plug-in already
        // runs apart from it.
        if (!loaded || isBridgeReport(loaded->value)) continue;
        ++seen;
        const auto summary = summarise(*loaded, path);
        const bool named =
            summary.attribution == "fault_in_image" || summary.attribution == "active_token";
        if (!named || !summary.culprit || hasMark(folder->root, incident, kSettled)) continue;
        const ReportPlugin& plugin = *summary.culprit;
        if (plugin.format.empty() || plugin.pluginId.empty()) continue;
        // Without a build id the version stands in for it, so two versions are two suspects.
        auto it = std::find_if(out.begin(), out.end(), [&](const Suspect& s) {
            return s.format == plugin.format && s.pluginId == plugin.pluginId &&
                   s.buildId == plugin.buildId &&
                   (!s.buildId.empty() || s.version == plugin.version);
        });
        if (it == out.end()) {
            Suspect s;
            s.format = plugin.format;
            s.pluginId = plugin.pluginId;
            s.buildId = plugin.buildId;
            s.name = plugin.name;
            s.vendor = plugin.vendor;
            s.version = plugin.version;
            s.origin = plugin.origin;
            s.attribution = summary.attribution;
            s.newest = time;
            it = out.insert(out.end(), std::move(s));
        }
        if (summary.attribution == "fault_in_image") it->attribution = "fault_in_image";
        it->incidents.push_back(incident);
        it->incidentTimes.push_back(time);
    }
    return out;
}

Status settle(const std::string& incident, const fs::path& directory) {
    const auto folder = openFolder(directory);
    if (!folder) return folder.error();
    // A settlement is about what a report said: a run without one has nothing to settle.
    const auto it = folder->reports.find(incident);
    if (it == folder->reports.end() || !loadReport(it->second)) return noReport(incident);
    return writeMark(folder->root, incident, kSettled);
}

Status settle(const Suspect& suspect, const fs::path& directory) {
    Status first = okStatus();
    for (const auto& incident : suspect.incidents)
        if (const Status st = settle(incident, directory); !st && first) first = st;
    return first;
}

}  // namespace supple::diagnostics

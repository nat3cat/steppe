// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/diagnostics/reports.h"

#include <algorithm>
#include <cstring>
#include <system_error>

#include "private_files.h"
#include "run_file.h"
#include "storage.h"
#include "supple/base/paths.h"
#include "supple/product.h"

namespace supple::diagnostics {

namespace fs = std::filesystem;
using namespace detail;

namespace {

Error storageFailure() {
    return Error("diagnostics.storage", "local diagnostic storage is unavailable", {},
                 "check permissions in the app local data folder");
}

// The role in a damaged record, as far as it can be read.
std::string roleOfRun(const fs::path& path) {
    const auto bytes = privateRead(path);
    diagctx::RunHeader header{};
    if (!bytes || bytes->size() < sizeof(header)) return {};
    std::memcpy(&header, bytes->data(), sizeof(header));
    if (std::memcmp(header.magic, diagctx::kRunMagic, sizeof(header.magic)) != 0) return {};
    switch (header.role) {
        case diagctx::RunRole::Gui:
            return roleName(Role::Gui);
        case diagctx::RunRole::Engine:
            return roleName(Role::Engine);
        case diagctx::RunRole::Fixture:
            return roleName(Role::Fixture);
        case diagctx::RunRole::Bridge:
            return "bridge";
        case diagctx::RunRole::None:
        case diagctx::RunRole::Count_:
            break;
    }
    return {};
}

// Newest first, the greater incident id first among files of one time.
template <class T, class Time>
void sortByTime(std::vector<T>& items, Time T::* time) {
    std::sort(items.begin(), items.end(), [time](const T& a, const T& b) {
        return a.*time == b.*time ? a.incident > b.incident : a.*time > b.*time;
    });
}

// The report file of one incident whose run is over, or of a run of which none could be made.
// None for anything else, a report this build cannot read included: that is not this build's
// to mark or delete.
std::optional<fs::path> finishedIncident(const Folder& folder, const std::string& incident) {
    if (const auto it = folder.reports.find(incident); it != folder.reports.end())
        return loadReport(it->second) ? std::optional(it->second) : std::nullopt;
    if (const auto it = folder.unreported.find(incident); it != folder.unreported.end())
        return it->second;
    return std::nullopt;
}

Status removeIncident(const fs::path& root, const std::string& incident, const fs::path& path) {
    // The report goes last: while it is there, a deletion that stops half way can be repeated.
    for (const auto& mark : {kSeen, kSettled})
        if (!privateRemove(root / (incident + mark.extension))) return storageFailure();
    return privateRemove(path) ? okStatus() : Status(storageFailure());
}

}  // namespace

fs::path defaultDirectory() {
    const auto data = paths::localData();
    return data.empty() ? fs::path() : data / std::string(product::kSlug) / "diagnostics";
}

Result<ReportListing> listReports(const fs::path& directory) {
    const auto opened = openFolder(directory);
    if (!opened) return opened.error();
    const Folder& folder = *opened;
    ReportListing listing;
    listing.liveRuns = folder.live;
    for (const auto& [incident, path] : folder.reports) {
        const auto loaded = loadReport(path);
        if (!loaded) {
            ++listing.ignored;
            continue;
        }
        auto summary = summarise(*loaded, path);
        summary.acknowledged = hasMark(folder.root, incident, kSeen);
        listing.reports.push_back(std::move(summary));
    }
    for (const auto& [incident, path] : folder.unreported) {
        UnreportedRun run;
        run.incident = incident;
        run.marker = path;
        run.role = roleOfRun(path);
        run.acknowledged = hasMark(folder.root, incident, kSeen);
        std::error_code ec;
        run.started = fs::last_write_time(path, ec);
        listing.unreported.push_back(std::move(run));
    }
    sortByTime(listing.reports, &ReportSummary::written);
    sortByTime(listing.unreported, &UnreportedRun::started);
    return listing;
}

Result<std::string> readReport(const std::string& incident, const fs::path& directory) {
    const auto opened = openFolder(directory);
    if (!opened) return opened.error();
    const Folder& folder = *opened;
    const auto it = folder.reports.find(incident);
    const auto loaded = it != folder.reports.end() ? loadReport(it->second) : std::nullopt;
    if (!loaded) return noReport(incident);
    return json::writeCanonical(loaded->value) + "\n";
}

Status acknowledge(const std::string& incident, const fs::path& directory) {
    const auto opened = openFolder(directory);
    if (!opened) return opened.error();
    const Folder& folder = *opened;
    if (!finishedIncident(folder, incident)) return noReport(incident);
    return writeMark(folder.root, incident, kSeen);
}

Status deleteReport(const std::string& incident, const fs::path& directory) {
    const auto opened = openFolder(directory);
    if (!opened) return opened.error();
    const Folder& folder = *opened;
    const auto path = finishedIncident(folder, incident);
    if (!path) return noReport(incident);
    return removeIncident(folder.root, incident, *path);
}

Result<std::size_t> deleteAllReports(const fs::path& directory) {
    const auto opened = openFolder(directory);
    if (!opened) return opened.error();
    const Folder& folder = *opened;
    std::size_t removed = 0;
    for (const auto* incidents : {&folder.reports, &folder.unreported})
        for (const auto& [incident, path] : *incidents) {
            if (!finishedIncident(folder, incident)) continue;
            SUPPLE_TRY(removeIncident(folder.root, incident, path));
            ++removed;
        }
    return removed;
}

}  // namespace supple::diagnostics

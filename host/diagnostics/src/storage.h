// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
// The diagnostics folder: the runs (`<incident>.run`), their reports (`<incident>.json`) and the
// two marks beside a report (`.ack`, `.settled`). Whoever opens it first makes a report of every
// run that ended badly, so there is no process that has to outlive a crash.
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>

#include "supple/base/result.h"
#include "supple/diagnostics/reports.h"
#include "supple/json/json.h"

namespace supple::diagnostics::detail {

struct Folder {
    std::filesystem::path root;
    std::map<std::string, std::filesystem::path> reports;     // by incident; not yet read
    std::map<std::string, std::filesystem::path> unreported;  // ended runs no report came of
    std::size_t live = 0;
};
// The folder (`{}`: defaultDirectory()) after the runs that ended were made into reports.
// Nothing in it, when it is not there; an error when it is not the user's alone.
Result<Folder> openFolder(const std::filesystem::path& directory);

// The reports kept: the newest of each kind, up to so many bytes together. A bridge's have a
// budget of their own, so a plug-in whose bridge dies in every run cannot push out the report
// that makes a plug-in a suspect.
inline constexpr std::size_t kKeepReports = 20, kKeepBridgeReports = 5, kKeepUnreportedRuns = 20;
inline constexpr std::uintmax_t kKeepBytes = 50 * 1024 * 1024;
// Removes what is over that, with its marks, and the leftovers of writers that died. A report
// this build does not know as one is never removed.
Status prune(const std::filesystem::path& root);

struct Loaded {
    json::Value value;
    std::filesystem::file_time_type written;
};
// A report file: the right name and schema, and its own incident id equal to its name. What a
// newer build wrote in it that this one does not know passes; each reader checks what it takes.
std::optional<Loaded> loadReport(const std::filesystem::path& path);
ReportSummary summarise(const Loaded& report, const std::filesystem::path& path);
// It is of a bridge process: the application went on.
bool isBridgeReport(const json::Value& report);

// The small file `<incident><extension>` beside a report.
struct Mark {
    const char* extension;
    const char* schema;
};
inline constexpr Mark kSeen{".ack", "supple.crash-ack/1.0"};
inline constexpr Mark kSettled{".settled", "supple.crash-settled/1.0"};
bool hasMark(const std::filesystem::path& root, const std::string& incident, const Mark& mark);
Status writeMark(const std::filesystem::path& root, const std::string& incident, const Mark& mark);

Error noReport(const std::string& incident);
const char* roleName(Role role);

}  // namespace supple::diagnostics::detail

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "supple/base/result.h"
#include "supple/diagnostics/frontend.h"

namespace supple::diagnostics {

// The crash reports an application's earlier runs left in its diagnostics folder, for a restart
// notice or a viewer (ADR-0083). A run that ended badly leaves a record; the first of these
// functions to look at the folder afterwards makes its report. A report is never altered, and
// one a newer build wrote is still listed (kind `other`, an attribution level this build does
// not know shown as `other`), never hidden.

// The folder the frontend writes to (`<local data>/<slug>/diagnostics`); empty when the
// platform has no local data folder. Every function below takes `{}` to mean this folder.
std::filesystem::path defaultDirectory();

// BridgeExit: a plug-in's bridge process died while the application lived. It is not an
// application closing: it is never a restart notice, and it is not one of the runs `suspects`
// looks at. The viewer lists it like any report.
enum class ReportKind { Crash, UnexpectedExit, BridgeExit, Other };

// The plug-in the report's attribution names, as the plug-in described itself (its own strings,
// possibly absent) plus the identity of its binary when the report recorded one.
struct ReportPlugin {
    std::string name, vendor, version;
    std::string buildId;  // module identity (ELF build id, Mach-O UUID, PE debug id); may be empty
    // What lets a project's plug-in be matched to it. `pluginId` is the id the plug-in gave
    // itself (the report's `plugin_id`; the report's own `id` is only an ordinal), empty when it
    // gave none. `kind` is the entry's kind as written (`clap`, `vst3`, `clap_library`,
    // `vst3_library`, or one this build does not know) and `format` the plug-in format it
    // stands for (`clap`, `vst3`), empty for a kind this build does not know. `origin` is as
    // written (`foreign`, `host`, `stock`, `library`, `project`).
    std::string pluginId, kind, format, origin;
};

struct ReportSummary {
    std::string incident;  // 32 lowercase hex digits
    std::string role;      // "gui", "engine", "bridge" or "fixture"
    ReportKind kind = ReportKind::Other;
    std::string platform;
    std::string version, commit;              // the build that wrote it
    std::filesystem::file_time_type written;  // when the run last wrote to its record
    bool acknowledged = false;
    // The report's attribution level as the report spells it ("fault_in_image", "active_token",
    // "concurrent_activity", "recent_command", "bridge_exit", "unknown"), "other" for one this
    // build does not know, empty when the report has no attribution.
    std::string attribution;
    std::optional<ReportPlugin> culprit;  // the plug-in the attribution names, when it names one
    std::size_t pluginCount = 0;          // plug-ins and modules the run had announced
    std::filesystem::path path;
};

// A run that ended badly and of which no report could be made: its record is damaged, or the
// report could not be saved (it is tried again each time the folder is read).
struct UnreportedRun {
    std::string incident;
    std::string role;  // empty when it cannot be read
    bool acknowledged = false;
    std::filesystem::file_time_type started;  // when the run last wrote to its record
    std::filesystem::path marker;
};

struct ReportListing {
    std::vector<ReportSummary> reports;     // newest first
    std::vector<UnreportedRun> unreported;  // newest first
    std::size_t liveRuns = 0;  // runs that have not ended, this process's own among them
    std::size_t ignored = 0;   // report-named files that are not valid reports
};

// Lists the folder. A missing folder is an empty listing; one that is not private to the user
// (a link, another owner) is an error. Bounded: nothing larger than 4 MiB is read.
Result<ReportListing> listReports(const std::filesystem::path& directory = {});

// The canonical JSON text of one valid report. Errors carry `diagnostics.no_report` (none, or
// not valid).
Result<std::string> readReport(const std::string& incident,
                               const std::filesystem::path& directory = {});

// Records that the user has seen an incident (a listed report or unreported run): a small file
// beside the report, `<incident>.ack`, that is removed with the report. Idempotent.
Status acknowledge(const std::string& incident, const std::filesystem::path& directory = {});

// Deletes one incident whose run is over: its report or its record, its acknowledgement and its
// settlement. Errors carry `diagnostics.no_report` when there is no such incident.
Status deleteReport(const std::string& incident, const std::filesystem::path& directory = {});
// Deletes every incident `listReports` lists (reports and unreported runs) and returns how many.
// A run still live and a file that is not a valid report are left alone.
Result<std::size_t> deleteAllReports(const std::filesystem::path& directory = {});

// Plug-ins the last reports point at. The window is the newest `kSuspectReports` valid reports of
// the application, by file time, acknowledged or not: acknowledging means the user has seen a
// report, not that the suspicion is resolved. A report in the window yields a suspect when its
// attribution is `fault_in_image` or `active_token`, it names a plug-in, that plug-in has a
// format this build knows and an id (otherwise a project's plug-in cannot be matched to it),
// and it is not settled. Everything is derived from the files; nothing is kept in memory.
inline constexpr std::size_t kSuspectReports = 3;
struct Suspect {
    // The key. `buildId` is empty for a report that recorded none; such a suspect is matched on
    // the version too and is never an exact build.
    std::string format, pluginId, buildId;
    // From the newest report that yields it.
    std::string name, vendor, version, origin;
    std::string attribution;  // the strongest level among its reports
    // The reports in the window that yield it, newest first: what `settle` marks.
    std::vector<std::string> incidents;
    // Each incident's report file time, in the order of `incidents`: what a caller needs to tell
    // a report from before a run from one written while it ran.
    std::vector<std::filesystem::file_time_type> incidentTimes;
    std::filesystem::file_time_type newest;
};
// The suspects, the one with the newest report first. A missing folder gives none; one that is
// not private to the user is an error.
Result<std::vector<Suspect>> suspects(const std::filesystem::path& directory = {});
// Marks that the suspicion a report raised is resolved (the user chose to load the plug-in
// normally, or a run loaded it normally and ended well): a small file beside the report,
// `<incident>.settled`, that is removed with the report. Idempotent. `diagnostics.no_report`
// when there is no such report.
Status settle(const std::string& incident, const std::filesystem::path& directory = {});
// Settles every report of the suspect's `incidents`; keeps going past a failure and returns the
// first.
Status settle(const Suspect& suspect, const std::filesystem::path& directory = {});

// What a restart shows the user: one plain statement that the last run ended unexpectedly, for
// the newest incident nobody has acknowledged, and how many earlier ones the same dismissal
// covers.
struct RestartNotice {
    enum class Kind { Report, NoReport } kind = Kind::Report;
    std::string headline;                // the sentence the user reads first
    std::string detail;                  // what to know next
    std::string earlierNote;             // "<app> also closed unexpectedly 2 times before that."
    std::vector<std::string> incidents;  // newest first: the ones dismissing this acknowledges
    std::size_t earlier = 0;             // incidents.size() - 1
    std::string plugin;                  // the plug-in the report points at, when it points at one
    std::string role;                    // the role the notice was made for; empty: every role
};
// The notice, empty when every ended run is acknowledged (or there were none). With `role` it
// covers the incidents of that role only: the GUI's banner is for GUI runs and the headless
// engine's line for engine runs, so that neither announces, nor dismisses, the other's.
Result<std::optional<RestartNotice>> lastRunNotice(const std::filesystem::path& directory = {},
                                                   std::optional<Role> role = std::nullopt);
// The headline, detail and earlier note as one text, for a place with no layout (a terminal).
std::string noticeText(const RestartNotice& notice);
// Acknowledges every incident the notice covers; keeps going past a failure and returns the
// first.
Status acknowledgeNotice(const RestartNotice& notice, const std::filesystem::path& directory = {});

// ---- For tests and command examples --------------------------------------------------------

// Writes one small, valid report (an unexpected exit with nothing recorded) under `incident`.
Status writeSampleReport(const std::string& incident, const std::filesystem::path& directory,
                         Role role = Role::Fixture);
// Leaves the damaged record of a run that ended.
Status writeSampleUnreportedRun(const std::string& incident, const std::filesystem::path& directory,
                                Role role = Role::Fixture);
// What else a sample crash says of its plug-in: its own id and version (without an id it is no
// suspect) and the build id of the binary the fault was in, as the report records it.
struct SampleCrashPlugin {
    std::string id, version;
    std::string buildId = "0123456789abcdef";
};
// Writes a crash report that names `plugin` (and its `vendor`) as the plug-in the faulting
// instruction was in (attribution fault_in_image).
Status writeSampleCrash(const std::string& incident, const std::string& plugin,
                        const std::string& vendor, const std::filesystem::path& directory,
                        const SampleCrashPlugin& extra = {}, Role role = Role::Fixture);

}  // namespace supple::diagnostics

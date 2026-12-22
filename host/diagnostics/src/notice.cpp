// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <algorithm>
#include <utility>

#include "storage.h"
#include "supple/diagnostics/reports.h"
#include "supple/product.h"

namespace supple::diagnostics {

namespace fs = std::filesystem;
using namespace detail;

namespace {

// `report` null: the newest incident left none.
RestartNotice composeNotice(const ReportSummary* report, std::vector<std::string> incidents,
                            std::optional<Role> role) {
    RestartNotice notice;
    notice.earlier = incidents.size() - 1;
    notice.incidents = std::move(incidents);
    // Which app closed: the product's name, and for the headless engine (whose line a person may
    // read beside the app's own) that it was the engine.
    std::string app(product::kName);
    if (role) {
        notice.role = roleName(*role);
        if (*role == Role::Engine) app += " engine";
    }
    if (!report) {
        notice.kind = RestartNotice::Kind::NoReport;
        notice.headline = app + " closed unexpectedly last time, and no crash report was written.";
        notice.detail = "What the program left behind was damaged, or a report could not be saved.";
    } else {
        const bool points =
            (report->attribution == "fault_in_image" || report->attribution == "active_token") &&
            report->culprit && !report->culprit->name.empty();
        notice.detail = "A crash report was saved on this computer; it was not sent anywhere.";
        if (points) {
            const ReportPlugin& plugin = *report->culprit;
            const std::string who =
                plugin.vendor.empty() ? plugin.name : plugin.name + " by " + plugin.vendor;
            notice.headline = who + " was running when " + app + " closed unexpectedly last time.";
            notice.plugin = plugin.name;
            notice.detail +=
                " The report points at that plug-in but cannot prove it was the cause.";
        } else {
            notice.headline = app + " closed unexpectedly last time.";
        }
    }
    if (notice.earlier == 1)
        notice.earlierNote = app + " also closed unexpectedly once before that.";
    else if (notice.earlier > 1)
        notice.earlierNote = app + " also closed unexpectedly " + std::to_string(notice.earlier) +
                             " times before that.";
    return notice;
}

}  // namespace

Result<std::optional<RestartNotice>> lastRunNotice(const fs::path& directory,
                                                   std::optional<Role> role) {
    const auto listing = listReports(directory);
    if (!listing) return listing.error();
    const auto wanted = [&](const auto& incident) {
        return !incident.acknowledged && (!role || incident.role == roleName(*role));
    };
    struct Candidate {
        fs::file_time_type time;
        std::string incident;
        const ReportSummary* report;
    };
    std::vector<Candidate> found;
    for (const auto& report : listing->reports)
        if (wanted(report) && report.kind != ReportKind::BridgeExit)
            found.push_back({report.written, report.incident, &report});
    for (const auto& run : listing->unreported)
        if (wanted(run)) found.push_back({run.started, run.incident, nullptr});
    if (found.empty()) return std::optional<RestartNotice>();
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) {
        return a.time == b.time ? a.incident > b.incident : a.time > b.time;
    });
    std::vector<std::string> incidents;
    for (const auto& candidate : found) incidents.push_back(candidate.incident);
    return std::optional(composeNotice(found.front().report, std::move(incidents), role));
}

std::string noticeText(const RestartNotice& notice) {
    std::string text = notice.headline + " " + notice.detail;
    if (!notice.earlierNote.empty()) text += " " + notice.earlierNote;
    return text;
}

Status acknowledgeNotice(const RestartNotice& notice, const fs::path& directory) {
    Status first = okStatus();
    for (const auto& incident : notice.incidents)
        if (const Status st = acknowledge(incident, directory); !st && first) first = st;
    return first;
}

}  // namespace supple::diagnostics

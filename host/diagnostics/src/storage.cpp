// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "storage.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <memory>
#include <mutex>
#include <system_error>
#include <vector>

#include "private_files.h"
#include "report.h"
#include "run_file.h"

namespace supple::diagnostics::detail {

namespace fs = std::filesystem;

namespace {

Error failure() {
    return Error("diagnostics.storage", "local diagnostic storage is unavailable", {},
                 "check permissions and free space in the app local data folder");
}

fs::path pathFor(const fs::path& root, const std::string& incident, const char* extension) {
    return root / (incident + extension);
}

std::string textOf(const json::Value& object, const char* key) {
    const auto* v = object.find(key);
    return v && v->isString() ? v->asString() : std::string();
}

// The incident a file belongs to, empty for a file of any other name.
std::string incidentOf(const fs::path& path) {
    const auto stem = path.stem().u8string();
    const std::string text(stem.begin(), stem.end());
    return isIncident(text) ? text : std::string();
}

// The record in a run file's bytes, null when they do not begin with a header.
std::unique_ptr<diagctx::RunRecord> recordIn(const std::string& bytes) {
    auto record = std::make_unique<diagctx::RunRecord>();
    if (bytes.size() < sizeof(record->header)) return nullptr;
    std::memcpy(record.get(), bytes.data(), std::min(bytes.size(), sizeof(*record)));
    if (std::memcmp(record->header.magic, diagctx::kRunMagic, sizeof(record->header.magic)) != 0)
        return nullptr;
    return record;
}

// Makes the report of an ended run and removes its file. False: none could be made, and the
// file stays.
bool finish(const fs::path& root, const std::string& incident, EndedRun& run) {
    const std::string bytes = run.read();
    json::Value report;
    if (const auto record = recordIn(bytes)) {
        if (!endedBadly(*record)) return run.remove();
        report = reportFrom(*record);
    } else {
        report = reportFromMarker(bytes);
    }
    if (!report.isObject() || textOf(report, "incident") != incident) return false;
    std::error_code ec;
    const auto written = fs::last_write_time(pathFor(root, incident, ".run"), ec);
    if (ec || !privatePublish(pathFor(root, incident, ".json"), json::writeCanonical(report) + "\n",
                              written))
        return false;
    (void)run.remove();
    return true;
}

bool isReport(const json::Value& value) {
    return value.isObject() && textOf(value, "schema") == kReportSchema;
}

// The files of an incident besides its report or run.
void removeMarks(const fs::path& root, const std::string& incident) {
    for (const auto& mark : {kSeen, kSettled})
        (void)privateRemove(pathFor(root, incident, mark.extension));
}

}  // namespace

Result<Folder> openFolder(const fs::path& directory) {
    Folder folder;
    folder.root = directory.empty() ? defaultDirectory() : directory;
    if (folder.root.empty()) return folder;
    SUPPLE_TRY(checkDirectory(folder.root));
    std::error_code ec;
    if (!fs::exists(fs::symlink_status(folder.root, ec))) return folder;
    // The readers of one process take turns, so that none takes a run another is reading for one
    // that is alive.
    static std::mutex turn;
    const std::scoped_lock lock(turn);
    std::map<std::string, fs::path> runs;
    for (auto it = fs::directory_iterator(folder.root, ec); !ec && it != fs::directory_iterator();
         it.increment(ec)) {
        const std::string incident = incidentOf(it->path());
        if (incident.empty()) continue;
        if (it->path().extension() == ".json") folder.reports.emplace(incident, it->path());
        if (it->path().extension() == ".run") runs.emplace(incident, it->path());
    }
    if (ec) return failure();
    bool changed = false;
    for (const auto& [incident, path] : runs) {
        EndedRun::Refused why{};
        auto run = EndedRun::take(path, &why);
        if (!run) {
            if (why == EndedRun::Refused::Live) ++folder.live;
            continue;
        }
        changed = true;
        if (folder.reports.count(incident)) {
            (void)run->remove();  // whoever made its report did not get to it
        } else if (!finish(folder.root, incident, *run)) {
            folder.unreported.emplace(incident, path);
        } else if (const auto report = pathFor(folder.root, incident, ".json");
                   fs::exists(report, ec)) {
            folder.reports.emplace(incident, report);
        }
    }
    if (changed) {
        (void)prune(folder.root);
        const auto gone = [](const auto& entry) {
            std::error_code e;
            return !fs::exists(fs::symlink_status(entry.second, e));
        };
        std::erase_if(folder.reports, gone);
        std::erase_if(folder.unreported, gone);
    }
    return folder;
}

Status prune(const fs::path& root) {
    struct Entry {
        std::string incident;
        fs::path path;
        fs::file_time_type time;
        std::uintmax_t bytes;
    };
    std::vector<Entry> reports, bridges, runs, marks;
    std::error_code ec;
    const auto now = fs::file_time_type::clock::now();
    for (auto it = fs::directory_iterator(root, ec); !ec && it != fs::directory_iterator();
         it.increment(ec)) {
        const fs::path path = it->path();
        // Another one may be removing files at the same time: what is gone needs no more.
        std::error_code e;
        const auto time = fs::last_write_time(path, e);
        if (e) continue;
        const std::string incident = incidentOf(path);
        if (incident.empty()) {
            // A file that was being written when its writer died.
            if (path.filename().string().starts_with(".tmp-") &&
                now - time > std::chrono::hours(24))
                (void)privateRemove(path);
            continue;
        }
        const Entry entry{incident, path, time, fs::file_size(path, e)};
        if (e) continue;
        const auto extension = path.extension();
        if (extension == ".json") {
            if (const auto report = loadReport(path))
                (isBridgeReport(report->value) ? bridges : reports).push_back(entry);
        } else if (extension == ".run") {
            runs.push_back(entry);
        } else if (extension == ".pub") {  // the watching process of a build before 0.8
            if (auto held = EndedRun::take(path)) (void)held->remove();
        } else if (extension == kSeen.extension || extension == kSettled.extension) {
            marks.push_back(entry);
        }
    }
    if (ec) return failure();
    // A mark whose incident is gone: a deletion raced with the write.
    for (const auto& mark : marks)
        if (!fs::exists(pathFor(root, mark.incident, ".json"), ec) &&
            !fs::exists(pathFor(root, mark.incident, ".run"), ec))
            (void)privateRemove(mark.path);
    const auto newestFirst = [](const Entry& a, const Entry& b) {
        return a.time == b.time ? a.path > b.path : a.time > b.time;
    };
    std::vector<Entry> surplus;
    const auto keep = [&](std::vector<Entry>& entries, std::size_t most) {
        std::sort(entries.begin(), entries.end(), newestFirst);
        if (entries.size() <= most) return;
        surplus.insert(surplus.end(), entries.begin() + static_cast<std::ptrdiff_t>(most),
                       entries.end());
        entries.resize(most);
    };
    keep(reports, kKeepReports);
    keep(bridges, kKeepBridgeReports);
    std::vector<Entry> kept = reports;
    kept.insert(kept.end(), bridges.begin(), bridges.end());
    std::sort(kept.begin(), kept.end(), newestFirst);
    std::uintmax_t bytes = 0;
    for (const auto& report : kept)
        if (bytes += report.bytes; bytes > kKeepBytes) surplus.push_back(report);
    for (const auto& report : surplus) {
        if (!privateRemove(report.path)) return failure();
        removeMarks(root, report.incident);
    }
    std::erase_if(runs, [&](const Entry& run) {
        const auto held = EndedRun::take(run.path);
        return !held;  // alive
    });
    surplus.clear();
    keep(runs, kKeepUnreportedRuns);
    for (const auto& run : surplus) {
        if (!privateRemove(run.path)) return failure();
        removeMarks(root, run.incident);
    }
    return okStatus();
}

std::optional<Loaded> loadReport(const fs::path& path) {
    auto text = privateRead(path);
    if (!text) return std::nullopt;
    auto value = json::parse(*text);
    if (!value || !isReport(*value) || textOf(*value, "incident") != incidentOf(path))
        return std::nullopt;
    std::error_code ec;
    const auto written = fs::last_write_time(path, ec);
    if (ec) return std::nullopt;
    return Loaded{std::move(*value), written};
}

bool isBridgeReport(const json::Value& report) { return textOf(report, "kind") == "bridge_exit"; }

ReportSummary summarise(const Loaded& loaded, const fs::path& path) {
    const json::Value& report = loaded.value;
    ReportSummary s;
    s.incident = textOf(report, "incident");
    s.role = textOf(report, "role");
    const std::string kind = textOf(report, "kind");
    s.kind = isBridgeReport(report)      ? ReportKind::BridgeExit
             : kind == "crash"           ? ReportKind::Crash
             : kind == "unexpected_exit" ? ReportKind::UnexpectedExit
                                         : ReportKind::Other;
    s.platform = textOf(report, "platform");
    if (const auto* build = report.find("build")) {
        s.version = textOf(*build, "version");
        s.commit = textOf(*build, "commit");
    }
    s.written = loaded.written;
    s.path = path;
    const auto* plugins = report.find("plugins");
    if (plugins && !plugins->isArray()) plugins = nullptr;
    if (plugins) s.pluginCount = plugins->size();
    const auto* attribution = report.find("attribution");
    if (!attribution || !attribution->isObject()) return s;
    const std::string level = textOf(*attribution, "confidence");
    static constexpr std::string_view known[]{
        "fault_in_image", "active_token", "concurrent_activity",
        "recent_command", "unknown",      "bridge_exit"};
    s.attribution =
        std::find(std::begin(known), std::end(known), level) != std::end(known) ? level : "other";
    const auto* ordinal = attribution->find("plugin");
    if (!plugins || !ordinal || !ordinal->isInt()) return s;
    for (const auto& item : plugins->asArray()) {
        const auto* id = item.find("id");
        if (!id || !id->isInt() || id->asInt() != ordinal->asInt()) continue;
        ReportPlugin plugin;
        plugin.name = textOf(item, "name");
        plugin.vendor = textOf(item, "vendor");
        plugin.version = textOf(item, "version");
        plugin.pluginId = textOf(item, "plugin_id");
        plugin.kind = textOf(item, "kind");
        plugin.origin = textOf(item, "origin");
        if (plugin.kind == "clap" || plugin.kind == "clap_library")
            plugin.format = "clap";
        else if (plugin.kind == "vst3" || plugin.kind == "vst3_library")
            plugin.format = "vst3";
        if (const auto* build = item.find("build")) plugin.buildId = textOf(*build, "id");
        s.culprit = std::move(plugin);
        break;
    }
    return s;
}

bool hasMark(const fs::path& root, const std::string& incident, const Mark& mark) {
    const auto text = privateRead(pathFor(root, incident, mark.extension));
    if (!text) return false;
    const auto value = json::parse(*text);
    return value && textOf(*value, "schema") == mark.schema &&
           textOf(*value, "incident") == incident;
}

Status writeMark(const fs::path& root, const std::string& incident, const Mark& mark) {
    if (hasMark(root, incident, mark)) return okStatus();
    // One that is there but is not what it should be is replaced.
    const auto path = pathFor(root, incident, mark.extension);
    if (!privateRemove(path)) return failure();
    const auto value = json::Value::object({{"schema", mark.schema}, {"incident", incident}});
    const Status published = privatePublish(path, json::writeCanonical(value) + "\n");
    // The app's Dismiss and an agent's crash.acknowledge at once: the other one's is as good.
    if (!published && hasMark(root, incident, mark)) return okStatus();
    return published;
}

Error noReport(const std::string& incident) {
    return Error("diagnostics.no_report", "there is no finished crash report with that incident id",
                 {},
                 "list the reports first; a report appears once its run has ended: " + incident);
}

const char* roleName(Role role) {
    return role == Role::Gui ? "gui" : role == Role::Engine ? "engine" : "fixture";
}

}  // namespace supple::diagnostics::detail

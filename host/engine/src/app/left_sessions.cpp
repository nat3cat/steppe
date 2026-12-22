// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "app/left_sessions.h"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <ctime>
#include <set>
#include "app/autosaves.h"
#include "app/recording_check.h"
#include "app_internal.h"
#include "media_files.h"
#include "session_lock.h"
#include "supple/model/project_file.h"

namespace supple::engine {
namespace fs = std::filesystem;
namespace {
constexpr std::chrono::hours kPruneAfter{1};

// When the run that named the folder <YYYYmmdd-HHMMSS>-<pid> started, in Unix
// milliseconds (the name is local time).
std::optional<std::int64_t> sessionStartedMs(const std::string& name) {
    std::tm t{};
    int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
    if (name.size() < 15 || name[8] != '-') return std::nullopt;
    for (std::size_t i = 0; i < 15; ++i)
        if (i != 8 && !std::isdigit(static_cast<unsigned char>(name[i]))) return std::nullopt;
    auto number = [&](std::size_t at, std::size_t n) {
        int v = 0;
        std::from_chars(name.data() + at, name.data() + at + n, v);
        return v;
    };
    year = number(0, 4), month = number(4, 2), day = number(6, 2);
    hour = number(9, 2), minute = number(11, 2), second = number(13, 2);
    t.tm_year = year - 1900, t.tm_mon = month - 1, t.tm_mday = day;
    t.tm_hour = hour, t.tm_min = minute, t.tm_sec = second, t.tm_isdst = -1;
    const std::time_t when = std::mktime(&t);
    if (when == static_cast<std::time_t>(-1)) return std::nullopt;
    return static_cast<std::int64_t>(when) * 1000;
}

std::optional<std::int64_t> fileTimeMs(const fs::path& file) {
    std::error_code ec;
    const auto written = fs::last_write_time(file, ec);
    if (ec) return std::nullopt;
    // The file clock's epoch is unspecified: measure from now on both clocks.
    const auto age = fs::file_time_type::clock::now() - written;
    const auto at = std::chrono::system_clock::now() -
                    std::chrono::duration_cast<std::chrono::system_clock::duration>(age);
    return std::chrono::duration_cast<std::chrono::milliseconds>(at.time_since_epoch()).count();
}
}  // namespace

bool sessionContent(const fs::path& folder, std::int64_t* bytes) {
    bool content = false;
    std::error_code ec;
    for (fs::recursive_directory_iterator
             it(folder, fs::directory_options::skip_permission_denied, ec),
         end;
         !ec && it != end; it.increment(ec)) {
        const auto status = it->symlink_status(ec);
        if (ec || fs::is_directory(status)) continue;
        if (it.depth() == 0 && it->path().filename() == detail::kSessionLockName) continue;
        content = true;
        if (!bytes) return true;
        if (fs::is_regular_file(status)) {
            std::error_code sizeError;
            const auto size = it->file_size(sizeError);
            if (!sizeError) *bytes += static_cast<std::int64_t>(size);
        }
    }
    return content;
}

Result<fs::path> leftSessionFolder(const fs::path& own, const std::string& session) {
    auto unknown = [&](std::string why) {
        return Error("recover.unknown_session", std::move(why), "/session",
                     "use a session project.recoverable lists");
    };
    if (own.empty()) return unknown("this app keeps no unsaved projects in folders");
    const fs::path name(session);
    if (session.empty() || name.filename() != name || session == "." || session == ".." ||
        session.find_first_of("/\\") != std::string::npos)
        return unknown("\"" + session + "\" is not a session name");
    const fs::path folder = own.parent_path() / name;
    std::error_code ec;
    if (name == own.filename() || !fs::is_directory(fs::symlink_status(folder, ec)))
        return unknown("there is no unsaved project " + session + " left behind");
    return folder;
}

std::vector<RecoverableSession> leftSessions(const fs::path& own,
                                             std::vector<RecordingWarning>* warnings) {
    std::vector<RecoverableSession> out;
    if (own.empty()) return out;
    std::vector<fs::path> folders;
    std::error_code ec;
    for (fs::directory_iterator it(own.parent_path(), ec), end; !ec && it != end; it.increment(ec))
        if (it->path().filename() != own.filename() && fs::is_directory(it->symlink_status(ec)))
            folders.push_back(it->path());
    std::sort(folders.begin(), folders.end());
    for (const fs::path& folder : folders) {
        const auto lock = detail::SessionLock::tryAcquire(folder);
        if (!lock) continue;  // a running app's
        RecoverableSession s;
        s.session = folder.filename().string();
        if (!sessionContent(folder, &s.bytes)) continue;
        s.startedMs = sessionStartedMs(s.session);
        std::string media = model::Project{}.mediaDir;
        std::set<std::string> used;
        for (const fs::path& file : autosavesIn(folder)) {
            auto text = detail::readRecoveryText(folder, file, std::size_t(1) << 30);
            auto opened = text ? model::parseProjectFile(*text, nullptr, replayableStep)
                               : Result<model::OpenedProject>(std::move(text).error());
            if (!opened) {
                if (warnings)
                    warnings->push_back({"recover.autosave",
                                         "an autosave of " + s.session +
                                             " cannot be read: " + opened.error().message,
                                         "/sessions", "an older autosave is used instead", "",
                                         s.session + "/" + file.filename().string()});
                continue;
            }
            const auto head = opened->store.head();
            s.autosavedMs = fileTimeMs(file);
            s.name = head->project->name;
            for (const auto& t : head->tracks)
                if (t.value->parent) ++s.tracks;  // masters are not counted
            s.branches = opened->store.branches();
            media = head->project->mediaDir;
            opened->store.forEachVersion([&](const model::Version& v) {
                for (const auto& e : v.session->media)
                    if (const fs::path p = e.value->path; p.is_relative())
                        used.insert(p.lexically_normal().generic_string());
            });
            break;
        }
        s.recordings = leftoverRecordings(folder, folder / media / "rec", used);
        out.push_back(std::move(s));
    }
    return out;
}

std::int64_t leftSessionCount(const fs::path& own) {
    if (own.empty()) return 0;
    std::int64_t n = 0;
    std::error_code ec;
    for (fs::directory_iterator it(own.parent_path(), ec), end; !ec && it != end;
         it.increment(ec)) {
        if (it->path().filename() == own.filename() || !fs::is_directory(it->symlink_status(ec)))
            continue;
        if (detail::SessionLock::tryAcquire(it->path()) && sessionContent(it->path())) ++n;
    }
    return n;
}

void pruneEmptySessions(const fs::path& own) {
    if (own.empty()) return;
    std::vector<fs::path> empty;
    std::error_code ec;
    for (fs::directory_iterator it(own.parent_path(), ec), end; !ec && it != end;
         it.increment(ec)) {
        const fs::path& folder = it->path();
        if (folder.filename() == own.filename() || !fs::is_directory(it->symlink_status(ec)))
            continue;
        // A run starting now may not hold its new folder's lock yet: only
        // folders untouched for a while go.
        std::error_code timeError;
        const auto written = fs::last_write_time(folder, timeError);
        if (timeError || fs::file_time_type::clock::now() - written < kPruneAfter) continue;
        auto lock = detail::SessionLock::tryAcquire(folder);
        if (!lock || sessionContent(folder)) continue;
        for (fs::directory_iterator child(folder, ec), last; !ec && child != last;
             child.increment(ec))
            if (child->path().filename() != detail::kSessionLockName) {
                std::error_code ignored;
                fs::remove_all(child->path(), ignored);
            }
        lock->releaseAndRemove();
        empty.push_back(folder);
    }
    for (const fs::path& folder : empty) fs::remove(folder, ec);
}

Status deleteLeftSession(const fs::path& own, const std::string& session) {
    auto folder = leftSessionFolder(own, session);
    if (!folder) return std::move(folder).error();
    auto lock = detail::SessionLock::tryAcquire(*folder);
    if (!lock)
        return Error("recover.busy", session + " belongs to an app that is running", "/session",
                     "quit the app using it and retry");
    std::error_code ec;
    for (fs::directory_iterator child(*folder, ec), last; !ec && child != last; child.increment(ec))
        if (child->path().filename() != detail::kSessionLockName) {
            std::error_code removeError;
            fs::remove_all(child->path(), removeError);
            if (removeError)
                return Error("recover.delete", removeError.message(), "/session",
                             "make " + child->path().string() + " writable and retry");
        }
    lock->releaseAndRemove();
    fs::remove(*folder, ec);
    if (ec)
        return Error("recover.delete", ec.message(), "/session",
                     "make " + folder->string() + " writable and retry");
    return okStatus();
}

Status confineMedia(model::VersionStore& store, const fs::path& folder,
                    std::vector<RecordingWarning>& warnings) {
    const std::string current = store.branch();
    const std::string fallback = model::Project{}.mediaDir;
    for (const std::string& name : store.branches()) {
        SUPPLE_TRY(store.switchBranch(name));
        const auto head = store.head();
        const std::string was = head->project->mediaDir;
        if (detail::resolvedInside(folder, folder / was)) continue;
        // The default itself leads out (a link): nothing better to point at;
        // recoverSession says its recordings are not recovered.
        if (was == fallback) continue;
        model::EditTxn t(*head, store.nextVersion());
        model::Project project = t.project();
        project.mediaDir = fallback;
        t.setProject(std::move(project));
        auto changes = t.changes();
        auto created = t.created();
        auto confined = t.commit();
        if (!confined) return std::move(confined).error();
        model::TxnRecord record;
        record.label = "Keep media in the session folder";
        record.origin = "engine";
        auto committed = store.commit(std::move(*confined), std::move(record), std::move(changes),
                                      std::move(created));
        if (!committed) return std::move(committed).error();
        warnings.push_back({"recover.media_dir",
                            "the media folder " + was + " of branch " + name +
                                " is outside the session folder; recovered, it uses " + fallback +
                                " in the session folder, so media only in " + was + " are missing",
                            "/project/media_dir",
                            "copy the media into the session's " + fallback + " folder", "", ""});
    }
    return store.switchBranch(current);
}
}  // namespace supple::engine

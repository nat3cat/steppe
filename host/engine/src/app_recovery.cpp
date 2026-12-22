// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Recordings left by a crash, unsaved sessions left behind (ADR-0078) and scratch media.
#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <functional>
#include <iterator>
#include <mutex>
#include <set>
#include <string_view>
#include <thread>
#include <tuple>
#include "app/autosaves.h"
#include "app/left_sessions.h"
#include "app/plan_media.h"
#include "app/recording_check.h"
#include "app/recording_hashes.h"
#include "app/scratch_session.h"
#include "app_internal.h"
#include "media_files.h"
#include "rack_runtime.h"
#include "recording_files.h"
#include "session_lock.h"
#include "supple/audio/wav_stream.h"
#include "supple/base/files.h"
#include "supple/base/sha256.h"
#include "supple/engine/app.h"
#include "supple/model/project_file.h"

namespace supple::engine {

namespace fs = std::filesystem;
using model::Id;

// --- recordings (crash recovery) ------------------------------------------------------------

fs::path EngineApp::mediaDir() const {
    return projectDir().empty() ? options_.workdir / "media"
                                : projectDir() / head().project->mediaDir;
}

namespace {
// Why the media folder `setting` (a project's media_dir) names from `folder`
// may not hold files a replayed step writes: it names ".." anywhere (a step
// may make folders, so where one leads must not depend on what exists), or
// it does not resolve inside `folder`. Empty when it may. `missing`
// (optional) receives the folders that do not exist yet, deepest first.
std::string mediaOutside(const fs::path& folder, const std::string& setting,
                         std::vector<fs::path>* missing = nullptr) {
    for (const auto& part : fs::path(setting))
        if (part == "..") return "names '..'";
    if (!detail::resolvedInside(folder, folder / setting, missing))
        return "is outside the project folder";
    return {};
}
}  // namespace

Status EngineApp::mediaInsideProject() {
    // A project with no folder (a headless engine's unsaved one) keeps its
    // media in the engine's own <workdir>/media, which no file names. An
    // unsaved project with a session folder is held to that folder: its
    // state may have come from a recovered autosave (ADR-0078).
    const fs::path project = projectDir();
    if (project.empty()) return okStatus();
    auto outside = [&](const std::string& why) {
        return Error("history.media_outside",
                     "the media folder " + mediaDir().string() + " " + why +
                         "; steps replayed in a merge may create files only inside the project "
                         "folder " +
                         project.string(),
                     "/project/media_dir",
                     "set media_dir to a folder inside the project without '..', or merge into "
                     "a branch that has not moved since the fork");
    };
    // Nothing is made anywhere until the deepest folder that exists (a link
    // counts, and is followed) resolves inside the project.
    std::vector<fs::path> made;
    if (std::string why = mediaOutside(project, head().project->mediaDir, &made); !why.empty())
        return outside(why);
    std::reverse(made.begin(), made.end());  // shallowest first
    // Then make the rest and resolve it for real once more: the folders this
    // made are removed again if it is outside after all, and by a merge that
    // fails.
    const fs::path media = mediaDir();
    std::error_code ec;
    fs::create_directories(media, ec);
    if (ec) {
        for (auto it = made.rbegin(); it != made.rend(); ++it) fs::remove(*it, ec);
        return outside("cannot be made (" + ec.message() + ")");
    }
    if (!detail::resolvedInside(project, media)) {
        for (auto it = made.rbegin(); it != made.rend(); ++it) fs::remove(*it, ec);
        return outside("is outside the project folder");
    }
    for (const fs::path& folder : made) history_.noteCreated(folder);
    return okStatus();
}

fs::path EngineApp::recoveryRoot() const {
    return file_.path.empty() ? scratchSession_->folder() : fs::path();
}

fs::path EngineApp::projectDir() const {
    return file_.path.empty() ? scratchSession_->folder() : file_.path.parent_path();
}

void EngineApp::clearScratch() {
    // Once saved, the recordings moved beside the file or, if that failed, are still here and must
    // stay.
    if (file_.path.empty()) scratchSession_->discard();
}

std::vector<RecoverableSession> EngineApp::recoverableSessions(
    std::vector<RecordingWarning>* warnings) const {
    return leftSessions(scratchSession_->folder(), warnings);
}

std::int64_t EngineApp::recoverableSessionCount() const {
    return leftSessionCount(scratchSession_->folder());
}

Status EngineApp::deleteSession(const std::string& session) {
    return deleteLeftSession(scratchSession_->folder(), session);
}

Result<std::vector<EngineApp::ProjectFile::Keep>> EngineApp::keepForFirstSave(
    const fs::path& folder, const std::vector<RawAutosave>& raw, const std::string& path) {
    std::vector<ProjectFile::Keep> kept;
    for (const RawAutosave& autosave : raw) {
        const auto copy =
            writeCopy(folder, autosave.name + autosave.kind, ".keep",
                      std::span(reinterpret_cast<const std::uint8_t*>(autosave.bytes.data()),
                                autosave.bytes.size()));
        if (copy) {
            kept.push_back({*copy, autosave.kind});
            continue;
        }
        std::error_code ec;
        for (const auto& k : kept) fs::remove(k.copy, ec);
        return Error(
            "recover.keep",
            "could not keep a copy of " + autosave.name +
                ", which saving the recovered project would delete: " + copy.error().message,
            path,
            "make " + folder.string() + " writable (or free space) and retry; nothing was changed");
    }
    return kept;
}

Status EngineApp::publishRecoveryKeeps(const fs::path& file,
                                       std::vector<schema::Warning>* warnings) {
    while (!file_.keeps.empty()) {
        const ProjectFile::Keep& keep = file_.keeps.front();
        auto bytes =
            detail::readRecoveryFile(keep.copy.parent_path(), keep.copy, std::size_t(1) << 30);
        auto backup = bytes ? writeCopy(file.parent_path(), file.filename().string() + keep.kind,
                                        ".bak", *bytes)
                            : Result<fs::path>(bytes.error());
        if (!backup)
            return Error("project.history_backup",
                         "could not keep a copy of the recovered autosave before its folder is "
                         "released: " +
                             backup.error().message,
                         file.string(),
                         "make the project folder writable, or save to another file");
        if (warnings)
            warnings->push_back({"project.history_backup",
                                 "kept the recovered session's " +
                                     std::string(keep.kind == ".pre-branches"
                                                     ? "autosave with its unrestored branches"
                                                     : "unreadable autosave") +
                                     " as " + backup->filename().string(),
                                 backup->string()});
        std::error_code ec;
        fs::remove(keep.copy, ec);
        file_.keeps.erase(file_.keeps.begin());
    }
    return okStatus();
}

namespace {
Error noAutosave() {
    return Error("recover.no_autosave", "there is no autosave newer than the saved file",
                 "/autosave", "open the project as saved; nothing was lost");
}
}  // namespace

Result<std::vector<fs::path>> EngineApp::autosaveCandidates(const std::string& name) const {
    if (file_.path.empty()) return noAutosave();
    std::error_code ec;
    // Newer than the file: numbered above its autosaved_through, or, for a
    // file without one (before 2.15), written after it.
    fs::file_time_type written{};
    if (!file_.through) {
        written = fs::last_write_time(file_.path, ec);
        if (ec) return noAutosave();
    }
    auto newer = [&](const fs::path& file, std::optional<std::uint64_t> through,
                     fs::file_time_type time) {
        if (through) return autosaveIndex(file.filename().string()).value_or(0) > *through;
        std::error_code timeError;
        const auto t = fs::last_write_time(file, timeError);
        return !timeError && t > time;
    };
    const fs::path folder = autosaveDir();
    // A named one is the one that was offered: it must be newer than the
    // file as this project was opened, so a save since (the question before
    // opening it offers Save) does not make it unopenable, and a name offered
    // for another project opens nothing older in this one.
    std::vector<fs::path> candidates;
    if (!name.empty()) {
        const fs::path file = folder / name;
        if (!autosaveIndex(name) || fs::path(name).filename() != fs::path(name) ||
            !fs::is_regular_file(fs::symlink_status(file, ec)))
            return Error("recover.no_autosave", name + " is not an autosave of this project",
                         "/autosave_file",
                         "omit autosave_file to open the newest autosave newer than the file");
        const bool asOpened = file_.opened && file_.opened->path == file_.path;
        const auto openedThrough = asOpened ? file_.opened->through : file_.through;
        const auto openedTime = asOpened ? file_.opened->time : written;
        if (!newer(file, openedThrough, openedTime))
            return Error(
                "recover.no_autosave",
                name + " is not newer than " + file_.path.filename().string() + " as it was opened",
                "/autosave_file",
                "open the project as saved, or omit autosave_file to open the newest "
                "autosave newer than the file");
        candidates.push_back(file);
    } else {
        for (const fs::path& file : autosavesIn(folder))  // newest first
            if (newer(file, file_.through, written)) candidates.push_back(file);
    }
    return candidates;
}

EngineApp::RecoveredAutosave EngineApp::readForRecovery(const fs::path& folder,
                                                        const std::vector<fs::path>& files,
                                                        const std::string& path,
                                                        std::vector<RecordingWarning>& warnings) {
    RecoveredAutosave out;
    auto read = firstReadable(
        folder, files, [&](const fs::path& file, const Error& why, const std::string* text) {
            const std::string name = file.filename().string();
            if (text) out.keep.push_back({name, *text, ".unreadable-autosave"});
            out.failure = why;
            warnings.push_back(
                {"recover.autosave",
                 name + " cannot be read, an older autosave was tried: " + why.message, path, "",
                 "", name});
        });
    if (!read) return out;
    out.name = read->file.filename().string();
    const auto warn = [&](const std::vector<schema::Warning>& list) {
        for (const auto& w : list)
            warnings.push_back({w.code, w.message, w.path, "", "", out.name});
    };
    warn(read->warnings);
    if (const auto& dropped = read->project.branchesDropped) {
        warnings.push_back({"project.history",
                            "opened main alone: the autosave's branches could not be restored (" +
                                dropped->message + ")",
                            "/branches", "", "", out.name});
        out.keep.push_back({out.name, std::move(read->text), ".pre-branches"});
    }
    // A plug-in a crash report points at, before anything of it loads.
    std::vector<schema::Warning> suspects;
    warnStoreSuspects(read->project.store, &suspects);
    warn(suspects);
    out.store = std::move(read->project.store);
    return out;
}

Result<SessionRecovery> EngineApp::recoverAutosave(const std::string& name) {
    const auto candidates = autosaveCandidates(name);
    if (!candidates) return candidates.error();
    const fs::path folder = autosaveDir();
    SessionRecovery out;
    RecoveredAutosave found = readForRecovery(folder, *candidates, "/autosave", out.warnings);
    if (!found.store) {
        if (name.empty()) return noAutosave();
        return Error("recover.no_autosave", name + " cannot be read: " + found.failure->message,
                     "/autosave_file",
                     "open the project as saved, or omit autosave_file to try the others");
    }
    // Kept before anything is replaced: without the copies, the first save would delete the only
    // source of what this cannot restore.
    auto kept = keepForFirstSave(folder, found.keep, "/autosave");
    if (!kept) return std::move(kept).error();
    // The file is unchanged: what it holds, and how it was opened, stay.
    const ProjectFile before = file_;
    std::vector<schema::Warning> replaced;
    if (Status st = replaceProject(std::move(*found.store), before.path, {}, &replaced); !st) {
        std::error_code ec;
        for (const auto& k : *kept) fs::remove(k.copy, ec);
        return std::move(st).error();
    }
    file_.through = before.through;
    file_.opened = before.opened;
    // The recovered heads came from another file, though their version numbers may coincide with
    // the last save's.
    file_.heads = {};
    file_.keeps = std::move(*kept);
    for (auto& w : replaced) out.warnings.push_back({w.code, w.message, w.path, "", "", ""});
    out.autosave = std::move(found.name);
    return out;
}

Result<SessionRecovery> EngineApp::recoverSession(const std::string& session) {
    auto folder = leftSessionFolder(scratchSession_->folder(), session);
    if (!folder) return std::move(folder).error();
    auto lock = detail::SessionLock::tryAcquire(*folder);
    if (!lock)
        return Error("recover.busy", session + " belongs to an app that is running", "/session",
                     "recover it in that app, or quit that app and retry");
    if (!sessionContent(*folder))
        return Error("recover.unknown_session", "there is nothing in " + session + " to recover",
                     "/session", "use a session project.recoverable lists");
    SessionRecovery out;
    RecoveredAutosave found =
        readForRecovery(*folder, autosavesIn(*folder), "/session", out.warnings);
    std::optional<model::VersionStore>& store = found.store;
    out.autosave = std::move(found.name);
    // Without a readable autosave, only recordings that can really be put
    // back make a recovery: a blank project in place of the user's work, and
    // the unreadable autosaves deleted by its first save, would be worse.
    std::optional<Id> recoveredTrack;
    if (store) {
        // An unsaved project's media live in its session folder: a media_dir
        // that leads elsewhere was not written by this program, and nothing
        // recorded, rendered or replayed may follow it out (ADR-0078).
        SUPPLE_TRY(confineMedia(*store, *folder, out.warnings));
    } else {
        // The tracks they were recorded on are in the unreadable autosave:
        // they go on one new channel.
        model::Session blank = model::Session::create(model::Project{});
        model::EditTxn t(blank, blank.version);
        model::Track tr;
        tr.type = model::StripType::Channel;
        tr.name = "Recovered";
        tr.parent = model::kMaster;
        const Id id = t.create(tr);
        t.modify<model::Track>(model::kMaster, [&](model::Track& m) { m.children.push_back(id); });
        auto made = t.commit();
        if (!made) return std::move(made).error();
        // Placed by the same rules recover() uses, against this project.
        if (usableRecordings(*made, *folder / made->project->mediaDir / "rec", *folder) == 0)
            return Error("recover.damaged", "nothing in " + session + " can be opened", "/session",
                         "delete it with project.recoverable.delete, or copy what you need out "
                         "of " +
                             folder->string() + " first");
        store.emplace(std::move(*made));
        recoveredTrack = id;
    }
    // Kept before anything is replaced: without the copies, the first save
    // would delete the only source of what this cannot restore.
    auto kept = keepForFirstSave(*folder, found.keep, "/session");
    if (!kept) return std::move(kept).error();
    std::vector<schema::Warning> replaced;
    Status replacing = (replaceProject(
        std::move(*store), {},
        [&]() -> Status {
            // The left-behind folder becomes this run's: its media resolve
            // there, autosaves continue its numbering.
            scratchSession_->adopt(*folder, std::move(*lock));
            return okStatus();
        },
        &replaced));
    if (!replacing) {
        std::error_code removeError;
        for (const auto& k : *kept) fs::remove(k.copy, removeError);
        return std::move(replacing).error();
    }
    file_.keeps = std::move(*kept);
    for (auto& w : replaced) out.warnings.push_back({w.code, w.message, w.path, "", "", ""});
    if (std::error_code ec;
        fs::exists(recordDir(), ec) && !detail::resolvedInside(*folder, recordDir()))
        out.warnings.push_back(
            {"recover.media_outside",
             "the recordings folder " + recordDir().string() +
                 " leads outside the session folder: its recordings are not recovered, and "
                 "nothing there was read or changed",
             "/project/media_dir", "copy the recordings into the session folder, then recover them",
             "", ""});
    if (!recoverable().empty()) {
        auto r = recover({}, recoveredTrack, &out.warnings);
        if (r)
            out.recovered = std::move(*r);
        else
            out.warnings.push_back(
                {r.error().code, r.error().message + "; the recordings stay recoverable",
                 r.error().path, "use project.recover with files and track to place them", "", ""});
    }
    return out;
}

Result<EngineApp::ProjectPlugins> EngineApp::recoverPlugins(
    const std::string& session, const std::string& autosaveFile,
    std::vector<schema::Warning>* warnings) {
    fs::path folder;
    std::vector<fs::path> candidates;
    ProjectPlugins out;
    if (!session.empty()) {
        // What recoverSession reads: the folder's autosaves, newest first, the first that opens.
        auto found = leftSessionFolder(scratchSession_->folder(), session);
        if (!found) return std::move(found).error();
        folder = *found;
        if (!sessionContent(folder))
            return Error("recover.unknown_session",
                         "there is nothing in " + session + " to recover", "/session",
                         "use a session project.recoverable lists");
        candidates = autosavesIn(folder);
        out.source = "session";
    } else {
        auto listed = autosaveCandidates(autosaveFile);
        if (!listed) return std::move(listed).error();
        folder = autosaveDir();
        candidates = std::move(*listed);
        if (candidates.empty()) return noAutosave();
        out.source = "autosave";
    }
    out.catalogueEmpty = !catalogue_ || catalogue_->empty();
    if (auto read = firstReadable(folder, candidates)) {  // the one recover would open
        if (warnings)
            std::move(read->warnings.begin(), read->warnings.end(), std::back_inserter(*warnings));
        out.path = read->file.string();
        out.autosave = read->file.filename().string();
        out.hash = "sha256:" + sha256Hex(read->text);
        const model::VersionStore& store = read->project.store;
        std::vector<NamedHead> heads;
        for (const auto& name : store.branches())
            if (auto head = store.head(name)) heads.emplace_back(name, std::move(head));
        out.plugins = gatherPlugins(heads, store.branch());
        annotateSuspects(out.plugins);
        return out;
    }
    // As project.recover answers: an autosave nothing could read is "no autosave"; a session
    // with nothing readable puts back recordings only, which name no plug-in.
    if (out.source == "autosave") {
        if (!autosaveFile.empty())
            return Error("recover.no_autosave", autosaveFile + " cannot be read", "/autosave_file",
                         "open the project as saved, or omit autosave_file to try the others");
        return noAutosave();
    }
    return out;
}

void EngineApp::addScratchReader(ScratchReader reader) {
    scratchSession_->addReader(std::move(reader));
}

Status EngineApp::moveScratchMedia(const fs::path& to, const std::function<Status()>& publish,
                                   std::vector<schema::Warning>* warnings) {
    std::set<std::string> named;
    versions().forEachVersion([&](const model::Version& v) {
        for (const auto& e : v.session->media) {
            const fs::path path = e.value->path;
            named.insert((path.is_absolute() ? path.lexically_normal() : path).generic_string());
        }
    });
    std::lock_guard sidecars(hashes_->sidecars());
    return scratchSession_->moveMedia(head().project->mediaDir, to, named, publish, warnings);
}

namespace {

fs::path comparable(const fs::path& p) {
    std::error_code ec;
    fs::path c = fs::weakly_canonical(p, ec);
    return ec ? p.lexically_normal() : c;
}

}  // namespace

// Only regular files directly in a real rec/ directory: recovery rewrites
// headers, so nothing reached through a link is touched.
bool EngineApp::inRecordDir(const fs::path& file) const {
    std::error_code ec;
    const fs::path dir = recordDir();
    return fs::is_directory(fs::symlink_status(dir, ec)) &&
           fs::is_regular_file(fs::symlink_status(file, ec)) &&
           fs::equivalent(file.parent_path(), dir, ec) && !ec;
}

std::vector<RecoverableInfo> EngineApp::recoverable(std::vector<RecordingWarning>* warnings) const {
    std::vector<RecoverableInfo> out;
    const fs::path dir = recordDir();
    std::error_code ec;
    if (!fs::is_directory(fs::symlink_status(dir, ec))) return out;
    // Every file a version uses, resolved the way plans resolve media.
    std::set<fs::path> used;
    const fs::path projectDir = this->projectDir();
    versions().forEachVersion([&](const model::Version& v) {
        for (const auto& e : v.session->media) {
            const fs::path p = e.value->path;
            if (p.is_absolute()) {
                used.insert(comparable(p));
            } else {
                used.insert(comparable(projectDir / v.session->project->mediaDir / p));
                used.insert(comparable(projectDir / p));
            }
        }
    });
    for (const fs::path& f : transport_.recordingFiles()) used.insert(comparable(f));
    for (const fs::path& f : file_.journals) used.insert(comparable(f));
    std::vector<fs::path> files;
    for (auto it = fs::directory_iterator(dir, ec); !ec && it != fs::directory_iterator();
         it.increment(ec))
        if (it->path().extension() == ".wav" || detail::isMidiJournal(it->path()))
            files.push_back(it->path());
    std::sort(files.begin(), files.end());
    const fs::path media = mediaDir();
    for (const fs::path& f : files) {
        if (used.count(comparable(f))) continue;
        const RecordingCheck check = checkRecording(head(), dir, f, recoveryRoot());
        if (!check.usable()) {
            if (warnings && check.problem) {
                const Error& e = *check.problem;
                warnings->push_back({e.code, e.message, e.path, e.hint,
                                     check.side ? check.side->track.str() : std::string(),
                                     f.lexically_relative(media).generic_string()});
            }
            continue;
        }
        const detail::RecordingInfo* side = &*check.side;
        RecoverableInfo r;
        r.file = f.lexically_relative(media).generic_string();
        r.track = side->track.str();
        r.startSeconds = static_cast<double>(side->startSample) / side->sampleRate;
        if (check.midi) {
            r.seconds = static_cast<double>(check.midi->frames) / check.midi->sampleRate;
            r.midiEvents = static_cast<std::int64_t>(check.midi->midi.size());
        } else {
            r.seconds = static_cast<double>(check.wav->fileFrames) / check.wav->sampleRate;
            r.channels = check.wav->channels;
        }
        out.push_back(std::move(r));
    }
    return out;
}

Result<std::vector<RecordedInfo>> EngineApp::recover(const std::vector<std::string>& files,
                                                     std::optional<Id> track,
                                                     std::vector<RecordingWarning>* warnings) {
    std::vector<RecordingWarning> skipped;
    const std::vector<RecoverableInfo> all = recoverable(&skipped);
    if (warnings) warnings->insert(warnings->end(), skipped.begin(), skipped.end());
    auto warn = [&](const Error& e, const fs::path& file, std::string trackName = {}) {
        skipped.push_back({e.code, e.message, e.path, e.hint, std::move(trackName), file.string()});
        if (warnings) warnings->push_back(skipped.back());
    };
    std::vector<const RecoverableInfo*> chosen;
    if (files.empty()) {
        for (const RecoverableInfo& r : all) chosen.push_back(&r);
        if (chosen.empty() && skipped.empty())
            return Error(
                "recover.nothing", "there are no recordings to recover", {},
                "use project.recoverable to list recordings before calling project.recover");
    }
    for (std::size_t i = 0; i < files.size(); ++i) {
        const fs::path want = fs::path(files[i]).lexically_normal();
        auto it = std::find_if(all.begin(), all.end(),
                               [&](const RecoverableInfo& r) { return fs::path(r.file) == want; });
        if (it == all.end() &&
            std::any_of(skipped.begin(), skipped.end(),
                        [&](const RecordingWarning& w) { return fs::path(w.file) == want; }))
            continue;
        if (it == all.end())
            return Error("recover.unknown_file", files[i] + " is not a recording to recover",
                         "/files/" + std::to_string(i), "project.recoverable lists them");
        if (std::find(chosen.begin(), chosen.end(), &*it) != chosen.end())
            return Error("recover.duplicate_file", files[i] + " is listed twice",
                         "/files/" + std::to_string(i),
                         "remove the duplicate entry from files; include each project.recoverable "
                         "path only once");
        chosen.push_back(&*it);
    }
    const model::Session& s = head();
    std::vector<RecordedTake> takes;
    for (const RecoverableInfo* r : chosen) {
        RecordedTake t;
        t.file = mediaDir() / r->file;
        // Again, as the preflight and the listing ask: it may have changed.
        const RecordingCheck check = checkRecording(s, recordDir(), t.file, recoveryRoot());
        if (!check.usable() && !check.problem)  // gone or replaced since it was listed
            return Error("recover.unknown_file", r->file + " is not a recording to recover", {},
                         "choose a file listed by project.recoverable for the current project");
        if (!check.usable()) {
            warn(*check.problem, r->file, r->track);
            continue;
        }
        const detail::RecordingInfo* side = &*check.side;
        if (check.midi) {  // placed as stop places it (ADR-0080)
            t = *check.midi;
            // Note Out addresses of routes this project no longer has: the
            // events stay, unaddressed. Each voice keeps its own identity
            // (numbered below a device's -1), so overlapping notes of one
            // pitch still pair as stop paired them.
            std::map<std::pair<model::Id, int>, int> unaddressed;
            for (RecordedMidiEvent& e : t.midi)
                if (e.route != model::Id{} && !s.routes.find(e.route)) {
                    const auto [it, added] = unaddressed.try_emplace(
                        {e.route, e.voice}, -2 - static_cast<int>(unaddressed.size()));
                    (void)added;
                    e.route = {};
                    e.voice = it->second;
                }
        }
        t.punch = side->punch.value_or(RecordedPunch{});
        t.track = track.value_or(side->track);
        if (!s.tracks.find(t.track))
            return Error("recover.no_track",
                         r->file + " was recorded on " + t.track.str() + ", which is gone",
                         "/track", "give a track to put it on");
        // A master's own recordings recover onto it (ADR-0057: audio items).
        if (s.tracks.find(t.track)->type == model::StripType::Buss)
            return Error("track.strip_type", "recover recordings onto a channel or master",
                         "/track", "choose a child channel of the buss instead");
        if (!check.midi) {
            t.frames = static_cast<std::int64_t>(check.wav->fileFrames);
            t.startSample = side->startSample;
            t.sampleRate = side->sampleRate;
            t.segments = side->segments;  // loop passes, when the recording ended normally
            t.loop = {side->loopStart, side->loopEnd};
        }
        takes.push_back(std::move(t));
    }
    for (auto it = takes.begin(); it != takes.end();) {
        RecordedTake& t = *it;
        if (t.isMidi) {  // nothing to repair; checked just above
            ++it;
            continue;
        }
        if (!inRecordDir(t.file))  // replaced since it was listed
            return Error("recover.unknown_file", t.file.string() + " is not a recording to recover",
                         {}, "choose a file listed by project.recoverable for the current project");
        // Checked again right before the header is rewritten.
        Status inside = detail::recoveryFileInside(recoveryRoot(), t.file);
        auto frames = inside ? audio::repairWavStream(t.file)
                             : Result<std::uint64_t>(std::move(inside).error());
        if (!frames) {
            warn(frames.error(), t.file.lexically_relative(mediaDir()), t.track.str());
            it = takes.erase(it);
            continue;
        }
        t.frames = std::min(t.frames, static_cast<std::int64_t>(*frames));
        const auto journal = detail::audioJournalPath(t.file);
        std::error_code ec;
        if (fs::is_regular_file(fs::symlink_status(journal, ec))) t.journal = journal;
        // Keep trusted placement after the next save retires the journal.
        detail::RecordingInfo side{t.track,    t.startSample, t.sampleRate,
                                   t.segments, t.loop.start,  t.loop.end};
        side.frames = t.frames;
        side.punch = t.punch;
        auto metadata = detail::writeSidecar(t.file, side);
        if (!metadata) {
            warn(metadata.error(), t.file.lexically_relative(mediaDir()), t.track.str());
            it = takes.erase(it);
            continue;
        }
        ++it;
    }
    return commitTakes(takes, "recover", false);  // recovery puts files back: it never stacks
}

}  // namespace supple::engine

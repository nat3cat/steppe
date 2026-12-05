// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Recordings left by a crash, unsaved sessions left behind (ADR-0078) and scratch media.
#include "app_internal.h"
#include "audition_loader.h"
#include "clip_launcher.h"
#include "file_platform.h"
#include "launch_commit.h"
#include "media_files.h"
#include "module_library.h"
#include "rack_runtime.h"
#include "runtime_protection.h"
#include "session_lock.h"
#include "source_preparation.h"
#include "supple/engine/app.h"
#include "supple/model/comp.h"
#include "supple/model/freeze.h"
#include "supple/model/groups.h"
#include "supple/model/numeric.h"
#include "suspects.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <functional>
#include <iterator>
#include <mutex>
#include <numbers>
#include <set>
#include <string_view>
#include <thread>
#include <tuple>

#include "supple/audio/audio_file.h"
#include "supple/audio/wav_stream.h"
#include "supple/base/closest.h"
#include "supple/base/files.h"
#include "supple/base/sha256.h"
#include "supple/clap/semantic_params.h"
#include "supple/diagnostics/reports.h"
#include "supple/dsp/oversampler.h"
#include "supple/engine/jack.h"
#include "supple/model/env_shape.h"
#include "supple/model/project_file.h"
#include "supple/model/schemas.h"
#include "supple/product.h"

#include "../../dsp-commands/script_library.h"
#include "meters.h"
#include "recording.h"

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

Status EngineApp::replayMayWriteMedia() {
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
    if (mergeCreated_)  // a failed merge removes them (after its files)
        mergeCreated_->insert(mergeCreated_->begin(), made.begin(), made.end());
    return okStatus();
}

fs::path EngineApp::recoveryRoot() const {
    return projectPath_.empty() ? options_.scratchDir : fs::path();
}

fs::path EngineApp::projectDir() const {
    return projectPath_.empty() ? options_.scratchDir : projectPath_.parent_path();
}

namespace {
bool within(const fs::path& inner, const fs::path& outer) {
    std::error_code ec;
    const fs::path a = fs::weakly_canonical(inner, ec), b = fs::weakly_canonical(outer, ec);
    const auto rel = a.lexically_relative(b);
    return !rel.empty() && *rel.begin() != "..";
}
}  // namespace

void EngineApp::clearScratch() {
    const fs::path& scratch = options_.scratchDir;
    // Only an unsaved project's: once saved, its recordings moved beside the
    // file (or, if that failed, are still here and must stay).
    if (!projectPath_.empty() || scratch.empty() || scratch == scratch.root_path()) return;
    if (within(options_.workdir, scratch)) return;
    if (scratchLock_) {
        scratchLock_->releaseAndRemove();
        scratchLock_.reset();
    }
    std::error_code ec;
    fs::remove_all(scratch, ec);
}

// --- unsaved projects left behind (ADR-0078) --------------------------------------------------

namespace {
// The numbered autosaves in `folder`, newest first.
std::vector<fs::path> autosavesIn(const fs::path& folder) {
    std::vector<std::pair<std::uint64_t, fs::path>> found;
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
        if (const auto n = autosaveIndex(it->path().filename().string());
            n && it->is_regular_file(ec))
            found.push_back({*n, it->path()});
    std::sort(found.begin(), found.end(),
              [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<fs::path> out;
    for (auto& f : found) out.push_back(std::move(f.second));
    return out;
}

// Whether `folder` holds anything but its lock file (empty folders do not
// count), and the size of its files.
bool sessionContent(const fs::path& folder, std::int64_t* bytes = nullptr) {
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

// Recordings with a sidecar in <folder>/<mediaDir>/rec that no path in
// `used` (relative to the media folder) names.
std::int64_t leftoverRecordings(const fs::path& folder, const fs::path& rec,
                                const std::set<std::string>& used) {
    std::int64_t n = 0;
    std::error_code ec;
    if (!detail::resolvedInside(folder, rec)) return 0;  // not the session's: never looked at
    for (fs::directory_iterator it(rec, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path& f = it->path();
        if (detail::isMidiJournal(f)) {  // ADR-0080: no sidecar; the journal says it all
            if (!fs::is_regular_file(fs::symlink_status(f, ec))) continue;
            // Counted as recovery would place it: only with something played.
            if (auto c = detail::readMidiJournal(f, rec); c && !c->events.empty()) ++n;
            continue;
        }
        if (f.extension() != ".wav" || !it->is_regular_file(ec)) continue;
        if (used.count(("rec" / f.filename()).generic_string())) continue;
        const auto journal = detail::audioJournalPath(f);
        if (fs::symlink_status(journal, ec).type() != fs::file_type::not_found) {
            auto side = detail::readAudioJournal(f, rec);
            auto wav = audio::inspectWavStream(f);
            if (side && side->frames && *side->frames > 0 && wav && wav->fileFrames > 0) ++n;
            continue;
        }
        std::error_code sideError;  // a sidecar recovery would read: regular, inside
        if (detail::recoveryFileInside(rec, f) &&
            detail::recoveryFileInside(rec, detail::sidecarPath(f)) &&
            fs::is_regular_file(fs::status(detail::sidecarPath(f), sideError)))
            ++n;
    }
    return n;
}

// What recover() can put back from one WAV in `rec` (ADR-0014): a regular
// file directly in that real folder (recovery rewrites headers, so nothing
// reached through a link), a sidecar that reads, frames, and a placement
// inside the timeline of `s`. With `root` (an unsaved project's session
// folder), the file must resolve inside it too: nothing reached through a
// link out of the session is read or repaired. The listing, the recovery
// itself and a session's preflight all ask this, so none accepts what
// another refuses.
// A MIDI journal (ADR-0080) is checked the same way: it reads (inside its
// folder), it holds at least one event, and the take it places is inside
// the timeline; `midi` is then that take, as stop would have committed it
// up to the crash.
struct RecordingCheck {
    std::optional<detail::RecordingInfo> side;
    std::optional<audio::WavStreamInfo> wav;  // set when it can be put back
    std::optional<RecordedTake> midi;         // or this, for a MIDI journal
    std::optional<Error> problem;             // why not, when it is worth saying
    bool usable() const { return wav.has_value() || midi.has_value(); }
};

RecordingCheck checkRecording(const model::Session& s, const fs::path& rec, const fs::path& f,
                              const fs::path& root) {
    RecordingCheck out;
    std::error_code ec;
    if (!fs::is_directory(fs::symlink_status(rec, ec)) ||
        !fs::is_regular_file(fs::symlink_status(f, ec)) ||
        !fs::equivalent(f.parent_path(), rec, ec) || ec || !detail::recoveryFileInside(root, f))
        return out;
    if (detail::isMidiJournal(f)) {
        auto capture = detail::readMidiJournal(f, rec);
        if (!capture) {
            Error e = std::move(capture).error();
            e.code = "record.journal";
            if (e.path.empty()) e.path = "/";
            if (e.hint.empty()) e.hint = "skip this file; it is not a readable MIDI journal";
            out.problem = std::move(e);
            return out;
        }
        RecordedTake take = detail::placeMidi(*capture);
        out.side = detail::RecordingInfo{take.track,    take.startSample, take.sampleRate,
                                         take.segments, take.loop.start,  take.loop.end};
        out.side->punch = take.punch;
        if (take.midi.empty() || take.frames <= 0) return out;  // nothing was played
        if (auto valid = recordingBounds(s, *out.side, static_cast<std::uint64_t>(take.frames));
            !valid) {
            out.problem = valid.error();
            return out;
        }
        take.file = f;
        out.midi = std::move(take);
        return out;
    }
    // The sidecar is opened only inside the WAV's own folder (itself inside
    // `root`): a link to placement metadata elsewhere is not followed.
    const auto journal = detail::audioJournalPath(f);
    const bool journalPresent = fs::symlink_status(journal, ec).type() != fs::file_type::not_found;
    auto side = journalPresent ? detail::readAudioJournal(f, rec) : detail::readSidecar(f, rec);
    // A journal is authoritative while present: never flatten an unreadable one.
    if (!side) {
        if (journalPresent || fs::exists(detail::sidecarPath(f), ec)) {
            Error e = std::move(side).error();
            e.code = journalPresent ? "record.journal" : "record.sidecar";
            if (e.path.empty()) e.path = "/";
            if (e.hint.empty()) e.hint = "restore a valid recording sidecar or skip this file";
            out.problem = std::move(e);
        }
        return out;
    }
    out.side = *side;
    auto wav = audio::inspectWavStream(f);
    if (!wav) {
        Error e = std::move(wav).error();
        if (e.path.empty()) e.path = "/file";
        if (e.hint.empty()) e.hint = "restore the recording audio or skip this file";
        out.problem = std::move(e);
        return out;
    }
    if (side->frames)
        wav->fileFrames = std::min(wav->fileFrames, static_cast<std::uint64_t>(*side->frames));
    if (wav->fileFrames == 0) return out;
    if (auto valid = recordingBounds(s, *side, wav->fileFrames, wav->sampleRate); !valid) {
        out.problem = valid.error();
        return out;
    }
    out.wav = *wav;
    return out;
}

// Recordings in `rec` that recover() could put back into `s`.
std::int64_t usableRecordings(const model::Session& s, const fs::path& rec, const fs::path& root) {
    std::int64_t n = 0;
    std::error_code ec;
    if (!detail::resolvedInside(root, rec)) return 0;
    for (fs::directory_iterator it(rec, ec), end; !ec && it != end; it.increment(ec))
        if ((it->path().extension() == ".wav" || detail::isMidiJournal(it->path())) &&
            checkRecording(s, rec, it->path(), root).usable())
            ++n;
    return n;
}

// A recovered session's media live in its folder (ADR-0078): on each branch
// whose media_dir does not resolve inside it (resolvedInside, as it is on
// disk now: "a/../media" that does is kept), one more version puts it back
// to the default. Only a file not written by this program names such a
// folder. If the default does not resolve inside either (a link out), the
// recordings there are not recovered: recover() asks the same test.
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

constexpr std::chrono::hours kPruneAfter{1};
}  // namespace

void EngineApp::holdScratch() {
    const fs::path& scratch = options_.scratchDir;
    if (scratch.empty() || scratchLock_) return;
    // Another run may hold the lock for a moment while it looks at this
    // folder (recoverableSessions()): try again briefly.
    for (int attempt = 0; attempt < 40 && !scratchLock_; ++attempt) {
        if (attempt) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        std::error_code ec;
        fs::create_directories(scratch, ec);
        if (auto lock = detail::SessionLock::tryAcquire(scratch))
            scratchLock_ = std::make_unique<detail::SessionLock>(std::move(*lock));
    }
}

void EngineApp::releaseScratch() {
    const fs::path& scratch = options_.scratchDir;
    if (scratch.empty()) return;
    std::error_code ec;
    for (const fs::path& f : autosavesIn(scratch)) fs::remove(f, ec);
    if (scratchLock_) {
        scratchLock_->releaseAndRemove();
        scratchLock_.reset();
    }
    fs::remove(scratch, ec);  // only when empty: media whose move failed stay
}

Result<fs::path> EngineApp::sessionFolder(const std::string& session) const {
    const fs::path& own = options_.scratchDir;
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

std::vector<RecoverableSession> EngineApp::recoverableSessions(
    std::vector<RecordingWarning>* warnings) const {
    std::vector<RecoverableSession> out;
    const fs::path& own = options_.scratchDir;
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

std::int64_t EngineApp::recoverableSessionCount() const {
    const fs::path& own = options_.scratchDir;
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

void EngineApp::pruneEmptySessions() {
    const fs::path& own = options_.scratchDir;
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

Result<std::vector<EngineApp::RecoveryKeep>> EngineApp::keepForFirstSave(
    const fs::path& folder, const std::vector<RawAutosave>& raw, const std::string& path) {
    std::vector<RecoveryKeep> kept;
    auto undo = [&] {
        std::error_code ec;
        for (const RecoveryKeep& k : kept) fs::remove(k.copy, ec);
    };
    for (const auto& [name, bytes, suffix] : raw) {
        const auto data =
            std::span(reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size());
        Status written = Error("file.exists", "too many kept copies of " + name);
        for (int n = 1; n < 1000; ++n) {
            const fs::path copy =
                folder / (name + suffix + (n == 1 ? "" : "-" + std::to_string(n)) + ".keep");
            written = writeFileNew(copy, data);
            if (written) {
                kept.push_back({copy, suffix});
                break;
            }
            if (written.error().code != "file.exists") break;
        }
        if (!written) {
            undo();
            return Error(
                "recover.keep",
                "could not keep a copy of " + name +
                    ", which saving the recovered project would delete: " + written.error().message,
                path,
                "make " + folder.string() +
                    " writable (or free space) and retry; nothing was changed");
        }
    }
    return kept;
}

Status EngineApp::publishRecoveryKeeps(const fs::path& file,
                                       std::vector<schema::Warning>* warnings) {
    for (auto it = recoveryKeep_.begin(); it != recoveryKeep_.end();) {
        auto bytes =
            detail::readRecoveryFile(it->copy.parent_path(), it->copy, std::size_t(1) << 30);
        const std::string name = file.filename().string() + it->suffix;
        fs::path backup;
        Status kept = bytes ? Status(Error("file.exists", "")) : Status(bytes.error());
        for (int n = 1; bytes && !kept && kept.error().code == "file.exists" && n < 10000; ++n) {
            backup = file.parent_path() /
                     (n == 1 ? name + ".bak" : name + "-" + std::to_string(n) + ".bak");
            kept = writeFileNew(backup, *bytes);
        }
        if (!kept)
            return Error("project.history_backup",
                         "could not keep a copy of the recovered autosave before its folder is "
                         "released: " +
                             kept.error().message,
                         backup.string(),
                         "make the project folder writable, or save to another file");
        if (warnings)
            warnings->push_back({"project.history_backup",
                                 "kept the recovered session's " +
                                     std::string(it->suffix == ".pre-branches"
                                                     ? "autosave with its unrestored branches"
                                                     : "unreadable autosave") +
                                     " as " + backup.filename().string(),
                                 backup.string()});
        std::error_code ec;
        fs::remove(it->copy, ec);
        it = recoveryKeep_.erase(it);
    }
    return okStatus();
}

Result<std::vector<fs::path>> EngineApp::autosaveCandidates(const std::string& name) const {
    auto none = [] {
        return Error("recover.no_autosave", "there is no autosave newer than the saved file",
                     "/autosave", "open the project as saved; nothing was lost");
    };
    if (projectPath_.empty()) return none();
    std::error_code ec;
    // Newer than the file: numbered above its autosaved_through, or, for a
    // file without one (before 2.15), written after it.
    fs::file_time_type written{};
    if (!autosavedThrough_) {
        written = fs::last_write_time(projectPath_, ec);
        if (ec) return none();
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
        const bool asOpened = openedFile_ && openedFile_->path == projectPath_;
        const auto openedThrough = asOpened ? openedFile_->through : autosavedThrough_;
        const auto openedTime = asOpened ? openedFile_->time : written;
        if (!newer(file, openedThrough, openedTime))
            return Error("recover.no_autosave",
                         name + " is not newer than " + projectPath_.filename().string() +
                             " as it was opened",
                         "/autosave_file",
                         "open the project as saved, or omit autosave_file to open the newest "
                         "autosave newer than the file");
        candidates.push_back(file);
    } else {
        for (const fs::path& file : autosavesIn(folder))  // newest first
            if (newer(file, autosavedThrough_, written)) candidates.push_back(file);
    }
    return candidates;
}

Result<SessionRecovery> EngineApp::recoverAutosave(const std::string& name) {
    auto none = [] {
        return Error("recover.no_autosave", "there is no autosave newer than the saved file",
                     "/autosave", "open the project as saved; nothing was lost");
    };
    auto listed = autosaveCandidates(name);
    if (!listed) return std::move(listed).error();
    const std::vector<fs::path> candidates = std::move(*listed);
    const fs::path folder = autosaveDir();
    SessionRecovery out;
    // The same rule as a session's (ADR-0078): what this recovery cannot
    // fully restore is kept for the first save to publish beside the file.
    std::vector<RawAutosave> keep;
    for (const fs::path& file : candidates) {
        std::vector<schema::Warning> parsed;
        auto text = detail::readRecoveryText(folder, file, std::size_t(1) << 30);
        auto opened = text ? model::parseProjectFile(*text, &parsed, replayableStep)
                           : Result<model::OpenedProject>(text.error());
        if (!opened && !name.empty())
            return Error("recover.no_autosave", name + " cannot be read: " + opened.error().message,
                         "/autosave_file",
                         "open the project as saved, or omit autosave_file to try the others");
        if (!opened && text)
            keep.emplace_back(file.filename().string(), *text, ".unreadable-autosave");
        if (!opened) {
            out.warnings.push_back(
                {"recover.autosave",
                 file.filename().string() +
                     " cannot be read, an older autosave was tried: " + opened.error().message,
                 "/autosave", "", "", file.filename().string()});
            continue;
        }
        for (auto& w : parsed)
            out.warnings.push_back({w.code, w.message, w.path, "", "", file.filename().string()});
        if (opened->branchesDropped)
            out.warnings.push_back({"project.history",
                                    "opened main alone: the autosave's branches could not be "
                                    "restored (" +
                                        opened->branchesDropped->message + ")",
                                    "/branches", "", "", file.filename().string()});
        if (opened->branchesDropped)
            keep.emplace_back(file.filename().string(), *text, ".pre-branches");
        {  // a plug-in a crash report points at, before anything of it loads
            std::vector<schema::Warning> suspect;
            warnStoreSuspects(opened->store, &suspect);
            for (auto& w : suspect)
                out.warnings.push_back(
                    {w.code, w.message, w.path, "", "", file.filename().string()});
        }
        // Kept before anything is replaced: without the copies, the first
        // save would delete the only source of what this cannot restore.
        auto kept = keepForFirstSave(folder, keep, "/autosave");
        if (!kept) return std::move(kept).error();
        std::vector<schema::Warning> replaced;
        // The file is unchanged: what it holds, and how it was opened, stay.
        const auto fileThrough = autosavedThrough_;
        const auto fileOpened = openedFile_;
        if (Status st = replaceProject(std::move(opened->store), projectPath_, {}, &replaced);
            !st) {
            std::error_code removeError;
            for (const RecoveryKeep& k : *kept) fs::remove(k.copy, removeError);
            return std::move(st).error();
        }
        autosavedThrough_ = fileThrough;
        openedFile_ = fileOpened;
        recoveryKeep_ = std::move(*kept);
        for (auto& w : replaced) out.warnings.push_back({w.code, w.message, w.path, "", "", ""});
        out.autosave = file.filename().string();
        return out;
    }
    return none();
}

Result<SessionRecovery> EngineApp::recoverSession(const std::string& session) {
    auto folder = sessionFolder(session);
    if (!folder) return std::move(folder).error();
    auto lock = detail::SessionLock::tryAcquire(*folder);
    if (!lock)
        return Error("recover.busy", session + " belongs to an app that is running", "/session",
                     "recover it in that app, or quit that app and retry");
    if (!sessionContent(*folder))
        return Error("recover.unknown_session", "there is nothing in " + session + " to recover",
                     "/session", "use a session project.recoverable lists");
    SessionRecovery out;
    std::optional<model::VersionStore> store;
    // Raw autosaves that must outlive the first save.
    std::vector<RawAutosave> keep;
    for (const fs::path& file : autosavesIn(*folder)) {
        std::vector<schema::Warning> parsed;
        auto text = detail::readRecoveryText(*folder, file, std::size_t(1) << 30);
        auto opened = text ? model::parseProjectFile(*text, &parsed, replayableStep)
                           : Result<model::OpenedProject>(text.error());
        if (!opened && text)
            keep.emplace_back(file.filename().string(), *text, ".unreadable-autosave");
        if (!opened) {
            out.warnings.push_back(
                {"recover.autosave",
                 file.filename().string() +
                     " cannot be read, an older autosave was tried: " + opened.error().message,
                 "/session", "", "", file.filename().string()});
            continue;
        }
        for (auto& w : parsed)
            out.warnings.push_back({w.code, w.message, w.path, "", "", file.filename().string()});
        if (opened->branchesDropped)
            out.warnings.push_back({"project.history",
                                    "opened main alone: the autosave's branches could not be "
                                    "restored (" +
                                        opened->branchesDropped->message + ")",
                                    "/branches", "", "", file.filename().string()});
        if (opened->branchesDropped)
            keep.emplace_back(file.filename().string(), *text, ".pre-branches");
        {
            std::vector<schema::Warning> suspect;
            warnStoreSuspects(opened->store, &suspect);
            for (auto& w : suspect)
                out.warnings.push_back(
                    {w.code, w.message, w.path, "", "", file.filename().string()});
        }
        store = std::move(opened->store);
        out.autosave = file.filename().string();
        break;
    }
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
    auto kept = keepForFirstSave(*folder, keep, "/session");
    if (!kept) return std::move(kept).error();
    auto held = std::make_unique<detail::SessionLock>(std::move(*lock));
    std::vector<schema::Warning> replaced;
    Status replacing = (replaceProject(
        std::move(*store), {},
        [&]() -> Status {
            // The left-behind folder becomes this run's: its media resolve
            // there, autosaves continue its numbering.
            options_.scratchDir = *folder;
            scratchLock_ = std::move(held);
            return okStatus();
        },
        &replaced));
    if (!replacing) {
        std::error_code removeError;
        for (const RecoveryKeep& k : *kept) fs::remove(k.copy, removeError);
        return std::move(replacing).error();
    }
    recoveryKeep_ = std::move(*kept);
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
        auto found = sessionFolder(session);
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
        if (candidates.empty())
            return Error("recover.no_autosave", "there is no autosave newer than the saved file",
                         "/autosave", "open the project as saved; nothing was lost");
        out.source = "autosave";
    }
    out.catalogueEmpty = !catalogue_ || catalogue_->empty();
    for (const fs::path& file : candidates) {
        auto text = detail::readRecoveryText(folder, file, std::size_t(1) << 30);
        if (!text) continue;
        std::vector<schema::Warning> parsed;
        auto opened = model::parseProjectFile(*text, &parsed, replayableStep);
        if (!opened) continue;  // recover tries the next older one, so does this
        if (warnings)
            for (auto& w : parsed) warnings->push_back(std::move(w));
        out.path = file.string();
        out.autosave = file.filename().string();
        out.hash = "sha256:" + sha256Hex(*text);
        std::vector<NamedHead> heads;
        for (const auto& name : opened->store.branches())
            if (auto head = opened->store.head(name)) heads.emplace_back(name, std::move(head));
        out.plugins = gatherPlugins(heads, opened->store.branch());
        annotateSuspects(out.plugins);
        return out;
    }
    // As project.recover answers: an autosave nothing could read is "no autosave"; a session
    // with nothing readable puts back recordings only, which name no plug-in.
    if (out.source == "autosave") {
        if (!autosaveFile.empty())
            return Error("recover.no_autosave", autosaveFile + " cannot be read", "/autosave_file",
                         "open the project as saved, or omit autosave_file to try the others");
        return Error("recover.no_autosave", "there is no autosave newer than the saved file",
                     "/autosave", "open the project as saved; nothing was lost");
    }
    return out;
}

Status EngineApp::deleteSession(const std::string& session) {
    auto folder = sessionFolder(session);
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

// First save: stage and verify copies while the scratch originals remain.
// Failed relocation/publication removes only files this operation created.
void EngineApp::addScratchReader(ScratchReader reader) {
    std::lock_guard guard(scratchReadersMutex_);
    scratchReaders_.push_back(std::move(reader));
}

Status EngineApp::moveScratchMedia(const fs::path& dest, const std::function<Status()>& publish,
                                   std::vector<schema::Warning>* warnings) {
    std::lock_guard lock(recordingFinalizeMutex_);
    const fs::path from = options_.scratchDir / head().project->mediaDir;
    std::error_code ec;
    if (!fs::exists(from, ec))
        return ec ? Status{Error("project.media_move", ec.message(), {},
                                 "save to a writable project directory with sufficient space and "
                                 "keep all scratch media readable during the save")}
                  : publish();
    if (fs::equivalent(from, dest, ec)) return publish();
    ec.clear();
    // What an earlier project's first save could not remove is not this project's, unless a
    // version of this project names it (media imported in place, say): that is copied.
    std::set<std::string> referenced;
    versions_->forEachVersion([&](const model::Version& v) {
        for (const auto& e : v.session->media) {
            const fs::path named = e.value->path;
            referenced.insert(named.is_absolute() ? named.lexically_normal().generic_string()
                                                  : named.generic_string());
        }
    });
    auto leftover = [&](const fs::path& file) {
        if (referenced.count(file.lexically_relative(from).generic_string()) ||
            referenced.count(file.lexically_normal().generic_string()))
            return false;
        std::error_code error;
        const auto size = fs::file_size(file, error);
        const auto time = fs::last_write_time(file, error);
        return !error && std::any_of(scratchLeftovers_.begin(), scratchLeftovers_.end(),
                                     [&](const ScratchLeftover& old) {
                                         return old.file == file && old.size == size &&
                                                old.time == time;
                                     });
    };
    std::vector<fs::path> files;
    for (auto it = fs::recursive_directory_iterator(from, ec); !ec && it != fs::end(it);
         it.increment(ec)) {
        const auto status = it->symlink_status(ec);
        if (ec) break;
        if (fs::is_symlink(status))
            return Error("project.media_move", "scratch media contains a symlink",
                         it->path().string(),
                         "replace the scratch-media symlink with its actual media file, or save "
                         "into another project directory");
        if (fs::is_regular_file(status) && !leftover(it->path()))
            files.push_back(it->path().lexically_relative(from));
    }
    if (ec)
        return Error("project.media_move", ec.message(), from.string(),
                     "save to a writable project directory with sufficient space and keep all "
                     "scratch media readable during the save");
    std::sort(files.begin(), files.end());
    for (const auto& rel : files) {
        const auto status = fs::symlink_status(dest / rel, ec);
        if (ec && ec != std::errc::no_such_file_or_directory)
            return Error("project.media_move", ec.message(), {},
                         "save to a writable project directory with sufficient space and keep all "
                         "scratch media readable during the save");
        if (fs::exists(status))
            return Error("project.media_exists", (dest / rel).string() + " already exists", {},
                         "save into another folder; scratch media is unchanged");
        ec.clear();
    }
    fs::create_directories(dest, ec);
    if (ec)
        return Error("project.media_move", ec.message(), dest.string(),
                     "save to a writable project directory with sufficient space and keep all "
                     "scratch media readable during the save");
    static std::atomic<std::uint64_t> nextStage{0};
    fs::path stage;
    for (;;) {
        stage = dest / (".save-stage-" + std::to_string(clockMs()) + "-" +
                        std::to_string(nextStage.fetch_add(1)));
        if (fs::create_directory(stage, ec)) break;
        if (ec)
            return Error("project.media_move", ec.message(), stage.string(),
                         "save to a writable project directory with sufficient space and keep all "
                         "scratch media readable during the save");
    }
    std::vector<fs::path> placed;
    bool published = false;
    struct Cleanup {
        fs::path stage;
        std::vector<fs::path>& placed;
        bool& published;
        ~Cleanup() {
            std::error_code ignored;
            if (!published)
                for (const auto& path : placed) fs::remove(path, ignored);
            fs::remove_all(stage, ignored);
        }
    } cleanup{stage, placed, published};
    for (const auto& rel : files) {
        const auto staged = stage / rel;
        fs::create_directories(staged.parent_path(), ec);
        if (!ec) fs::copy_file(from / rel, staged, fs::copy_options::none, ec);
#if defined(_WIN32)
        if (!ec) fs::permissions(staged, fs::perms::owner_write, fs::perm_options::add, ec);
#endif
        if (ec)
            return Error("project.media_move", ec.message(), (from / rel).string(),
                         "save to a writable project directory with sufficient space and keep all "
                         "scratch media readable during the save");
        auto original = sha256File(from / rel), copied = sha256File(staged);
        if (!original || !copied || *original != *copied)
            return Error("project.media_move", "staged media verification failed", rel.string(),
                         "keep source media unchanged during the save and save into a directory "
                         "with reliable writable storage");
        SUPPLE_TRY(syncFile(staged));
    }
    for (const auto& rel : files) {
        const auto target = dest / rel;
        fs::create_directories(target.parent_path(), ec);
        if (!ec && detail::files::publishNew(stage / rel, target) != 0)
            ec = std::error_code(errno, std::generic_category());
        if (ec)
            return Error("project.media_move", ec.message(), target.string(),
                         "save to a writable project directory with sufficient space and keep all "
                         "scratch media readable during the save");
        placed.push_back(target);
        SUPPLE_TRY(syncParentDirectories(target));
    }
    auto saved = publish();
    if (!saved) {
        // Publication may already have replaced the file. Keep its audio
        // as well as the originals; rollback must never strand that project.
        if (saved.error().code == "project.sync") published = true;
        return saved;
    }
    published = true;
    // The hash workers that read these files let go of them now (a file that is open cannot be
    // removed on Windows) and read the copies instead, once this function is done.
    struct Readers {
        std::vector<std::pair<std::shared_ptr<detail::HashRead>, fs::path>> held;
        SourcePreparation* preparation = nullptr;
        std::vector<std::function<void()>> outside;  // what the outside readers gave back
        ~Readers() {
            for (auto& resume : outside)
                if (resume) resume();
            if (preparation) preparation->resume();
            for (auto& [reader, now] : held) {
                std::lock_guard guard(reader->mutex);
                reader->path = now;
                reader->held = false;
                ++reader->generation;
                reader->wake.notify_all();
            }
        }
    } readers;
    // So does the worker that decodes the media for the plan: it stops reading the old files and
    // is asked again, for the new place, when the save has changed the head.
    if (sourcePreparation_) {
        sourcePreparation_->pause();
        readers.preparation = sourcePreparation_.get();
    }
    // And the file audition's decoder, if it is reading a file now (a decoded voice is in memory).
    if (auditionLoader_ && auditionDecoding_) {
        stopAudition();
        auditionLoader_->waitIdle();
    }
    // And the readers outside the engine (the GUI's waveform worker), each of which returns when it
    // has let go of the files under the folder.
    {
        std::lock_guard guard(scratchReadersMutex_);
        for (const auto& reader : scratchReaders_) readers.outside.push_back(reader(from));
    }
    for (const auto& weak : hashReads_)
        if (auto reader = weak.lock()) {
            std::lock_guard guard(reader->mutex);
            if (!within(reader->path, from)) continue;
            reader->in.close();
            reader->held = true;
            readers.held.emplace_back(reader, dest / reader->path.lexically_relative(from));
        }
    // What stays is said, not ignored: the project already points at the copies.
    std::vector<ScratchLeftover> fresh;
    std::vector<fs::path> emptyDirs;
    for (const auto& rel : files) {
        ec.clear();
        fs::remove(from / rel, ec);
        if (ec && ec != std::errc::no_such_file_or_directory) {
            std::error_code stat;
            fresh.push_back({from / rel, fs::file_size(from / rel, stat),
                             fs::last_write_time(from / rel, stat)});
            if (warnings)
                warnings->push_back(
                    {"project.media_leftover",
                     "the recording was copied to " + (dest / rel).string() +
                         ", which the project uses, but its scratch copy could not be removed: " +
                         ec.message() + "; delete it by hand",
                     (from / rel).string()});
        }
        for (auto parent = (from / rel).parent_path(); parent != from && within(parent, from);
             parent = parent.parent_path())
            emptyDirs.push_back(parent);
    }
    // Files an earlier first save could not remove: tried again, silently (they were reported).
    for (auto old = scratchLeftovers_.begin(); old != scratchLeftovers_.end();) {
        ec.clear();
        fs::remove(old->file, ec);
        if (!ec || ec == std::errc::no_such_file_or_directory) {
            for (auto parent = old->file.parent_path(); parent != from && within(parent, from);
                 parent = parent.parent_path())
                emptyDirs.push_back(parent);
            old = scratchLeftovers_.erase(old);
        } else {
            ++old;
        }
    }
    scratchLeftovers_.insert(scratchLeftovers_.end(), fresh.begin(), fresh.end());
    std::sort(emptyDirs.begin(), emptyDirs.end(),
              [](const auto& a, const auto& b) { return a.native().size() > b.native().size(); });
    emptyDirs.erase(std::unique(emptyDirs.begin(), emptyDirs.end()), emptyDirs.end());
    auto holdsLeftover = [&](const fs::path& dir) {
        return std::any_of(scratchLeftovers_.begin(), scratchLeftovers_.end(),
                           [&](const ScratchLeftover& old) { return within(old.file, dir); });
    };
    for (const auto& dir : emptyDirs) {
        ec.clear();
        fs::remove(dir, ec);
        if (ec && ec != std::errc::no_such_file_or_directory && !holdsLeftover(dir) && warnings)
            warnings->push_back({"project.media_leftover",
                                 "the scratch folder could not be removed: " + ec.message(),
                                 dir.string()});
    }
    ec.clear();
    fs::remove(from, ec);
    ec.clear();
    fs::remove(options_.scratchDir, ec);  // only when empty
    return {};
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
    versions_->forEachVersion([&](const model::Version& v) {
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
    for (const fs::path& f : recordingFiles_) used.insert(comparable(f));
    for (const fs::path& f : recordingJournalsPending_) used.insert(comparable(f));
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

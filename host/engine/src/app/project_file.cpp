// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "app/project_file.h"
#include <algorithm>
#include <new>
#include <span>
#include <string_view>
#include <utility>
#include "app/autosaves.h"
#include "project/media_files.h"
#include "project/media_stage.h"
#include "recording/recording_files.h"
#include "supple/audio/wav_stream.h"
#include "supple/base/files.h"
#include "supple/engine/commands.h"
#include "supple/engine/edit_history.h"

namespace supple::engine {
namespace fs = std::filesystem;

Status replayableStep(const model::Invocation& step) {
    return EditHistory::replayable(engineCommands(), step);
}

bool sameFile(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    return fs::equivalent(a, b, ec) && !ec;
}

bool holds(const std::vector<fs::path>& files, const fs::path& file) {
    return std::any_of(files.begin(), files.end(),
                       [&](const fs::path& f) { return sameFile(f, file); });
}

Result<std::string> projectText(const std::function<std::string()>& serialize, std::size_t most) {
    if (most == 0) most = model::kMaxProjectBytes;
    try {
        std::string text = serialize();
        if (text.size() <= most) return text;
        return Error("project.too_large",
                     "the project file would be " + std::to_string(text.size() >> 20) +
                         " MiB, more than can be opened again (" + std::to_string(most >> 20) +
                         " MiB)",
                     {},
                     "save without history, or let the plug-ins that hold samples in their state "
                     "load them from files");
    } catch (const std::bad_alloc&) {
        return Error("project.memory", "there is no memory to write the project", {},
                     "close other programs, then save again");
    }
}

Status publishProject(const fs::path& path, const std::string& text) {
    auto written = writeFileAtomic(path, text);
    if (!written && written.error().code != "file.sync_published") return written;
    auto confirmed = written ? syncFile(path) : written;
    if (confirmed) confirmed = syncParentDirectories(path);
    if (!confirmed)
        return Error("project.sync", confirmed.error().message, path.string(),
                     "the project may already exist; originals and copied media are kept; "
                     "check storage before retrying the save");
    return okStatus();
}

void FileOnDisk::noteOpened() {
    opened.reset();
    std::error_code ec;
    if (path.empty()) return;
    if (const auto time = fs::last_write_time(path, ec); !ec) opened = {path, time, through};
}

// The file at `saving` may be the only copy of branches that could not be restored from it when it
// was opened: a copy goes beside it before the project, with main alone, is written over it.
Status FileOnDisk::keepUnreadBranches(const fs::path& saving,
                                      std::vector<schema::Warning>* warnings) {
    std::error_code ec;
    if (branchesUnread.empty() || !fs::exists(saving, ec) ||
        !fs::equivalent(saving, branchesUnread, ec))
        return okStatus();
    const auto copy = keepCopy(saving, saving.parent_path(),
                               saving.filename().string() + ".pre-branches", ".bak");
    if (!copy)
        return Error("project.history_backup",
                     "could not keep a copy of the file before saving over its unreadable "
                     "branches: " +
                         copy.error().message,
                     saving.string(), "make the project folder writable, or save to another file");
    if (warnings)
        warnings->push_back(
            {"project.history_backup",
             "kept the file with its unreadable branches as " + copy->filename().string(),
             copy->string()});
    branchesUnread.clear();
    return okStatus();
}

Status FileOnDisk::publishKeeps(const fs::path& saving, std::vector<schema::Warning>* warnings) {
    while (!keeps.empty()) {
        const Keep& keep = keeps.front();
        const Status inside = detail::recoveryFileInside(keep.file.parent_path(), keep.file);
        const auto backup = inside ? keepCopy(keep.file, saving.parent_path(),
                                              saving.filename().string() + keep.kind, ".bak")
                                   : Result<fs::path>(inside.error());
        if (!backup && backup.error().code == "file.unreadable") {
            // Its folder stays with it (ScratchSession::release).
            if (warnings)
                warnings->push_back({"project.history_backup",
                                     "an autosave that could not be read stays where it is: " +
                                         backup.error().message,
                                     keep.file.string()});
            keeps.erase(keeps.begin());
            continue;
        }
        if (!backup)
            return Error("project.history_backup",
                         "could not keep a copy of the recovered autosave before its folder is "
                         "released: " +
                             backup.error().message,
                         saving.string(),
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
        fs::remove(keep.file, ec);
        keeps.erase(keeps.begin());
    }
    return okStatus();
}

namespace {
fs::path audioJournalWave(const fs::path& journal) {
    auto stem = journal.filename().string();
    stem.resize(stem.size() - std::string_view(".audio.jsonl").size());
    return journal.parent_path() / (stem + ".wav");
}
}  // namespace

Status checkpointJournals(const std::vector<fs::path>& journals) {
    for (const auto& journal : journals) {
        if (!detail::isAudioJournal(journal)) continue;
        const auto wav = audioJournalWave(journal);
        // A prior writer sync may have failed; never retire its recovery
        // metadata on the strength of a durable project but volatile audio.
        SUPPLE_TRY(syncFile(wav));
        SUPPLE_TRY(syncParentDirectories(wav));
    }
    return okStatus();
}

std::vector<fs::path> retireJournals(const std::vector<fs::path>& journals) {
    std::vector<fs::path> gone;
    for (const fs::path& journal : journals) {
        if (detail::isAudioJournal(journal)) {
            const auto wav = audioJournalWave(journal);
            auto side = detail::readSidecar(wav, wav.parent_path());
            // Metadata failure leaves the journal, including across retry.
            if (!side || !side->frames) {
                const auto inspected = audio::inspectWavStream(wav);
                if (!inspected || inspected->fileFrames != 0) continue;
            }
        }
        std::error_code ec;
        fs::remove(journal, ec);
        if (!ec) gone.push_back(journal);
    }
    return gone;
}

void ProjectFile::forgetJournals(const std::vector<fs::path>& gone) {
    std::erase_if(journals, [&](const fs::path& journal) {
        return std::find(gone.begin(), gone.end(), journal) != gone.end();
    });
}

void ProjectFile::moveJournals(const fs::path& from, const fs::path& to,
                               const std::function<bool(const fs::path&)>& came) {
    std::vector<fs::path> kept;
    for (const fs::path& journal : journals) {
        const fs::path rel = journal.lexically_relative(from);
        if (rel.empty() || *rel.begin() == "..")
            kept.push_back(journal);
        else if (const fs::path moved = to / rel; came(moved))
            kept.push_back(moved);
    }
    journals = std::move(kept);
}

Status FileOnDisk::copyMedia(MediaStage& stage) {
    auto files = detail::filesToCopy(stage.from(), stage.to());
    for (int round = 0; files; ++round) {
        SUPPLE_TRY(stage.make(*files));
        // A worker may write a take's sidecar meanwhile, which is then made anew.
        if (round == 3 || stage.made(*files)) break;
        files = detail::filesToCopy(stage.from(), stage.to());
    }
    if (!files) return files.error();
    const Status placed = stage.place(*files);
    for (const fs::path& file : stage.placed())
        if (!holds(unpublishedCopies, file)) unpublishedCopies.push_back(file);
    return placed;
}
}  // namespace supple::engine

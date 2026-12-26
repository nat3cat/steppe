// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>
#include "supple/base/result.h"
#include "supple/model/project_file.h"
#include "supple/model/versions.h"
#include "supple/schema/schema.h"

namespace supple::engine {
class MediaStage;

// Whether a merge may run a saved step again (ADR-0008). Every project file the engine reads,
// opened, listed or recovered, checks its steps with this.
Status replayableStep(const model::Invocation& step);

// Audio/MIDI journals (ADR-0014) of committed takes. Any thread.
// Puts the audio they describe on the disk, before a file names it.
Status checkpointJournals(const std::vector<std::filesystem::path>& journals);
// A file holds their takes: removes them and returns those that are gone. One stays while its
// recording's own metadata is not whole.
std::vector<std::filesystem::path> retireJournals(
    const std::vector<std::filesystem::path>& journals);

// The open project's file as it is on the disk, and what this run still owes it. None of it depends
// on the versions that are open: recovering an autosave over the project keeps it whole.
struct FileOnDisk {
    std::filesystem::path path;  // empty while unsaved
    // Its autosaved_through: an autosave numbered above it is newer than the file (ADR-0078).
    // Absent for a file without one, whose autosaves go by file time.
    std::optional<std::uint64_t> through;
    // The file as the project was opened, first saved or saved under a new path: a named autosave
    // must be newer than that to be recovered.
    struct Opened {
        std::filesystem::path path;
        std::filesystem::file_time_type time;
        std::optional<std::uint64_t> through;
    };
    std::optional<Opened> opened;
    // Notes the file at `path` as the one opened.
    void noteOpened();

    // A file whose branches could not be restored when it was opened: the first save over it keeps
    // a copy.
    std::filesystem::path branchesUnread;
    Status keepUnreadBranches(const std::filesystem::path& saving,
                              std::vector<schema::Warning>* warnings);

    // Raw files a recovery must not lose: an autosave whose branches were not restored, or one
    // that could not be read at all. Each is a copy beside the autosaves (a name rotation leaves
    // alone), published beside the file by the first save as <file><kind>.bak before the autosaves
    // go, then removed.
    struct Keep {
        std::filesystem::path file;
        std::string kind;  // ".pre-branches", ".unreadable-autosave"
    };
    std::vector<Keep> keeps;
    Status publishKeeps(const std::filesystem::path& saving,
                        std::vector<schema::Warning>* warnings);

    // What a save as copied into another media folder, until its file is published: when that
    // fails, a retry finds these already there, yet they are still this project's copies.
    std::vector<std::filesystem::path> unpublishedCopies;
    // Gives a save into another folder its own copy of the media; the old file keeps its own.
    Status copyMedia(MediaStage& stage);
};

// With what ties the open versions to that file. Another project starts with a new one, and so does
// an autosave opened over it.
struct ProjectFile : FileOnDisk {
    model::VersionStore::Heads heads;  // the versions it holds
    // What running plug-ins had beside those when it was saved (PluginEdits::unsaid). An autosave
    // that comes later has it too.
    std::vector<model::HeldSettings> held;

    // Journals of takes committed in this project and not yet in a saved file or autosave: not
    // leftovers; deleted once one is.
    std::vector<std::filesystem::path> journals;
    void forgetJournals(const std::vector<std::filesystem::path>& gone);

    // The media folder moved with a save: a journal in `from` is now in `to` when `came` says that
    // file is this save's, and is no longer this project's otherwise.
    void moveJournals(const std::filesystem::path& from, const std::filesystem::path& to,
                      const std::function<bool(const std::filesystem::path& moved)>& came);
};

// Whether two spellings name one file, as the file system says: through `.`, links or a
// case-insensitive file system. A path where no file is names no other's.
bool sameFile(const std::filesystem::path& a, const std::filesystem::path& b);
bool holds(const std::vector<std::filesystem::path>& files, const std::filesystem::path& file);

// A project file's text, made by `serialize`. "project.too_large" for one that could not be opened
// again: nothing may be written over the file before it then. `most` 0: model::kMaxProjectBytes.
// "project.memory" when there is no room to make it.
Result<std::string> projectText(const std::function<std::string()>& serialize, std::size_t most);

// Writes a project file: whole, or as it was, and on the disk when this succeeds. "project.sync"
// when it is written but may not survive a power loss.
Status publishProject(const std::filesystem::path& path, const std::string& text);
}  // namespace supple::engine

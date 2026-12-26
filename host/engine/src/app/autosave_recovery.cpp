// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "app/autosave_recovery.h"
#include <algorithm>
#include <utility>
#include "app/autosaves.h"
#include "app/plugin_suspects.h"
#include "project/media_files.h"

namespace supple::engine {
namespace fs = std::filesystem;

Error noAutosave() {
    return Error("recover.no_autosave", "there is no autosave newer than the saved file",
                 "/autosave", "open the project as saved; nothing was lost");
}

Result<std::vector<fs::path>> autosaveCandidates(const ProjectFile& project,
                                                 const std::string& name) {
    if (project.path.empty()) return noAutosave();
    if (name.empty()) return autosavesAfter(project.path, project.through);
    // A named one is the one that was offered: it must be newer than the file as this project was
    // opened, so a save since (the question before opening it offers Save) does not make it
    // unopenable, and a name offered for another project opens nothing older in this one.
    std::error_code ec;
    const fs::path file = autosaveFolder(project.path) / name;
    if (!autosaveIndex(name) || fs::path(name).filename() != fs::path(name) ||
        !fs::is_regular_file(fs::symlink_status(file, ec)))
        return Error("recover.no_autosave", name + " is not an autosave of this project",
                     "/autosave_file",
                     "omit autosave_file to open the newest autosave newer than the file");
    SavedFile opened{project.through, {}};
    if (project.opened && project.opened->path == project.path)
        opened = {project.opened->through, project.opened->time};
    else if (!opened.through)
        opened.time = fs::last_write_time(project.path, ec);
    if (ec || !isNewer(file, opened))
        return Error(
            "recover.no_autosave",
            name + " is not newer than " + project.path.filename().string() + " as it was opened",
            "/autosave_file",
            "open the project as saved, or omit autosave_file to open the newest "
            "autosave newer than the file");
    return std::vector{file};
}

RecoveredAutosave readForRecovery(const fs::path& folder, const std::vector<fs::path>& files,
                                  const std::string& path, PluginSuspects& crashed,
                                  std::vector<RecordingWarning>& warnings) {
    RecoveredAutosave out;
    auto read = firstReadable(folder, files, [&](const fs::path& file, const Error& why) {
        const std::string name = file.filename().string();
        // What is no file of this folder is left alone.
        std::error_code ec;
        if (why.code != "recover.outside" && why.code != "recover.not_file" && fs::exists(file, ec))
            out.keep.push_back({file, ".unreadable-autosave"});
        out.failure = why;
        warnings.push_back({"recover.autosave",
                            name + " cannot be read, an older autosave was tried: " + why.message,
                            path, "", "", name});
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
        out.keep.push_back({read->file, ".pre-branches"});
    }
    // A plug-in a crash report points at, before anything of it loads.
    std::vector<schema::Warning> suspects;
    crashed.warnOf(read->project.store, &suspects);
    warn(suspects);
    out.store = std::move(read->project.store);
    return out;
}

Result<std::vector<ProjectFile::Keep>> keepForFirstSave(
    const fs::path& folder, const std::vector<ProjectFile::Keep>& autosaves,
    const std::vector<ProjectFile::Keep>& already, const std::string& path) {
    std::vector<ProjectFile::Keep> kept;
    for (const ProjectFile::Keep& autosave : autosaves) {
        const std::string name = autosave.file.filename().string();
        std::error_code same;
        if (std::any_of(already.begin(), already.end(), [&](const ProjectFile::Keep& keep) {
                return keep.kind == autosave.kind &&
                       (fs::equivalent(keep.file, autosave.file, same) ||
                        detail::sameBytes(keep.file, autosave.file));
            }))
            continue;
        const auto copy = keepCopy(autosave.file, folder, name + autosave.kind, ".keep");
        if (copy) {
            kept.push_back({*copy, autosave.kind});
            continue;
        }
        std::error_code ec;
        for (const auto& k : kept) fs::remove(k.file, ec);
        const std::string cure = copy.error().code == "file.unreadable"
                                     ? copy.error().hint
                                     : "make " + folder.string() + " writable (or free space)";
        return Error(
            "recover.keep",
            "could not keep a copy of " + name +
                ", which saving the recovered project would delete: " + copy.error().message,
            path, cure + " and retry; nothing was changed");
    }
    return kept;
}
}  // namespace supple::engine

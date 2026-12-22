// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Opening an autosave in place of what is lost, without losing what it cannot restore (ADR-0078).
#pragma once
#include <filesystem>
#include <optional>
#include <string>
#include <vector>
#include "app/project_file.h"
#include "supple/base/result.h"
#include "supple/engine/transport_control.h"
#include "supple/model/versions.h"

namespace supple::engine {
class PluginSuspects;

// "recover.no_autosave": none is newer than the saved file.
Error noAutosave();
// The autosaves of `project` to try, newest first: those newer than its file, or the one `name`
// offers.
Result<std::vector<std::filesystem::path>> autosaveCandidates(const ProjectFile& project,
                                                              const std::string& name);

// An autosave as it is on disk.
struct RawAutosave {
    std::string name, bytes;
    std::string kind;  // ProjectFile::Keep's
};
// What a recovery found. Without a store none of the files opens, and `failure` says why the last
// did not.
struct RecoveredAutosave {
    std::optional<model::VersionStore> store;
    std::string name;
    std::vector<RawAutosave> keep;  // what the store does not restore
    std::optional<Error> failure;
};
// The first of `files` in `folder` that opens. `path`: the argument a warning is about.
RecoveredAutosave readForRecovery(const std::filesystem::path& folder,
                                  const std::vector<std::filesystem::path>& files,
                                  const std::string& path, PluginSuspects& crashed,
                                  std::vector<RecordingWarning>& warnings);
// Copies each into `folder` out of the autosave rotation, all or none ("recover.keep" at `path`):
// before a recovery replaces anything, as the first save deletes the autosaves. Not again what is
// among `already`, from an earlier recovery.
Result<std::vector<ProjectFile::Keep>> keepForFirstSave(
    const std::filesystem::path& folder, const std::vector<RawAutosave>& raw,
    const std::vector<ProjectFile::Keep>& already, const std::string& path);
}  // namespace supple::engine

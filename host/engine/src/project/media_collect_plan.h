// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
// What project.media.collect would do: the active branch's media sources, which of them lie outside
// the project folder, and the names their copies would get in its media folder.
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include "app/background_job.h"
#include "supple/engine/app.h"

namespace supple::engine::media_collect {

// The edit that points sources at files of the media folder.
inline constexpr const char* kCommit = "project.media.collect.commit";
// A source and the file it is to name, with the bytes both files hold.
struct Link {
    model::Id source;
    std::string from, to, hash;
    // The new file is other audio (project.media.locate): the source gets its hash, format and
    // length too.
    std::optional<bool> otherContent = {};
};
json::Value commitArgs(std::vector<Link> links);
struct Copy {
    std::filesystem::path from;
    std::string name, hash;  // in the media folder
};
struct Plan {
    json::Value report;  // the command's answer, with the plan_hash that approves it
    std::vector<Link> links;
    std::filesystem::path media;
    std::vector<Copy> copies;
    std::optional<Error> blocked;  // why it cannot be done
};

// The song a check reads, as it was: a worker reads it while the project goes on.
struct Song {
    std::filesystem::path file, root, media;  // the project file, its folder, the media folder
    model::VersionStore::Heads heads;
    model::Session head;
    std::vector<std::pair<std::string, std::shared_ptr<const model::Session>>> otherHeads;
    bool unsaved = false;
};
Result<Song> songOf(const EngineApp& app);
// Reads every file the plan needs to know; writes nothing.
Result<Plan> check(const Song& song, const JobRun& job);
Error cancelledError();

// Why the media folder may not receive copies, "" when it may: it is inside the project folder
// and names no "..".
std::string folderUnsafe(const std::filesystem::path& root, const std::string& mediaDir);
// The identity of the ordinary file at `file`, "" when nothing is there, nothing for a link, a
// folder or what cannot be read: a plan never follows a link.
std::optional<std::string> entryIdentity(const std::filesystem::path& file);
Error mediaError(std::string message, std::string path, std::string hint);

}  // namespace supple::engine::media_collect

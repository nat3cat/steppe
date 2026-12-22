// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
// What project.media.collect would do: the active branch's media sources, which of them lie outside
// the project folder, and the names their copies would get in its media folder.
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include "supple/engine/app.h"

namespace supple::engine::media_collect {

// A source and the file it is to name, with the bytes both files hold.
struct Link {
    model::Id source;
    std::string from, to, hash;
};
struct Plan {
    json::Value report;  // the command's answer, with the plan_hash that approves it
    std::vector<Link> links;
    std::filesystem::path media;
    std::vector<std::pair<std::filesystem::path, std::string>> copies;  // file, its copy's name
    std::optional<Error> blocked;                                       // why it cannot be done
};
// Reads the active branch's head and every file it needs to know; writes nothing.
Result<Plan> check(EngineApp& app);

// Why the media folder may not receive copies, "" when it may: it is inside the project folder
// and names no "..".
std::string folderUnsafe(const std::filesystem::path& root, const std::string& mediaDir);
// The identity of the ordinary file at `file`, "" when nothing is there, nothing for a link, a
// folder or what cannot be read: a plan never follows a link.
std::optional<std::string> entryIdentity(const std::filesystem::path& file);
Error mediaError(std::string message, std::string path, std::string hint);

}  // namespace supple::engine::media_collect

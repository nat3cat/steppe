// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <filesystem>
#include <string>
#include <vector>
#include "supple/schema/schema.h"

namespace supple::engine {

// The DSP scripts kept with a project are found beside it, as its rack modules are: in
// <folder>/scripts, and in <media>/scripts, where project.collect puts its copies.
struct ProjectScripts {
    std::vector<std::filesystem::path> folders;  // those that exist, in the order they are read
    std::vector<schema::Warning> warnings;
};
// Of the project at `project` (empty: unsaved, it has none). The user's `library` comes before
// these folders and is never one of them: a warning names the scripts it has other versions of.
ProjectScripts projectScripts(const std::filesystem::path& project, const std::string& mediaDir,
                              const std::filesystem::path& library);

}  // namespace supple::engine

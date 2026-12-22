// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>
#include "supple/engine/load_overrides.h"
#include "supple/host/clap_host.h"

namespace supple::engine {
// One plug-in a project names, as project.plugins reports it.
struct ProjectPlugin {
    std::string format, id, name, vendor, version;  // as the file names it (id: as resolved)
    std::int64_t uses = 0;                          // its fx in the saved (current) branch
    std::vector<std::string> branches;              // the branches whose head uses it
    std::optional<host::PluginInfo> resolved;       // the catalogue as it stands, never a scan
    LoadMode mode = LoadMode::Normal;               // this run's override
    bool stock = false, bridgeable = false;
    // A crash report points at it and the installed file is that build (or that version
    // when the report names no build, or it could not be checked): which, and why.
    std::string suspectBuild;  // "", same, version or unreadable
    std::string attribution;   // fault_in_image or active_token
    std::vector<std::string> incidents;
};
struct ProjectPlugins {
    std::string path, hash;  // hash: "sha256:" of the bytes read, for open's expectHash
    // What was read: "file", "template", "session" or "autosave" (project.recover's two
    // sources); `autosave` is the autosave file it read ("" when a session has none).
    std::string source = "file", autosave;
    bool catalogueEmpty = false;
    std::vector<ProjectPlugin> plugins;
};
}  // namespace supple::engine

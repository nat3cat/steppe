// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The script library (ADR-0032): a script is <library>/<name>/<name>.cpp, and once it compiles the
// player offers it as a plug-in under its own id.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "supple/commands/dsp.h"

namespace supple::dsp_commands::detail {
namespace fs = std::filesystem;

// The longest script: the player reads no more.
inline constexpr std::size_t kMaxScriptBytes = std::size_t(1) << 20;

struct Diagnostic {
    std::string severity, code, message, hint;
    std::int64_t line = 0, column = 0;
};
struct ParamEntry {
    std::string key, name, kind;
    std::optional<std::string> unit;
    double min = 0.0, max = 0.0, def = 0.0;
    std::vector<std::string> choices;
    bool meter = false;
};
struct FileEntry {
    std::string key, name, kind;
    std::optional<std::string> description;
};
struct PluginSummary {
    std::string id, name, kind;
    std::vector<ParamEntry> params;
    std::optional<std::vector<FileEntry>> files;
};
struct Compiled {
    bool ok = false;
    std::vector<Diagnostic> diagnostics;
    std::optional<PluginSummary> plugin;
};

Compiled compile(const std::string& source);

// `path` in these is the argument an error is about.
Status validName(const std::string& name, const std::string& path);
fs::path scriptPath(const Host& a, const std::string& name);
std::vector<std::string> scriptNames(const fs::path& folder);
// Every script that can be read, and its file: the library's by name, then those only the open
// project has.
std::vector<std::pair<std::string, fs::path>> readableScripts(const Host& a);
// The file the script `name` is read from: the library's before the project's.
fs::path readPath(const Host& a, const std::string& name);
Result<std::string> readScript(const Host& a, const std::string& name, const std::string& path);
// An error when another script in the library has the plugin ID `id`.
Status uniqueId(const Host& a, const std::string& id, const std::string& name,
                const std::string& path);
// The plug-in the player makes of the script with this id.
Result<host::PluginInfo> scriptPlugin(const Host& s, const std::string& id, const char* hint);
// The one of the two that is given: an id, or the name of a script.
Result<host::PluginInfo> resolvePlugin(const Host& s, const std::optional<std::string>& plugin,
                                       const std::optional<std::string>& script, const char* hint);

}  // namespace supple::dsp_commands::detail

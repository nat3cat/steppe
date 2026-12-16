// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The DSP script library (ADR-0032), shared by the engine and the sandbox: a
// script is <library>/<name>/<name>.cpp, and the script player lists a
// plugin for each one in the folders SUPPLE_SCRIPT_LIBRARY names.
#pragma once

#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>

namespace supple::dsp_commands {

// Names `dir` to the script player: read in this process, and inherited by
// the scanner and bridge processes. It comes first, then any folders the
// environment named when the process started.
inline void nameScriptLibrary(const std::filesystem::path& dir) {
    static const std::string inherited = [] {
        const char* v = std::getenv("SUPPLE_SCRIPT_LIBRARY");
        return std::string(v ? v : "");
    }();
    std::string value = dir.string();
#if defined(_WIN32)
    if (!inherited.empty()) value += ";" + inherited;
    _putenv_s("SUPPLE_SCRIPT_LIBRARY", value.c_str());
#else
    if (!inherited.empty()) value += ":" + inherited;
    ::setenv("SUPPLE_SCRIPT_LIBRARY", value.c_str(), 1);
#endif
}

// The directory this process names first is also the only place where the
// engine installs generated instruments and their recordings.
inline std::filesystem::path primaryScriptLibrary() {
    const char* value = std::getenv("SUPPLE_SCRIPT_LIBRARY");
    if (!value || !*value) return {};
    std::string_view paths(value);
#if defined(_WIN32)
    constexpr char separator = ';';
#else
    constexpr char separator = ':';
#endif
    auto first = paths.substr(0, paths.find(separator));
    if (first.empty()) return {};
    std::error_code ec;
    auto path = std::filesystem::absolute(first, ec);
    return ec ? std::filesystem::path{} : path;
}

}  // namespace supple::dsp_commands

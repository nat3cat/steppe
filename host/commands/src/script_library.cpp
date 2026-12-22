// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/commands/script_library.h>

#include <supple/base/files.h>
#include <supple/script_compiler.hpp>
#include <supple/script_program.hpp>

#include <algorithm>
#include <cstdlib>
#include <mutex>

#include "script_store.h"

namespace supple::dsp_commands {
namespace fs = std::filesystem;
namespace {
constexpr const char* kVariable = "SUPPLE_SCRIPT_LIBRARY";
using detail::kMaxScriptBytes;
using detail::scriptNames;

struct Named {
    std::mutex guard;
    std::vector<fs::path> folders;
};
Named& named() {
    static Named state;
    return state;
}

fs::path scriptFile(const fs::path& folder, const std::string& name) {
    return folder / name / (name + ".cpp");
}

std::string idOf(const std::string& source) {
    const auto compiled = scriptc::compile(source);
    return compiled.program ? compiled.program->info().id : std::string();
}
}  // namespace

bool nameable(const fs::path& folder) {
    return folder.string().find(kFolderSeparator) == std::string::npos;
}

bool nameScriptFolders(std::span<const fs::path> folders) {
    static const std::string inherited = [] {
        const char* v = std::getenv(kVariable);
        return std::string(v ? v : "");
    }();
    std::vector<fs::path> next;
    std::string value;
    for (const auto& folder : folders) {
        std::error_code ec;
        auto full = fs::absolute(folder, ec);  // whatever folder the reader works in
        if (folder.empty() || ec || !nameable(full)) continue;
        if (!value.empty()) value += kFolderSeparator;
        value += full.string();
        next.push_back(std::move(full));
    }
    {
        std::lock_guard lock(named().guard);
        if (named().folders == next) return false;
        named().folders = std::move(next);
    }
    if (!value.empty() && !inherited.empty()) value += kFolderSeparator;
    value += inherited;
#if defined(_WIN32)
    _putenv_s(kVariable, value.c_str());
#else
    ::setenv(kVariable, value.c_str(), 1);
#endif
    return true;
}

std::vector<fs::path> scriptFolders() {
    std::lock_guard lock(named().guard);
    return named().folders;
}

std::vector<std::string> changedInLibrary(const fs::path& library,
                                          std::span<const fs::path> others) {
    std::vector<std::string> out;
    std::vector<std::string> sources;  // the library's, read once
    bool read = false;
    for (const auto& folder : others)
        for (const auto& name : scriptNames(folder)) {
            const auto source = readTextFile(scriptFile(folder, name), kMaxScriptBytes);
            if (!source) continue;
            if (!read) {
                read = true;
                for (const auto& own : scriptNames(library))
                    if (auto text = readTextFile(scriptFile(library, own), kMaxScriptBytes))
                        sources.push_back(std::move(*text));
            }
            if (std::find(sources.begin(), sources.end(), *source) != sources.end()) continue;
            const auto id = idOf(*source);
            if (id.empty() || std::find(out.begin(), out.end(), id) != out.end()) continue;
            // Compiling is what tells an id, and only a source with the id in it can have it.
            if (std::any_of(sources.begin(), sources.end(), [&](const std::string& text) {
                    return text.find(id) != std::string::npos && idOf(text) == id;
                }))
                out.push_back(id);
        }
    return out;
}

std::set<std::string> idsIn(std::span<const fs::path> folders, const std::set<std::string>& ids) {
    std::set<std::string> out;
    for (const auto& folder : folders)
        for (const auto& name : scriptNames(folder)) {
            const auto source = readTextFile(scriptFile(folder, name), kMaxScriptBytes);
            const auto named = [&](const std::string& id) {
                return source->find(id) != std::string::npos;
            };
            if (!source || std::none_of(ids.begin(), ids.end(), named)) continue;
            if (const auto id = idOf(*source); ids.contains(id)) out.insert(id);
        }
    return out;
}

}  // namespace supple::dsp_commands

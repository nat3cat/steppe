// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/host/app_paths.h"

#include <string>
#include <system_error>
#include <utility>

#include "supple/base/paths.h"
#include "supple/host/scan.h"
#include "supple/product.h"

namespace supple::host {

namespace fs = std::filesystem;

namespace {
// The first of `installed` (relative to the executable's folder) or `built`
// (relative to the build tree) that is a folder. Installed layouts come first:
// an installed binary's build-tree guess lands outside the installation.
std::optional<fs::path> resourceDir(const fs::path& installed, const fs::path& built) {
    std::error_code ec;
    const fs::path exe = paths::executable();
    if (exe.empty()) return std::nullopt;
    const fs::path dir = exe.parent_path();
    for (const fs::path& candidate : {dir / installed, dir.parent_path().parent_path() / built})
        if (fs::is_directory(candidate, ec)) return fs::weakly_canonical(candidate, ec);
#if defined(__APPLE__)
    // A CMake build-tree GUI lives three levels deeper inside its .app.
    const fs::path build =
        dir.parent_path().parent_path().parent_path().parent_path().parent_path();
    if (fs::is_regular_file(build / "CMakeCache.txt", ec) && fs::is_directory(build / built, ec))
        return fs::weakly_canonical(build / built, ec);
#endif
    return std::nullopt;
}
}  // namespace

std::optional<fs::path> stockPluginDir() {
#if defined(_WIN32)
    const fs::path installed = fs::path("plugins") / "clap";
#elif defined(__APPLE__)
    const fs::path installed = fs::path("..") / "PlugIns" / "CLAP";
#else
    const fs::path installed = fs::path("..") / "lib" / std::string(product::kSlug) / "plugins";
#endif
    return resourceDir(installed, fs::path("plugins") / "clap");
}

std::optional<fs::path> sessionPluginDir() {
#if defined(_WIN32)
    const fs::path installed = fs::path("plugins") / "sessions";
#elif defined(__APPLE__)
    const fs::path installed = fs::path("..") / "PlugIns" / "Sessions";
#else
    const fs::path installed = fs::path("..") / "lib" / std::string(product::kSlug) / "sessions";
#endif
    return resourceDir(installed, fs::path("plugins") / "sessions");
}

void appendAppPluginPaths(std::vector<fs::path>& paths) {
    if (auto stock = stockPluginDir()) paths.push_back(*stock);
    if (auto sessions = sessionPluginDir()) paths.push_back(*sessions);
    // The installed player runs scripts from the user's library. Keep it
    // outside the stock trust boundary, and only look for this one module.
    const auto exe = paths::executable();
    if (!exe.empty()) {
        const auto dir = exe.parent_path();
#if defined(_WIN32)
        const auto player = dir / "plugins" / "player" / "Script Player.clap";
#elif defined(__APPLE__)
        const auto player = dir / ".." / "PlugIns" / "Player" / "Script Player.clap";
#else
        const auto player =
            dir / ".." / "lib" / std::string(product::kSlug) / "player" / "Script Player.clap";
#endif
        std::error_code ec;
#if defined(__APPLE__)
        if (fs::is_directory(player, ec)) paths.push_back(player.lexically_normal());
#else
        if (fs::is_regular_file(player, ec)) paths.push_back(player.lexically_normal());
#endif
    }
    for (auto& path : defaultSearchPath()) paths.push_back(std::move(path));
}

namespace {
// A folder of the app's data (its skill, its fonts), installed or staged in the build tree.
std::optional<fs::path> dataDir(const char* name) {
#if defined(_WIN32)
    const fs::path installed = name;
#elif defined(__APPLE__)
    const fs::path installed = fs::path("..") / "Resources" / name;
#else
    const fs::path installed = fs::path("..") / "share" / std::string(product::kSlug) / name;
#endif
    return resourceDir(installed, name);
}
}  // namespace

std::optional<fs::path> skillDir() { return dataDir("skill"); }
std::optional<fs::path> fontsDir() { return dataDir("fonts"); }

}  // namespace supple::host

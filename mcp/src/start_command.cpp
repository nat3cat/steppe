// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "start_command.h"
#include <supple/base/files.h>
#include <supple/product.h>
#include <system_error>

namespace supple::mcp {
namespace fs = std::filesystem;
namespace {
fs::path findApp(const fs::path& proxy) {
    std::error_code ec;
    const auto file = fs::canonical(proxy, ec);
    if (ec) return {};
    const auto folder = file.parent_path(), root = folder.parent_path();
    const std::string slug(product::kSlug);
    // Only a build tree is searched outside the program's own folder.
    const bool built =
        folder.filename() == "mcp" && fs::is_regular_file(root / "CMakeCache.txt", ec);
#if defined(__APPLE__)
    // The bundle, not the program in it: only `open` starts it as an app.
    const auto app = built ? root / "daw" / "gui" / (slug + ".app") : root.parent_path();
    return app.extension() == ".app" && fs::is_directory(app, ec) ? app : fs::path{};
#else
#if defined(_WIN32)
    const auto name = slug + ".exe";
#else
    const auto& name = slug;
#endif
    const auto app = (built ? root / "daw" / "gui" : folder) / name;
    return fs::is_regular_file(app, ec) ? app : fs::path{};
#endif
}
}  // namespace

std::string startCommand(const fs::path& proxy, const std::vector<std::string>& args) {
    const auto app = findApp(proxy);
    if (app.empty()) return {};
    std::string command = '"' + pathToUtf8(app) + '"';
#if defined(__APPLE__)
    // -n: a running app would not take the arguments of another instance.
    command = (args.empty() ? "open " : "open -n ") + command + (args.empty() ? "" : " --args");
#endif
    for (const auto& arg : args) command += arg.starts_with("--") ? " " + arg : " \"" + arg + '"';
    return command;
}
}  // namespace supple::mcp

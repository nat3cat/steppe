// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/base/files.h>
#include <supple/product.h>
#include <supple/test/result.h>
#include <chrono>
#include <string>
#include "../src/start_command.h"
using namespace supple;
namespace fs = std::filesystem;

namespace {
struct Folder {
    fs::path path = fs::temp_directory_path() /
                    ("mcp start " +
                     std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    ~Folder() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    fs::path file(const fs::path& name) const {
        REQUIRE(writeFileAtomic(path / name, std::string_view("x")));
        return fs::canonical(path / name);
    }
};
}  // namespace

TEST_CASE("the command that opens the app is found beside the proxy or in its build tree") {
    const Folder folder;
    const std::string slug(product::kSlug);
#if defined(__APPLE__)
    const auto proxy = folder.file("App.app/Contents/MacOS/" + slug + "-mcp");
    const auto app = pathToUtf8(proxy.parent_path().parent_path().parent_path());
    CHECK(mcp::startCommand(proxy, {}) == "open \"" + app + '"');
    CHECK(mcp::startCommand(proxy, {"--instance", "two"}) ==
          "open -n \"" + app + "\" --args --instance \"two\"");
    const auto built = folder.file("build/mcp/" + slug + "-mcp");
    const auto gui = folder.file("build/daw/gui/" + slug + ".app/Contents/MacOS/" + slug);
    const auto start = "open \"" + pathToUtf8(gui.parent_path().parent_path().parent_path()) + '"';
#else
#if defined(_WIN32)
    const std::string suffix = ".exe";
#else
    const std::string suffix;
#endif
    const auto proxy = folder.file("bin/" + slug + "-mcp" + suffix);
    CHECK(mcp::startCommand(proxy, {}).empty());
    const auto app = pathToUtf8(folder.file("bin/" + slug + suffix));
    CHECK(mcp::startCommand(proxy, {}) == '"' + app + '"');
    CHECK(mcp::startCommand(proxy, {"--instance", "two"}) == '"' + app + "\" --instance \"two\"");
    const auto built = folder.file("build/mcp/" + slug + "-mcp" + suffix);
    const auto start = '"' + pathToUtf8(folder.file("build/daw/gui/" + slug + suffix)) + '"';
#endif
    // Only a folder that CMake made is taken for a build tree.
    CHECK(mcp::startCommand(built, {}).empty());
    folder.file("build/CMakeCache.txt");
    CHECK(mcp::startCommand(built, {}) == start);
    CHECK(mcp::startCommand(folder.path / "nowhere", {}).empty());
}

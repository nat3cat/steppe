// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The engine app tests' shared helpers: test_app.cpp and test_app_modulation.cpp
// (round 227: split so each entry fits a native CI runner).
#pragma once

#include <doctest/doctest.h>
#include <supple/cmd/bus.h>
#include <supple/engine/app.h>

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

#include "../../../tests/file_platform.h"

namespace app_test {

using namespace supple;
using namespace supple::engine;
namespace fs = std::filesystem;

inline const fs::path kFixture = FIXTURE_CLAP_PATH;

struct Root {
    fs::path path = fs::temp_directory_path() /
                    ("supple-engine-app-" + std::to_string(supple::test::processId()));
    Root() { fs::remove_all(path); }
    ~Root() { fs::remove_all(path); }
};

inline std::unique_ptr<EngineApp> makeApp(const fs::path& dir, bool player = false) {
    AppOptions o;
    o.workdir = dir;
    o.chainDir = dir / "chains";  // never the user's config
    o.presetDir = dir / "presets";
    o.templateDir = dir / "templates";
    o.projectTemplateDir = dir / "project-templates";
    o.pluginPath = {kFixture};
    if (player) o.pluginPath.push_back(fs::path(STOCK_CLAP_DIR) / "Script Player.clap");
    auto app = EngineApp::create(o, model::Project::linear());
    REQUIRE(app);
    return std::move(*app);
}

inline json::Value j(std::string_view text) { return json::parse(text).value(); }
inline const cmd::Origin kTest{cmd::Origin::Type::Test, "unit", ""};

}  // namespace app_test

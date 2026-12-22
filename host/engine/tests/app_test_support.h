// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The engine app tests' shared helpers.
#pragma once

#include <doctest/doctest.h>
#include <supple/cmd/bus.h>
#include <supple/engine/app.h>

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

#include "../../../tests/file_platform.h"
#include "app/command_fixtures.h"
#include "engine_fixture.h"

namespace app_test {

using namespace supple;
using namespace supple::engine;
namespace fs = std::filesystem;

inline const fs::path kFixture = FIXTURE_CLAP_PATH;

struct Root : engine_fixture::ProcessTempDir {
    Root() : ProcessTempDir("supple-engine-app-") {}
};

inline std::unique_ptr<EngineApp> makeApp(const fs::path& dir, bool player = false,
                                          const fs::path& scratch = {}) {
    AppOptions o;
    o.workdir = dir;
    o.scratchDir = scratch;
    o.chainDir = dir / "chains";  // never the user's config
    o.presetDir = dir / "presets";
    o.templateDir = dir / "templates";
    o.projectTemplateDir = dir / "project-templates";
    o.pluginPath = {kFixture};
    if (player) o.pluginPath.push_back(fs::path(STOCK_CLAP_DIR) / "Script Player.clap");
    return engine_fixture::createApp(o, model::Project::linear());
}

inline json::Value j(std::string_view text) { return json::parse(text).value(); }
inline const cmd::Origin kTest{cmd::Origin::Type::Test, "unit", ""};

}  // namespace app_test

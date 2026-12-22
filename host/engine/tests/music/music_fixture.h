// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <supple/test/result.h>
#include "engine_fixture.h"

namespace music_fixture {
using namespace supple;
using namespace engine_fixture;
using Value = json::Value;
inline const cmd::Origin origin{cmd::Origin::Type::Test, "music", {}};
struct Rig {
    ProcessTempDir dir{"supple-score-", true};
    EngineRegistry registry;
    std::unique_ptr<engine::EngineApp> app;
    std::unique_ptr<cmd::Dispatcher> bus;
    explicit Rig(engine::AppOptions options = {}) {
        options.workdir = dir.path;
        options.scratchDir = dir.path / "unsaved";
        options.pluginPath = {FIXTURE_CLAP_PATH};
        app = createApp(options, model::Project::linear());
        bus = std::make_unique<cmd::Dispatcher>(registry, *app);
        run("track.add", R"({"name":"Bells"})");
    }
    Result<Value> call(std::string name, std::string_view args = "{}") {
        return bus->execute({std::move(name), requireValue(json::parse(args)), origin});
    }
    Value run(std::string name, std::string_view args = "{}") {
        return requireValue(call(std::move(name), args));
    }
};
}  // namespace music_fixture

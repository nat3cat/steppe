// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// An app of its own on a song with one audio item, for the tests of audio warp.
#pragma once

#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <filesystem>
#include <functional>
#include <memory>
#include <string_view>

#include "app/command_fixtures.h"
#include "engine_fixture.h"
#include "supple/engine/app.h"

namespace warp_test {
using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;

struct WarpHost {
    std::filesystem::path root = supple::test::uniqueTempDir("supple-warp-");
    std::unique_ptr<EngineApp> app;
    EngineRegistry registry;
    std::unique_ptr<cmd::Dispatcher> bus;
    WarpHost(std::function<void()> finished = {}, std::function<void()> started = {}) {
        std::filesystem::create_directories(root / "plugins");
        AppOptions options;
        options.workdir = root;
        options.jobFinishedHook = std::move(finished);
        options.jobStartedHook = std::move(started);
        options.pluginPath = {root / "plugins", FIXTURE_CLAP_PATH};
        app = createApp(options);
        bus = std::make_unique<cmd::Dispatcher>(registry, *app);
        app_test::setupFixture(*app, *bus, "song_with_audio");
    }
    ~WarpHost() {
        bus.reset();
        app.reset();
        std::filesystem::remove_all(root);
    }
    Result<json::Value> call(const char* name, std::string_view args = "{}") {
        return bus->execute({name, *json::parse(args), {cmd::Origin::Type::Test, "warp", {}}});
    }
    json::Value run(const char* name, std::string_view args = "{}") {
        return requireValue(call(name, args));
    }
};
}  // namespace warp_test

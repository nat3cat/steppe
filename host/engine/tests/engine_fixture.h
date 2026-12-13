// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The engine tests' shared setup: a registry holding every engine command, an
// app that must open, and a per-process temporary folder. Each piece stands
// alone so a fixture keeps its own member order (and so its teardown order);
// a file opts in with `using namespace engine_fixture;`.
#pragma once

#include <doctest/doctest.h>
#include <supple/cmd/bus.h>
#include <supple/engine/app.h>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "../../../tests/file_platform.h"

namespace engine_fixture {

// Give the plan a fresh tempo collection with exactly the same values.
// This forces the structural path without changing any sample or timing.
inline supple::model::Session recompiled(const supple::model::Session& session,
                                         std::optional<std::uint64_t> version = {}) {
    const auto& point = *session.tempo.begin();
    supple::model::EditTxn edit(session, version.value_or(session.version + 1));
    REQUIRE(edit.put(point.id, *point.value));
    return edit.commit().value();
}

// A command registry with every engine command registered, as the app's own
// dispatcher sees them (registerEngineCommands). Usable wherever a
// cmd::Registry is: `EngineRegistry registry; cmd::Dispatcher bus(registry, *app);`.
struct EngineRegistry : supple::cmd::Registry {
    EngineRegistry() { supple::engine::registerEngineCommands(*this); }
};

// EngineApp::create with the same arguments, REQUIREd to succeed (the error,
// if any, is the message). `project` defaults as EngineApp::create's does.
inline std::unique_ptr<supple::engine::EngineApp> createApp(supple::engine::AppOptions options,
                                                            supple::model::Project project = {}) {
    auto created = supple::engine::EngineApp::create(std::move(options), std::move(project));
    REQUIRE_MESSAGE(created, (created ? std::string() : created.error().toString()));
    return std::move(*created);
}

// temp_directory_path() / (prefix + process id): emptied of anything an earlier
// process with the same id left, created when `create` is set, and removed when
// this goes. One name per process, so a test that needs two at once gives each
// its own prefix (supple::test::uniqueTempDir names one per call).
struct ProcessTempDir {
    std::filesystem::path path;
    explicit ProcessTempDir(const std::string& prefix, bool create = false)
        : path(std::filesystem::temp_directory_path() /
               (prefix + std::to_string(supple::test::processId()))) {
        std::filesystem::remove_all(path);
        if (create) std::filesystem::create_directories(path);
    }
    ~ProcessTempDir() { std::filesystem::remove_all(path); }
    ProcessTempDir(const ProcessTempDir&) = delete;
    ProcessTempDir& operator=(const ProcessTempDir&) = delete;
};

}  // namespace engine_fixture

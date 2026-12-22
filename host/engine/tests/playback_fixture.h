// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <doctest/doctest.h>
#include <supple/engine/dummy_backend.h>
#include <supple/engine/realtime.h>
#include <filesystem>
#include <span>
#include <utility>

namespace engine_fixture {

// Only the descriptors of our own test CLAP are shared. Every test gets
// fresh instances, owners and bridge processes. Scanner tests scan directly.
inline supple::Result<supple::host::PluginInfo> fixturePlugin(const supple::model::PluginRef& ref) {
    static const std::filesystem::path path = FIXTURE_CLAP_PATH;
    static const auto plugins = supple::host::scan(std::span(&path, 1), {.forceInProcess = true});
    if (!plugins) return plugins.error();
    for (const auto& plugin : *plugins)
        if (plugin.id == ref.id) return plugin;
    return supple::Error("engine.plugin_missing", "plugin " + ref.id + " not found in the fixture");
}

inline supple::engine::InstancePool makePool() {
    return supple::engine::InstancePool(fixturePlugin);
}

// Tests can bind [pool, media, backend, engine] to one ManualRig. The
// engine is destroyed first so stop() can still use all three dependencies.
struct ManualRig {
    ManualRig(supple::engine::EngineOptions options, supple::engine::BackendConfig config,
              supple::engine::DummyBackend::Options device = {})
        : backend(std::move(device)), engine(pool, media, std::move(options)) {
        REQUIRE(engine.start(backend, config));
    }
    supple::engine::InstancePool pool = makePool();
    supple::engine::MediaCache media;
    supple::engine::DummyBackend backend;
    supple::engine::Engine engine;
};

}  // namespace engine_fixture

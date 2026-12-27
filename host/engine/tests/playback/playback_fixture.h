// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <doctest/doctest.h>
#include <supple/engine/dummy_backend.h>
#include <supple/engine/realtime.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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
              supple::engine::DummyBackend::Options device = {},
              const std::function<void(supple::engine::Engine&)>& beforeStart = {})
        : backend(std::move(device)), engine(pool, media, std::move(options)) {
        if (beforeStart) beforeStart(engine);
        REQUIRE(engine.start(backend, config));
    }
    supple::engine::InstancePool pool = makePool();
    supple::engine::MediaCache media;
    supple::engine::DummyBackend backend;
    supple::engine::Engine engine;
};

// Until an anticipative engine's renderer is as far ahead as it goes, where it
// stays until more is played: what the main thread does next then finds the
// same frontier on every run, however loaded the machine. Says so while it
// waits, so that a renderer that never gets there is not a silent hang.
inline void settle(supple::engine::Engine& engine) {
    while (!engine.awaitRendered(std::numeric_limits<std::int64_t>::max()))
        MESSAGE("the renderer has not settled yet");
}

// The largest magnitude of x[from, to), as far as it goes.
inline double peakOf(const std::vector<float>& x, std::size_t from, std::size_t to) {
    double peak = 0;
    for (std::size_t i = from; i < std::min(to, x.size()); ++i)
        peak = std::max(peak, std::fabs(double(x[i])));
    return peak;
}

// The largest difference between a[aFrom, aFrom + n) and b[0, n).
inline double maxDiff(const std::vector<float>& a, std::size_t aFrom, const std::vector<float>& b,
                      std::size_t n) {
    double worst = 0;
    for (std::size_t i = 0; i < n; ++i)
        worst = std::max(worst, std::fabs(double(a[aFrom + i]) - double(b[i])));
    return worst;
}

// An empty strip under the master.
inline supple::model::Id addChannel(
    supple::model::EditTxn& t, supple::model::StripType type = supple::model::StripType::Channel) {
    supple::model::Track tr;
    tr.parent = supple::model::kMaster;
    tr.type = type;
    const auto id = t.create(tr);
    t.modify<supple::model::Track>(supple::model::kMaster,
                                   [&](supple::model::Track& m) { m.children.push_back(id); });
    return id;
}

// `plugin` with its default patch; `latency`: the gain fixture's short delay.
inline supple::model::FxInstance fxOf(const char* plugin, bool latency = false) {
    supple::model::FxInstance fx;
    fx.plugin.id = plugin;
    if (latency)
        fx.patch = supple::json::parse(
                       R"({"schema":"supple.test-gain-patch/1.0","params":{"latency":"short"}})")
                       .value();
    return fx;
}

// `fx` at the end of `track`'s chain.
inline supple::model::Id addFx(supple::model::EditTxn& t, supple::model::Id track,
                               supple::model::FxInstance fx) {
    const auto id = t.create(std::move(fx));
    t.modify<supple::model::Track>(track,
                                   [&](supple::model::Track& tr) { tr.chain.push_back(id); });
    return id;
}

inline supple::model::Id addModule(supple::model::EditTxn& t, supple::model::Id rack,
                                   std::string_view type) {
    supple::model::RackModule m;
    m.rack = rack;
    m.type = std::string(type);
    m.version = "1.0.0";
    return t.create(m);
}

}  // namespace engine_fixture

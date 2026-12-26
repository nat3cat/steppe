// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// An app whose racks a test builds with commands, and hears offline and in both executors.
#pragma once

#include <doctest/doctest.h>
#include <supple/engine/offline.h>
#include <supple/test/result.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "app_test_support.h"

namespace app_test {

struct RackApp {
    fs::path dir = supple::test::uniqueTempDir("rack-app-");
    engine_fixture::EngineRegistry registry;
    std::unique_ptr<EngineApp> app;
    std::unique_ptr<cmd::Dispatcher> bus;

    RackApp() {
        AppOptions options;
        options.workdir = dir;
        // Never the user's config.
        options.presetDir = dir / "presets";
        options.chainDir = dir / "chains";
        options.templateDir = dir / "templates";
        options.rackPresetDir = dir / "rack-presets";
        options.pluginPath = {kFixture, FIXTURE_VST3_PATH};
        app = engine_fixture::createApp(options, model::Project::linear());
        bus = std::make_unique<cmd::Dispatcher>(registry, *app);
    }
    RackApp(const RackApp&) = delete;
    RackApp& operator=(const RackApp&) = delete;
    ~RackApp() {
        bus.reset();
        app.reset();
        std::error_code ec;
        fs::remove_all(dir, ec);
    }

    Result<json::Value> call(std::string name, json::Value args = json::Value::object()) {
        return bus->execute({std::move(name), std::move(args), kTest});
    }
    json::Value run(std::string name, std::string_view text = "{}") {
        return requireValue(call(std::move(name), j(text)));
    }

    OfflineResult render(const model::Session& s, double seconds, double from = 0) {
        OfflineSettings settings;
        settings.startSeconds = from;
        settings.endSeconds = from + seconds;
        settings.threads = 1;
        return requireValue(app->renderSession(s, settings));
    }
    // The left output of the project played from its start in blocks of `block`.
    std::vector<float> play(double seconds, std::uint32_t block, const EngineOptions& options) {
        const auto frames = static_cast<std::size_t>(seconds * 48000);
        DummyBackend backend(
            {.mode = DummyBackend::Mode::Manual,
             .captureFrames = static_cast<std::int64_t>(frames + 2 * block + 8192)});
        REQUIRE(app->startEngine(backend, {.sampleRate = 48000, .blockSize = block}, options));
        REQUIRE(app->transport().play());
        const std::size_t latency = app->engine()->outputLatency();
        for (std::size_t done = 0; done < frames + latency; done += block) {
            if (options.anticipative) REQUIRE(app->engine()->awaitRendered(block));
            backend.run(1);
        }
        CHECK(app->engine()->processErrors() == 0);
        app->stopEngine();
        const auto& heard = backend.capture().channels[0];
        const auto from = heard.begin() + static_cast<std::ptrdiff_t>(latency);
        return {from, from + static_cast<std::ptrdiff_t>(frames)};
    }
};

// The largest difference between two signals over the shorter one's length.
inline double worst(const std::vector<float>& a, const std::vector<float>& b) {
    double most = 0;
    for (std::size_t i = 0; i < std::min(a.size(), b.size()); ++i)
        most = std::max(most, std::fabs(double(a[i]) - double(b[i])));
    return most;
}

inline bool mentions(const std::vector<std::string>& warnings, std::string_view text) {
    return std::any_of(warnings.begin(), warnings.end(),
                       [&](const auto& w) { return w.find(text) != std::string::npos; });
}

}  // namespace app_test

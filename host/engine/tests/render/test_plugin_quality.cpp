// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Which renders tell plug-ins that a file is made (render.md, plugin_quality), and which stay as
// played.
#include <doctest/doctest.h>
#include <supple/host/bridge.h>
#include <supple/test/result.h>

#include "app_rig.h"
#include "rack/rack_pool.h"
#include "supple/audio/audio_file.h"
#include "supple/engine/offline.h"

namespace {
using namespace app_test;

constexpr float kSource = 0.25f;

// A constant level through the fixture that halves it while it is played and not for a file.
struct QualityRig : AppRig {
    explicit QualityRig(const char* plugin = "com.suppleaudio.test.quality") {
        audio::AudioData source;
        source.sampleRate = 48000;
        source.channels.assign(2, std::vector<float>(24000, kSource));
        const auto path = root.path / "level.wav";
        REQUIRE(audio::writeWav(path, source));
        run("track.add");
        run("item.add", json::Value::object({{"track", "tr_1"}, {"audio_file", path.string()}}));
        run("fx.add", json::Value::object({{"track", "tr_1"}, {"plugin", plugin}}));
    }
    static float levelOf(const std::string& path) {
        const auto audio = requireValue(audio::readAudio(path));
        REQUIRE(audio.frames() > 12000);
        return audio.channels[0][12000];
    }
    // What the chain gives, before the console.
    float stem(std::string settings = "") {
        auto made = run(
            "render.stems",
            R"({"tracks": ["tr_1"], "tap": "pre_fader", "bit_depth": 32, "if_exists": "overwrite")" +
                settings + "}");
        return levelOf(made["files"].at(0).find("path")->asString());
    }
};
const std::string kExport = R"(, "plugin_quality": "export")";
}  // namespace

TEST_CASE_FIXTURE(QualityRig,
                  "plug-ins render as they play, unless a render asks for a file's "
                  "quality") {
    CHECK(stem() == kSource / 2);
    CHECK(stem(kExport) == kSource);
    CHECK(stem(R"(, "plugin_quality": "as_played")") == kSource / 2);
    // In a bridge it is the same.
    host::setBridgeExecutable(BRIDGE_PATH);
    run("fx.set", R"({"fx": "fx_1", "isolation": "dedicated"})");
    CHECK(stem() == kSource / 2);
    CHECK(stem(kExport) == kSource);
    host::setBridgeExecutable({});
}

TEST_CASE("a plug-in that stands for hardware renders as it plays, whatever is asked") {
    QualityRig rig("com.suppleaudio.test.hardware");
    CHECK(rig.stem() == kSource / 2);
    CHECK(rig.stem(kExport) == kSource / 2);
}

TEST_CASE_FIXTURE(QualityRig,
                  "a project keeps the quality its files are rendered at, and only "
                  "those take it") {
    run("project.set", R"({"render": {"plugin_quality": "export"}})");
    CHECK(stem() == kSource);
    run("project.save", R"({"path": "quality.json"})");
    run("project.open", R"({"path": "quality.json"})");
    CHECK(stem() == kSource);
    CHECK(stem(R"(, "plugin_quality": "as_played")") == kSource / 2);
    // To listen, to compare and to freeze is to hear what plays.
    const auto audition = [&] {
        return levelOf(run("render.audition", R"({"start_bar": 1, "bars": 1})")["path"].asString());
    };
    const auto compared = [&] {
        auto made = run("branch.render-ab", R"({"a": "main", "b": "main"})");
        return levelOf(requireValue(app->renderPath(made["a"].asString())).string());
    };
    const float heard = audition(), side = compared();
    auto frozen = run("track.freeze", R"({"track": "tr_1"})");
    CHECK(levelOf(frozen["path"].asString()) == kSource / 2);
    CHECK(stem() == kSource / 2);  // and the frozen sound is what a render has then
    run("track.unfreeze", R"({"track": "tr_1"})");
    run("project.set", R"({"render": {"plugin_quality": "as_played"}})");
    CHECK(audition() == heard);
    CHECK(compared() == side);
}

TEST_CASE_FIXTURE(AppRig, "a rack's modules are told with the plug-ins") {
    run("rack.add", R"({"name": "Rack"})");
    const auto module = *model::Id::parse(
        run("module.add", R"({"rack": "rk_1", "type": "impact"})")["module"].asString());
    for (const auto mode : {host::RenderMode::Realtime, host::RenderMode::Offline}) {
        InstancePool pool([&](const model::PluginRef& ref) { return app->plugins().find(ref.id); },
                          {});
        pool.setRenderMode(mode);
        OfflineSettings settings;
        settings.endSeconds = 0.01;
        settings.modules = app->modules();
        REQUIRE(renderOffline(app->head(), pool, settings));
        const auto* made = pool.racks().find(module);
        REQUIRE(made);
        CHECK(made->setup().offline == (mode == host::RenderMode::Offline));
    }
}

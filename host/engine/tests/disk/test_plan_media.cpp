// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// When a plan waits for its media, and what the engine does meanwhile.
#include <supple/base/files.h>
#include <supple/base/sha256.h>
#include <supple/base/sleep.h>
#include <supple/engine/app.h>
#include <supple/model/schemas.h>
#include <supple/test/result.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>

#include "../../../../tests/file_platform.h"
#include "app/plan_media.h"
#include "app_rig.h"
#include "disk/slow_disk.h"
#include "playback/playback_fixture.h"

using namespace app_test;
using disk_audio::noise;

namespace {
constexpr double kRate = 48000;
constexpr std::uint32_t kBlock = 256;
}  // namespace

TEST_CASE("an edit after a save to another folder waits for no media that stayed the same") {
    for (const bool audio : {false, true}) {
        CAPTURE(audio);
        Root root;
        // Unsaved, with the audio in the scratch folder: the first save moves it.
        auto app = makeApp(root.path / "work", false, root.path / "scratch");
        engine_fixture::EngineRegistry registry;
        cmd::Dispatcher d(registry, *app);
        const auto addTrack = [&] { REQUIRE(d.execute({"track.add", j("{}"), kTest})); };
        addTrack();
        if (audio) {
            const fs::path file = root.path / "a.wav";
            REQUIRE(audio::writeWav(file, noise(1, 2, 1)));
            auto args = j(R"({"track": "tr_1", "position": 0})");
            args["audio_file"] = file.string();
            REQUIRE(d.execute({"item.add", args, kTest}));
            REQUIRE_FALSE(app->head().media.begin()->value->hash.empty());
        }
        DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = 48000});
        REQUIRE(app->startEngine(backend, {.sampleRate = kRate, .blockSize = kBlock},
                                 {.anticipative = false}));
        const auto playsNow = [&] {
            return !app->preparingAudio() &&
                   app->engine()->latestSession()->version == app->head().version;
        };
        REQUIRE(playsNow());
        for (const char* folder : {"song", "another"}) {
            CAPTURE(folder);
            std::vector<schema::Warning> warnings;
            REQUIRE(app->save(root.path / folder / "song.json", &warnings));
            CHECK(warnings.empty());
            addTrack();
            CHECK(playsNow());
        }
        app->stopEngine();
    }
}

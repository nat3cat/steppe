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

// A track with `file`, which lies in `folder`/media, from the start of the song: four seconds of
// it, stretched to eight.
model::Session song(const fs::path& folder, bool hashed) {
    const fs::path file = folder / "media" / "a.wav";
    const auto data = noise(4, 2, 1);
    REQUIRE(audio::writeWav(file, data));
    model::EditTxn t(model::Session::create(model::Project::linear()), 1);
    model::Take take;
    take.source =
        t.create(model::MediaSource{"a.wav", hashed ? requireValue(sha256File(file)) : "", "wav",
                                    48000, 2, static_cast<std::int64_t>(data.frames())});
    take.playrate = .5;
    take.preservePitch = true;
    model::Item item;
    item.track = engine_fixture::addChannel(t);
    item.length = 16;  // beats
    item.takes = {t.create(take)};
    item.activeTake = item.takes[0];
    t.create(item);
    return t.commit().value();
}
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

TEST_CASE("a file without a hash that changes while it is asked for is asked for once") {
    Root root;
    const model::Session s = song(root.path, false);
    const fs::path file = root.path / "media" / "a.wav";
    // The worker stands still between two requests for as long as the test wants it to.
    std::atomic<bool> woken{false}, held{true};
    const AppOptions options;
    const AppEnv env{options,
                     {},
                     {},
                     [&] {
                         woken = true;
                         woken.notify_all();
                         held.wait(true);
                     },
                     [](std::string_view topic, json::Value) { FAIL(topic); }};
    MediaCache cache;
    PlanMedia media(env, cache);
    const auto arrived = [&] {
        woken.wait(false);
        woken = false;
        return media.service();
    };
    const auto letGo = [&] {
        held = false;
        held.notify_all();
    };
    REQUIRE_FALSE(media.ready(s, root.path, kRate));
    REQUIRE(arrived());
    REQUIRE(media.ready(s, root.path, kRate));

    model::EditTxn t(s, 2);
    for (const auto& take : s.takes)
        t.modify<model::Take>(take.id, [](model::Take& x) { x.playrate = .75; });
    const model::Session faster = t.commit().value();
    REQUIRE_FALSE(media.ready(faster, root.path, kRate));
    // The request is made with the file as it was, and met with the one that is there now.
    fs::last_write_time(file, fs::last_write_time(file) + std::chrono::hours(1));
    letGo();
    REQUIRE(arrived());
    CHECK(media.ready(faster, root.path, kRate));
    CHECK_FALSE(media.preparing());
}

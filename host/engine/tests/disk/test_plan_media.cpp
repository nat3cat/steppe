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

fs::path saved(const fs::path& folder) {
    const fs::path file = folder / "song.json";
    REQUIRE(writeFileAtomic(file, model::serializeProject(song(folder, true))));
    return file;
}

// The song, or the project `file`, open in an app, with the engine stepped a cycle at a time.
struct Player {
    explicit Player(const fs::path& file = {}) : app(makeApp(root.path)) {
        REQUIRE(app->open(file.empty() ? saved(root.path) : file));
    }
    ~Player() {
        if (app) app->stopEngine();
    }

    void start(bool anticipative, double mediaWaitMs) {
        backend = std::make_unique<DummyBackend>(
            DummyBackend::Options{.mode = DummyBackend::Mode::Manual,
                                  .captureFrames = static_cast<std::int64_t>(20 * kRate)});
        REQUIRE(app->startEngine(
            *backend, {.sampleRate = kRate, .blockSize = kBlock},
            {.anticipative = anticipative, .workers = 0, .mediaWaitMs = mediaWaitMs}));
    }
    void prepared(bool running = false) {
        while (app->preparingAudio()) {
            if (running) backend->run(1);
            app->tick();
            supple::sleepFor(std::chrono::milliseconds(1));
        }
    }
    void play(double seconds) {
        for (int i = 0; i < static_cast<int>(seconds * kRate / kBlock); ++i) {
            backend->run(1);
            // While the time stands still nothing is rendered that could be waited for.
            if (app->engine()->options().anticipative && !app->preparingAudio())
                engine_fixture::settle(*app->engine());
        }
    }
    void edit(const std::function<void(model::EditTxn&)>& change) {
        const auto step = requireValue(app->beginTransaction(kTest, "Edit"));
        change(app->txn());
        REQUIRE(app->commitTransaction(step));
    }
    // What was heard, from the first sound on.
    std::vector<float> heard() const {
        const auto& out = backend->capture().channels[0];
        return {std::find_if(out.begin(), out.end(), [](float x) { return x != 0; }), out.end()};
    }

    Root root;
    std::unique_ptr<DummyBackend> backend;
    std::unique_ptr<EngineApp> app;
};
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

TEST_CASE("an engine starts before its media is there, and plays all of it once it is") {
    for (const bool anticipative : {false, true}) {
        CAPTURE(anticipative);
        const auto edits = [](Player& p, bool waiting) {
            const auto version = [&] { return p.app->engine()->latestSession()->version; };
            CHECK(p.app->preparingAudio() == waiting);
            // Nothing of the project is told missing that is on its way.
            CHECK(p.app->engine()->warnings().empty());
            REQUIRE(p.app->transport().play());
            // What needs no media is heard to come in, though the time stands still.
            p.edit([](auto& t) {
                t.template modify<model::Track>(model::Id{model::Kind::Track, 1},
                                                [](auto& x) { x.volumeDb = -6; });
            });
            CHECK(version() == p.app->head().version);
            p.edit([](auto& t) { engine_fixture::addChannel(t); });
            CHECK(version() == p.app->head().version);
        };
        Player whole;
        whole.start(anticipative, -1);
        edits(whole, false);
        whole.play(3);
        CHECK(whole.app->engine()->transport().seconds > 2.5);

        Player late;
        late.start(anticipative, 0);
        edits(late, true);
        late.play(1);
        CHECK(late.app->engine()->transport().playing);
        CHECK(late.app->engine()->transport().seconds == 0);
        CHECK(late.heard().empty());
        late.prepared();
        CHECK(late.app->engine()->warnings().empty());
        late.play(3);
        CHECK(late.app->engine()->transport().seconds > 2.5);

        const auto a = whole.heard(), b = late.heard();
        // Once the fader has come to rest, which the one of the late engine had before.
        const auto from = static_cast<std::ptrdiff_t>(kRate / 2), to = 4 * from;
        REQUIRE(std::min(a.size(), b.size()) >= static_cast<std::size_t>(to));
        CHECK(std::equal(a.begin() + from, a.begin() + to, b.begin() + from));
    }
}

TEST_CASE("a playrate that changes while the engine waits for its media comes in with it") {
    for (const bool anticipative : {false, true}) {
        CAPTURE(anticipative);
        Player p;
        p.start(anticipative, 0);
        REQUIRE(p.app->transport().play());
        p.play(.1);
        for (const double rate : {1.25, 1.5}) {
            p.edit([&](auto& t) {
                model::Project project = *t.base().project;
                project.playrate = {rate, false};
                t.setProject(project);
            });
            p.play(.1);
        }
        p.prepared(true);  // a plan of another rate is taken over at a block's edge
        p.play(2);
        CHECK(p.app->engine()->latestSession()->version == p.app->head().version);
        CHECK(p.app->engine()->transport().seconds > 1);
        CHECK(p.app->engine()->warnings().empty());
    }
}

TEST_CASE("an engine that starts again looks for the files that were missing") {
    Player p;
    const fs::path file = p.root.path / "media" / "a.wav";
    fs::rename(file, p.root.path / "away.wav");
    p.start(false, 0);
    p.prepared();
    CHECK(p.app->engine()->warnings().size() == 1);
    REQUIRE(p.app->transport().play());
    p.play(1);
    CHECK(p.app->engine()->transport().seconds > .5);  // the rest of the song plays
    CHECK(p.heard().empty());
    p.app->stopEngine();

    fs::rename(p.root.path / "away.wav", file);
    p.start(false, 0);
    p.prepared();
    REQUIRE(p.app->transport().play());
    p.play(1);
    CHECK_FALSE(p.heard().empty());
    p.app->stopEngine();

    // And one that has all of it does not wait.
    p.start(false, 0);
    CHECK_FALSE(p.app->preparingAudio());
}

TEST_CASE("the print of a frozen track is made ready with the rest, and is silent if it is gone") {
    const fs::path folder = supple::test::uniqueTempDir("frozen-print-");
    const fs::path file = saved(folder);
    fs::path print;
    {
        Player p(file);
        engine_fixture::EngineRegistry registry;
        cmd::Dispatcher d(registry, *p.app);
        // Another track, which plays the file as it is.
        p.edit([](auto& t) {
            model::Take take;
            take.source = t.template all<model::MediaSource>().begin()->id;
            model::Item item;
            item.track = engine_fixture::addChannel(t);
            item.length = 8;
            item.takes = {t.create(take)};
            item.activeTake = item.takes[0];
            t.create(item);
        });
        REQUIRE(d.execute({"track.freeze", j(R"({"track":"tr_1"})"), kTest}));
        const model::Session& s = p.app->head();
        const model::Id source = s.tracks.find(model::Id{model::Kind::Track, 1})->freeze->source;
        print = p.app->mediaDir() / s.media.find(source)->path;
        MediaCache cache;
        const auto prepared = requireValue(cache.prepareSources(s, folder, kRate));
        CHECK(prepared->prints.contains(source));
        CHECK(prepared->complete());
        REQUIRE(p.app->save(file));
    }
    const auto play = [&](double waitMs) {
        Player p(file);
        p.start(false, waitMs);
        CHECK(p.app->preparingAudio() == (waitMs == 0));
        CHECK(p.app->engine()->warnings().empty());
        p.prepared();
        REQUIRE(p.app->transport().play());
        p.play(1);
        auto heard = p.heard();
        heard.resize(static_cast<std::size_t>(kRate / 2));
        return std::pair{heard, p.app->engine()->warnings()};
    };
    const auto all = play(-1), late = play(0);
    CHECK(all.second.empty());
    CHECK((all == late));
    const auto lacks = [&] {
        const auto [rest, warnings] = play(0);
        CHECK((rest != all.first));
        REQUIRE(warnings.size() == 1);
        CHECK(warnings[0].find("tr_1") == 0);
        // A render is not made without it.
        Player p(file);
        OfflineSettings settings;
        settings.endSeconds = 1;
        const Error refused = requireError(p.app->renderSession(p.app->head(), settings));
        CHECK(refused.message.find("tr_1") == 0);
        return refused.code;
    };
    const fs::path away = folder / "away.wav";
    fs::rename(print, away);
    lacks();
    fs::copy_file(away, print);
    fs::resize_file(print, fs::file_size(away) / 2);
    CHECK(lacks() == "freeze.media_missing");
    fs::remove_all(folder);
}

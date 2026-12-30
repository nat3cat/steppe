// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Playing long audio while the disk is slow, stops or fails: what is heard is
// what plays from memory, with time held wherever the audio had not come.
#include <array>

#include "disk/disk_audio.h"
#include "disk/slow_disk.h"
#include "engine_test_access.h"
#include "launcher/clip_player_support.h"
#include "realtime/realtime_common.h"
#include "supple/base/files.h"
#include "supple/base/waitable.h"
#include "supple/engine/app.h"
#include "supple/engine/offline.h"
#include "supple/model/schemas.h"

using namespace disk_audio;
namespace fs = std::filesystem;

namespace {

constexpr std::uint32_t kBlock = 256;
constexpr double kRate = 48000;

struct Sound {
    const char* file;
    double seconds;
    bool live = false;  // its track is armed, so that the callback plays it
    double playrate = 1;
};
// A track for each, playing its file from the start.
model::Session session(const fs::path& folder, const std::vector<Sound>& sounds) {
    model::EditTxn t(model::Session::create(model::Project::linear()), 1);
    unsigned seed = 1;
    for (const Sound& sound : sounds) {
        const auto data = noise(sound.seconds, 2, seed++);
        REQUIRE(audio::writeWav(folder / "media" / sound.file, data));
        const Id track = engine_fixture::addChannel(t);
        if (sound.live) {
            model::Route in;
            in.from.midiDevice = "key";
            in.to.track = track;
            in.midi = model::MidiRouting{1, 0};
            const Id route = t.create(in);
            t.modify<model::Track>(track, [&](model::Track& x) {
                x.record.input = route;
                x.record.armed = true;
                x.record.monitor = model::Monitor::On;
            });
        }
        model::Take take;
        take.source = t.create(model::MediaSource{sound.file, "", "wav", 48000, 2,
                                                  static_cast<std::int64_t>(data.frames())});
        take.playrate = sound.playrate;
        take.preservePitch = false;
        const Id tk = t.create(take);
        model::Item item;
        item.track = track;
        item.length = sound.seconds * 2 / sound.playrate;  // beats
        item.takes = {tk};
        item.activeTake = tk;
        t.create(item);
    }
    return t.commit().value();
}

// An engine stepped a cycle at a time, and what it played: only the frames
// during which time went on.
struct Player {
    Player(const MediaCacheOptions& cache, const EngineOptions& options, double seconds)
        : media(cache),
          backend({.mode = DummyBackend::Mode::Manual,
                   .captureFrames = static_cast<std::int64_t>(seconds * kRate),
                   .midiPorts = {"Keyboard"}}),
          engine(pool, media, withoutDeviceFades(options)) {
        REQUIRE(engine.start(backend, {.sampleRate = kRate, .blockSize = kBlock}));
    }
    bool anticipative() const { return engine.options().anticipative; }

    // One cycle, once the renderer has done what the disk lets it.
    std::int64_t cycle() {
        using Access = EngineTestAccess;
        const std::uint64_t entered = Access::rtEpoch(engine);
        if (anticipative() && started) {
            const auto give = std::chrono::steady_clock::now() + std::chrono::minutes(2);
            while (engine.renderedAhead() < 2 * kBlock && !Access::rendererWaitsForDisk(engine)) {
                REQUIRE_MESSAGE(std::chrono::steady_clock::now() < give, "nothing was rendered");
                std::this_thread::yield();
            }
        }
        started = true;
        const std::int64_t at = backend.cycles() * kBlock, before = Access::playedFrames(engine);
        backend.run(1);
        const std::int64_t after = Access::playedFrames(engine);
        const std::int64_t played = Access::rtEpoch(engine) == entered ? after - before : after;
        for (std::size_t c = 0; c < 2; ++c) {
            const auto& out = backend.capture().channels[c];
            REQUIRE(out.size() >= static_cast<std::size_t>(at + kBlock));
            heard[c].insert(heard[c].end(), out.begin() + at, out.begin() + at + played);
            for (std::int64_t f = at + played; f < at + kBlock; ++f)
                REQUIRE(out[static_cast<std::size_t>(f)] == 0.f);
        }
        return played;
    }
    std::int64_t frames() const { return static_cast<std::int64_t>(heard[0].size()); }
    // Plays on with a disk that keeps up.
    void playTo(double seconds, const SlowDisk* disk = nullptr) {
        const auto end = static_cast<std::int64_t>(seconds * kRate);
        while (frames() < end) {
            if (disk) disk->settle();
            if (anticipative() && started) engine_fixture::settle(engine);
            cycle();
        }
    }

    InstancePool pool = makePool();
    MediaCache media;
    DummyBackend backend;
    Engine engine;
    std::array<std::vector<float>, 2> heard;
    bool started = false;
};

void checkSame(const std::array<std::vector<float>, 2>& heard,
               const std::vector<std::vector<float>>& expected, std::size_t frames) {
    for (std::size_t c = 0; c < 2; ++c) {
        REQUIRE(heard[c].size() >= frames);
        REQUIRE(expected[c].size() >= frames);
        const auto differs =
            std::mismatch(heard[c].begin(), heard[c].begin() + static_cast<std::ptrdiff_t>(frames),
                          expected[c].begin())
                .first -
            heard[c].begin();
        CHECK(differs == static_cast<std::ptrdiff_t>(frames));
    }
}

struct How {
    std::string name;
    EngineOptions options;
    bool live;  // plays one of the two tracks in the callback
};
const std::array kExecutors{How{"the callback alone", kInCallback, false},
                            How{"a renderer ahead", EngineOptions{.workers = 0}, false},
                            How{"a renderer and live tracks", EngineOptions{.workers = 0}, true}};

}  // namespace

TEST_CASE("a disk that is too slow holds time up and loses nothing" * doctest::description("rt")) {
    SlowDisk disk("supple-slow-disk-");
    for (const How& executor : kExecutors) {
        INFO(executor.name);
        const double playrate = &executor == kExecutors.data() ? .83 : 1;
        const auto s =
            session(disk.folder.path, {{"a.wav", 9, false, playrate}, {"b.wav", 9, executor.live}});
        Player player(disk.streamed(), executor.options, 40);
        disk.open(false);
        REQUIRE(player.engine.load(s, disk.folder.path));
        player.engine.play();
        // Nothing has come yet: the start waits, and that is no gap.
        for (int i = 0; i < 8; ++i) CHECK(player.cycle() == 0);
        CHECK(player.engine.diskMisses() == 0);
        disk.open(true);
        player.playTo(1, &disk);
        CHECK(player.engine.diskMisses() == 0);

        // It stops: what was read ahead plays, then time stands still.
        disk.settle();
        disk.open(false);
        const std::int64_t from = player.frames();
        while (player.cycle() > 0) {
        }
        CHECK(player.frames() - from >= static_cast<std::int64_t>(2.9 * kRate));
        CHECK(player.frames() < static_cast<std::int64_t>(6 * kRate));
        for (int i = 0; i < 5; ++i) CHECK(player.cycle() == 0);
        CHECK(player.engine.diskMisses() >= 6);

        disk.open(true);
        const double end = 8;
        player.playTo(end, &disk);
        CHECK(player.engine.anticipationMisses() == 0);
        CHECK(disk.reader->stats().gaps == 0);
        CHECK_FALSE(player.engine.takeDiskError());

        MediaCache held(SlowDisk::held());
        InstancePool pool = makePool();
        OfflineSettings settings;
        settings.endSeconds = end;
        settings.projectDir = disk.folder.path;
        settings.media = &held;
        settings.threads = 1;
        const auto offline = requireValue(renderOffline(s, pool, settings));
        checkSame(player.heard, offline.audio.channels, static_cast<std::size_t>(end * kRate));
    }
}

TEST_CASE("a take plays from the disk as it was recorded at the song's playrate" *
          doctest::description("rt")) {
    // Its own audio, once and in a loop that begins in the middle of it.
    SlowDisk disk("supple-recorded-disk-");
    const auto once = session(disk.folder.path, {{"a.wav", 9, false, 2}, {"b.wav", 4, false, 2}});
    model::EditTxn t(once, 1);
    auto project = *once.project;
    project.playrate.rate = .5;
    t.setProject(project);
    t.modify<model::Item>({model::Kind::Item, 2}, [](model::Item& item) {
        item.loop = true;
        item.length *= 2;
    });
    t.modify<model::Take>({model::Kind::Take, 2}, [](model::Take& take) { take.startOffset = 1; });
    const auto s = t.commit().value();
    for (const How& executor : kExecutors) {
        if (executor.live) continue;
        INFO(executor.name);
        Player player(disk.streamed(), executor.options, 12);
        REQUIRE(player.engine.load(s, disk.folder.path));
        player.engine.play();
        player.playTo(8, &disk);
        CHECK(player.engine.diskMisses() == 0);
        CHECK(disk.reader->stats().gaps == 0);
        CHECK(player.engine.processErrors() == 0);
        const auto a = noise(9, 2, 1), b = noise(4, 2, 2);
        double most = 0;
        for (std::size_t n = 4800; n < 8 * 48000; ++n)
            for (std::size_t c = 0; c < 2; ++c) {
                const double sum =
                    double(a.channels[c][n]) + double(b.channels[c][(n + 48000) % b.frames()]);
                most = std::max(most, std::fabs(double(player.heard[c][n]) - sum));
            }
        CHECK(most < 1e-5);
    }
}

TEST_CASE("an item that is longer than its file plays from the disk under a playrate") {
    const SlowDisk disk("supple-disk-longer-");
    const model::Session made = session(disk.folder.path, {{"short.wav", .5}});
    for (const bool keep : {false, true}) {
        CAPTURE(keep);
        model::EditTxn t(made, 2);
        t.modify<model::Item>(made.items.begin()->id, [](model::Item& item) { item.length = 3; });
        model::Project project = *made.project;
        project.playrate = {.rate = 1.25, .preservePitch = keep};
        t.setProject(project);
        const model::Session longer = t.commit().value();
        std::vector<audio::AudioData> heard;
        for (const MediaCacheOptions& options : {disk.streamed(), SlowDisk::held()}) {
            InstancePool pool = makePool();
            MediaCache media(options);
            OfflineSettings settings;
            settings.endSeconds = 1.5;
            settings.projectDir = disk.folder.path;
            settings.media = &media;
            heard.push_back(std::move(requireValue(renderOffline(longer, pool, settings)).audio));
        }
        CHECK(heard[0].channels == heard[1].channels);
    }
}

TEST_CASE("playing reads the next three seconds, each page once") {
    SlowDisk disk("supple-read-ahead-");
    const auto s = session(disk.folder.path, {{"long.wav", 30}});
    Player player(disk.streamed(), kInCallback, 20);
    REQUIRE(player.engine.load(s, disk.folder.path));
    player.engine.play();
    const auto seconds = [&] {
        disk.settle();
        return static_cast<double>(disk.reader->stats().pagesRead) * kPage / kRate;
    };
    player.cycle();
    CHECK(seconds() >= 3);
    CHECK(seconds() <= 3.3);
    player.playTo(15, &disk);
    CHECK(seconds() >= 17.8);
    CHECK(seconds() <= 18.3);
    CHECK(player.engine.diskMisses() == 0);
}

TEST_CASE("the start of a loop is there before it comes round" * doctest::description("rt")) {
    SlowDisk disk("supple-disk-loop-");
    for (const How& executor : kExecutors) {
        INFO(executor.name);
        const auto sounds = session(disk.folder.path, {{"a.wav", 9}, {"b.wav", 9, executor.live}});
        // All wait for a late effect: each pass ends that much after the transport's wrap.
        model::EditTxn t(sounds, sounds.version + 1);
        engine_fixture::addFx(t, engine_fixture::addChannel(t),
                              engine_fixture::fxOf("com.suppleaudio.test.gain", true));
        const auto s = t.commit().value();
        const auto start = [&](Player& player) {
            REQUIRE(player.engine.load(s, disk.folder.path));
            player.engine.setLoop(2.001, 7.003, true);
            player.engine.seek(5.5);
            player.engine.play();
        };
        Player held(SlowDisk::held(), executor.options, 20);
        start(held);
        held.playTo(12);
        Player player(disk.streamed(), executor.options, 20);
        start(player);
        player.playTo(.1, &disk);
        disk.settle();
        disk.open(false);
        while (player.frames() < static_cast<std::int64_t>(2.9 * kRate))
            REQUIRE(player.cycle() == kBlock);
        disk.open(true);
        player.playTo(12, &disk);
        CHECK(player.engine.diskMisses() == 0);
        CHECK(disk.reader->stats().gaps == 0);
        checkSame(player.heard, {held.heard[0], held.heard[1]},
                  static_cast<std::size_t>(12 * kRate));
    }
}

TEST_CASE("the start of a loop set while playing is read before it comes round" *
          doctest::description("rt")) {
    // Far from what plays, so that no page of it is held when the loop is set,
    // and set where no executor has got to its end: the song plays on, and the
    // disk is asked for the new start at once.
    SlowDisk disk("supple-disk-loop-set-");
    for (const How& executor : kExecutors) {
        INFO(executor.name);
        const auto s = session(disk.folder.path, {{"a.wav", 9}, {"b.wav", 9, executor.live}});
        const auto play = [&](Player& player, const SlowDisk* waits) {
            REQUIRE(player.engine.load(s, disk.folder.path));
            player.engine.setLoop(5.1, 8.9, true);
            player.engine.seek(5.5);
            player.engine.play();
            player.playTo(.5, waits);
            const auto epoch = EngineTestAccess::epoch(player.engine);
            player.engine.setLoop(.501, 7.003, true);
            CHECK(EngineTestAccess::epoch(player.engine) == epoch);
        };
        Player held(SlowDisk::held(), executor.options, 20);
        play(held, nullptr);
        held.playTo(9);
        Player player(disk.streamed(), executor.options, 20);
        play(player, &disk);
        player.playTo(.6, &disk);
        disk.settle();
        disk.open(false);
        // A second and a half past the wrap at 1.503 s.
        while (player.frames() < static_cast<std::int64_t>(3 * kRate))
            REQUIRE(player.cycle() == kBlock);
        disk.open(true);
        player.playTo(9, &disk);
        CHECK(player.engine.diskMisses() == 0);
        checkSame(player.heard, {held.heard[0], held.heard[1]},
                  static_cast<std::size_t>(9 * kRate));
    }
}

TEST_CASE("a clip starts from the disk when it is launched" * doctest::description("rt")) {
    using namespace clip_player_test;
    Project p;
    auto args = j(R"({"track": "tr_1", "scene": "sc_1"})");
    args["audio_file"] = p.ramp("clip.wav", 700000).string();
    p.runArgs("clip.add", args);
    args = j(R"({"track": "tr_1", "bar": 1})");
    args["audio_file"] = p.ramp("item.wav", 600000).string();
    p.runArgs("item.add", args);
    SlowDisk disk("supple-disk-launch-");
    for (const How& executor : kExecutors) {
        if (executor.live) continue;
        INFO(executor.name);
        const auto perform = [&](Player& player, SlowDisk* slow) {
            REQUIRE(player.engine.load(p.app->head(), p.app->projectDir()));
            player.engine.play();
            player.playTo(.4, slow);
            if (slow) {
                slow->settle();
                slow->open(false);
            }
            const LaunchRequest go = request("tr_1", "cl_1");
            const auto anchor =
                requireValue(player.engine.launch(std::span(&go, 1), model::LaunchQuantize::Beat))
                    .anchorSample;
            while (player.frames() < anchor + static_cast<std::int64_t>(.7 * kRate))
                REQUIRE(player.cycle() == kBlock);
            if (slow) slow->open(true);
            player.playTo(8, slow);
            CHECK(player.engine.diskMisses() == 0);
            CHECK(player.heard[0][static_cast<std::size_t>(anchor) + 9000] == rampAt(9000));
        };
        Player held(SlowDisk::held(), executor.options, 12);
        perform(held, nullptr);
        Player player(disk.streamed(), executor.options, 12);
        perform(player, &disk);
        checkSame(player.heard, {held.heard[0], held.heard[1]},
                  static_cast<std::size_t>(8 * kRate));
    }
}

TEST_CASE("audio that can no longer be read is reported once, silent, and holds nothing up") {
    SlowDisk disk("supple-disk-gone-");
    for (const How& executor : kExecutors) {
        INFO(executor.name);
        const auto s = session(disk.folder.path, {{"a.wav", 12, executor.live}});
        const fs::path file = disk.folder.path / "media" / "a.wav";
        Player player(disk.streamed(), executor.options, 30);
        REQUIRE(player.engine.load(s, disk.folder.path));
        player.engine.play();
        player.playTo(.5, &disk);
        player.engine.service();
        CHECK_FALSE(player.engine.takeDiskError());

        // Somebody writes to it: it may hold anything now.
        fs::last_write_time(file, fs::last_write_time(file) + std::chrono::hours(1));
        player.playTo(6, &disk);
        CHECK(player.engine.diskMisses() == 0);
        CHECK(peakOf(player.heard[0], 0, 48000) > .1);
        CHECK(peakOf(player.heard[0], 5 * 48000, 6 * 48000) == 0);
        player.engine.service();
        const auto error = player.engine.takeDiskError();
        REQUIRE(error);
        CHECK(error->code == "engine.media_changed");
        player.engine.service();
        CHECK_FALSE(player.engine.takeDiskError());

        // Loaded again, it is opened again.
        REQUIRE(player.engine.load(s, disk.folder.path));
        player.playTo(8, &disk);
        player.engine.service();
        CHECK_FALSE(player.engine.takeDiskError());
        CHECK(peakOf(player.heard[0], 7 * 48000, 8 * 48000) > .1);
    }
}

namespace {
// An app that plays a project from a disk of the test's.
struct PlayingApp {
    PlayingApp(SlowDisk& from, const model::Session& project, bool ahead = false) : disk(from) {
        // The app makes its media cache itself, with the defaults.
        MediaCacheTestAccess::defaults() = disk.streamed();
        MediaCacheTestAccess::defaults().holdAtMost = 0;  // from the disk or not at all
        const fs::path& folder = disk.folder.path;
        REQUIRE(writeFileAtomic(folder / "song.json", model::serializeProject(project)));
        AppOptions options;
        options.workdir = folder;
        app = engine_fixture::createApp(options);
        REQUIRE(app->open(folder / "song.json"));
        REQUIRE(app->startEngine(backend, {.sampleRate = kRate, .blockSize = kBlock},
                                 {.anticipative = ahead}));
        prepared();
        REQUIRE(app->transport().play());
    }
    ~PlayingApp() {
        app->stopEngine();
        app.reset();
        MediaCacheTestAccess::defaults() = before;
    }
    void prepared() {
        while (app->engineStatus().preparingAudio) app->tick();
    }
    // The errors told meanwhile.
    std::vector<std::string> play(double seconds) {
        std::vector<std::string> errors;
        for (int i = 0; i < static_cast<int>(seconds * kRate / kBlock); ++i) {
            backend.run(1);
            disk.settle();
            app->tick();
            prepared();
            for (const auto& [topic, payload] : app->takeEvents())
                if (topic == "engine.error") errors.push_back(json::writeCompact(payload));
        }
        return errors;
    }
    float peak(double from, double to) const {
        const auto& out = backend.capture().channels[0];
        const auto at = [](double seconds) {
            return static_cast<std::ptrdiff_t>(std::llround(seconds * kRate));
        };
        REQUIRE(out.size() >= static_cast<std::size_t>(at(to)));
        float most = 0;
        for (auto f = at(from); f < at(to); ++f)
            most = std::max(most, std::abs(out[static_cast<std::size_t>(f)]));
        return most;
    }

    MediaCacheOptions before = MediaCacheTestAccess::defaults();
    SlowDisk& disk;
    DummyBackend backend{{.mode = DummyBackend::Mode::Manual,
                          .captureFrames = static_cast<std::int64_t>(20 * kRate)}};
    std::unique_ptr<EngineApp> app;
};
}  // namespace

TEST_CASE("the app says once that audio can no longer be read, and tries again at the next edit") {
    SlowDisk disk("supple-disk-told-");
    PlayingApp playing(disk, session(disk.folder.path, {{"a.wav", 12}}));
    CHECK(playing.play(.5).empty());
    const fs::path file = disk.folder.path / "media" / "a.wav";
    fs::last_write_time(file, fs::last_write_time(file) + std::chrono::hours(1));
    const auto errors = playing.play(6);
    REQUIRE(errors.size() == 1);
    CHECK(errors[0].find("engine.media_changed") != std::string::npos);
    CHECK(playing.peak(5.5, 6.5) == 0);

    const auto edit =
        playing.app->beginTransaction({cmd::Origin::Type::Test, "unit", ""}, "Rename");
    REQUIRE(edit);
    playing.app->txn().modify<model::Track>(model::kMaster, [](auto& x) { x.name = "Out"; });
    REQUIRE(playing.app->commitTransaction(*edit));
    CHECK(playing.play(2).empty());
    CHECK(playing.peak(7.5, 8.5) > .1);
}

TEST_CASE("audio that can no longer be read wakes the main thread, which nothing else does") {
    for (const bool ahead : {false, true}) {
        CAPTURE(ahead);
        SlowDisk disk("supple-disk-wakes-");
        PlayingApp playing(disk, session(disk.folder.path, {{"a.wav", 12}}), ahead);
        CHECK(playing.play(.5).empty());
        const fs::path file = disk.folder.path / "media" / "a.wav";
        fs::last_write_time(file, fs::last_write_time(file) + std::chrono::hours(1));
        // As in a server without a window, which ticks when it is woken.
        std::vector<std::string> errors;
        std::array woken{WaitItem{playing.app->serviceWaitable(), kWaitRead}};
        for (int i = 0; i < static_cast<int>(6 * kRate / kBlock); ++i) {
            if (ahead) REQUIRE(playing.app->engine()->awaitRendered(kBlock));
            playing.backend.run(1);
            disk.settle();
        }
        while (errors.empty()) {
            REQUIRE(waitFor(woken, 60'000) > 0);
            playing.app->tick();
            for (const auto& [topic, payload] : playing.app->takeEvents())
                if (topic == "engine.error") errors.push_back(json::writeCompact(payload));
        }
        REQUIRE(errors.size() == 1);
        CHECK(errors[0].find("engine.media_changed") != std::string::npos);
    }
}

TEST_CASE("converted audio that somebody deletes while it plays is made again") {
    SlowDisk disk("supple-disk-converted-");
    model::EditTxn t(session(disk.folder.path, {{"a.wav", 8, false, .5}}), 1);
    for (const auto& take : t.base().takes)
        t.modify<model::Take>(take.id, [](model::Take& x) { x.preservePitch = true; });
    PlayingApp playing(disk, t.commit().value());
    CHECK(playing.play(.5).empty());

    const fs::path cache = disk.folder.path / "cache";
    disk.reader->pause();  // it has closed its files
    REQUIRE_FALSE(fs::is_empty(cache));
    fs::remove_all(cache);
    disk.reader->resume({}, {});
    CHECK(playing.play(8).empty());
    CHECK_FALSE(fs::is_empty(cache));
    CHECK(playing.peak(7, 8) > .1);
}

TEST_CASE("nothing but the worker makes converted audio again that somebody deletes") {
    SlowDisk disk("supple-disk-unhurried-");
    model::EditTxn t(session(disk.folder.path, {{"a.wav", 8, false, .5}}), 1);
    for (const auto& take : t.base().takes)
        t.modify<model::Take>(take.id, [](model::Take& x) { x.preservePitch = true; });
    model::Project project = *t.base().project;
    project.playrate = {1.25, false};  // with which every seek compiles the project again
    t.setProject(project);
    PlayingApp playing(disk, t.commit().value());
    EngineApp& app = *playing.app;
    CHECK(playing.play(.5).empty());

    const fs::path cache = disk.folder.path / "cache";
    disk.reader->pause();  // it has closed its files
    REQUIRE_FALSE(fs::is_empty(cache));
    fs::remove_all(cache);
    disk.reader->resume({}, {});
    // Without a tick the app has not asked the worker yet.
    for (int i = 0; app.media().sources()->readable(); ++i) {
        REQUIRE(i < static_cast<int>(8 * kRate / kBlock));
        playing.backend.run(1);
        disk.settle();
    }
    REQUIRE(app.transport().seek(2));
    CHECK_FALSE(fs::exists(cache));
    app.transport().setLoop({.enabled = true, .start = 1, .end = 9});
    CHECK_FALSE(fs::exists(cache));
    REQUIRE(app.setMidiPreferences({}, {}, false));
    CHECK_FALSE(fs::exists(cache));
    REQUIRE(app.transport().stop());
    REQUIRE(app.transport().play());
    CHECK_FALSE(fs::exists(cache));

    const double from = static_cast<double>(playing.backend.cycles()) * kBlock / kRate;
    CHECK(playing.play(4).empty());
    CHECK_FALSE(fs::is_empty(cache));
    CHECK(playing.peak(from + 3, from + 4) > .1);
}

TEST_CASE("a plan waits for the audio of an edit, and keeps what an edit leaves alone") {
    SlowDisk disk("supple-disk-edits-");
    model::EditTxn t(session(disk.folder.path, {{"a.wav", 4, false, .5}, {"b.wav", 4, false, .5}}),
                     1);
    // A clip on each track, on the first one with another take.
    model::Clip clip;
    clip.scene = t.create(model::Scene{"A", "", 0});
    clip.kind = model::ClipKind::Audio;
    clip.length = 4;
    std::vector<model::Take> takes;
    for (const auto& e : t.base().takes) takes.push_back(*e.value);
    std::vector<Id> clips;
    for (const auto& e : t.base().items) {
        clip.track = e.value->track;
        clip.takes.clear();
        for (model::Take take : takes) {
            take.playrate = .75;
            take.preservePitch = true;
            clip.takes.push_back(t.create(take));
        }
        clip.activeTake = clip.takes[0];
        clips.push_back(t.create(clip));
    }
    PlayingApp playing(disk, t.commit().value());
    EngineApp& app = *playing.app;
    const auto edit = [&](const auto& change) {
        const auto step = app.beginTransaction({cmd::Origin::Type::Test, "unit", ""}, "Edit");
        REQUIRE(step);
        change(app.txn());
        REQUIRE(app.commitTransaction(*step));
    };
    // The clips are launched in another order now.
    const auto sources = app.media().sources();
    edit([](auto& txn) {
        txn.template modify<model::Track>(
            model::kMaster, [](auto& x) { std::reverse(x.children.begin(), x.children.end()); });
    });
    CHECK_FALSE(app.preparingAudio());
    CHECK(app.engine()->latestSession()->version == app.head().version);
    CHECK(app.media().sources() == sources);

    const auto plays = app.head().version;
    edit([&](auto& txn) {
        txn.template modify<model::Clip>(clips[0], [](auto& x) { x.activeTake = x.takes[1]; });
    });
    CHECK(app.preparingAudio());
    CHECK(app.engine()->latestSession()->version == plays);
    // The ports are given to what plays meanwhile.
    REQUIRE(app.setMidiPreferences({}, {}, false));
    CHECK(app.engine()->latestSession()->version == plays);
    CHECK(app.media().sources() == sources);
    playing.prepared();
    CHECK(app.engine()->latestSession()->version == app.head().version);
    CHECK(app.media().sources() != sources);
}

TEST_CASE("a render whose audio can no longer be read fails instead of being silent") {
    SlowDisk disk("supple-disk-render-");
    const auto s = session(disk.folder.path, {{"a.wav", 12}});
    const fs::path file = disk.folder.path / "media" / "a.wav";
    int reads = 0;
    disk.onRead = [&] {
        if (++reads == 20)
            fs::last_write_time(file, fs::last_write_time(file) + std::chrono::hours(1));
    };
    MediaCache media(disk.streamed());
    InstancePool pool = makePool();
    OfflineSettings settings;
    settings.endSeconds = 12;
    settings.projectDir = disk.folder.path;
    settings.media = &media;
    const auto result = renderOffline(s, pool, settings);
    REQUIRE_FALSE(result);
    CHECK(result.error().code == "engine.media_changed");
}

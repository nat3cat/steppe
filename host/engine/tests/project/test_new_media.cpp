// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Files commands make for the project: named, published and dropped as one (NewMedia).
#include "project/new_media.h"

#include <supple/base/files.h>
#include <supple/base/sha256.h>

#include <supple/test/result.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <limits>
#include <thread>

#include "app/session_lock.h"
#include "app_test_support.h"
#include "project/pending_folder.h"

using namespace app_test;

namespace {
struct Rig {
    Root root;
    std::unique_ptr<EngineApp> app = makeApp(root.path);
    engine_fixture::EngineRegistry registry;
    cmd::Dispatcher bus{registry, *app};

    // The names in the media folder, pending ones included.
    std::vector<std::string> files() const {
        std::vector<std::string> names;
        std::error_code ec;
        for (const auto& entry : listFolder(app->mediaDir(), ec))
            names.push_back(entry.path().filename().string());
        return names;
    }
};

audio::AudioData sound(float level, std::size_t frames = 64) {
    audio::AudioData audio;
    audio.sampleRate = 48000;
    audio.channels.assign(2, std::vector<float>(frames, level));
    return audio;
}
using Sources = std::vector<model::MediaSource>;
using Names = std::vector<std::string>;
}  // namespace

TEST_CASE("new media takes the first free number and describes its files") {
    Rig f;
    NewMedia media(*f.app);
    REQUIRE(media.add(sound(0.1f), "Lead: mix"));
    REQUIRE(media.add(sound(0.2f, 32), "Lead: mix"));
    CHECK(f.files() == Names{".pending"});
    const auto sources =
        requireValue(media.attach(*f.app, [](Sources made) -> Result<Sources> { return made; }));
    CHECK(f.files() == Names{"Lead- mix-2.wav", "Lead- mix.wav"});
    REQUIRE(sources.size() == 2);
    CHECK(fs::path(sources[0].path).filename() == "Lead- mix.wav");
    CHECK(sources[1].frames == 32);
    CHECK(requireValue(checkedMedia(*f.app, sources[1])).filename() == "Lead- mix-2.wav");
    // The bytes are known: only a changed file is read again, and refused.
    REQUIRE(audio::writeWav(f.app->mediaDir() / "Lead- mix-2.wav", sound(0.3f, 32)));
    CHECK(requireError(checkedMedia(*f.app, sources[1])).code == "media.changed");
    fs::remove(f.app->mediaDir() / "Lead- mix.wav");
    CHECK(requireError(checkedMedia(*f.app, sources[0])).code == "media.missing");
}

TEST_CASE("new media of one name takes the free numbers between those that are taken") {
    Rig f;
    fs::create_directories(f.app->mediaDir());
    for (const char* taken : {"Lead.wav", "Lead-3.wav", "Lead-4.wav"})
        REQUIRE(audio::writeWav(f.app->mediaDir() / taken, sound(0.3f)));
    NewMedia media(*f.app);
    for (const char* name : {"Lead", "Bass", "Lead", "Bass", "Lead"})
        REQUIRE(media.add(sound(0.1f), name));
    const auto sources =
        requireValue(media.attach(*f.app, [](Sources made) -> Result<Sources> { return made; }));
    Names names;
    for (const auto& source : sources) names.push_back(fs::path(source.path).filename().string());
    CHECK(names == Names{"Lead-2.wav", "Bass.wav", "Lead-5.wav", "Bass-2.wav", "Lead-6.wav"});
}

TEST_CASE("new media that is made a run at a time is the file it would be at once") {
    Rig f;
    auto audio = sound(0.1f, 40000);
    audio.channels.resize(5, audio.channels[0]);
    audio.channels[3][39999] = -0.5f;
    NewMedia media(*f.app);
    const auto make = [&](FrameSink& to) -> Status {
        SUPPLE_TRY(to.begin(48000, 5, 100000));  // it may end sooner
        std::vector<const float*> in;
        for (const auto& channel : audio.channels) in.push_back(channel.data());
        for (std::size_t at = 0, run = 1; at < 40000; at += run) {
            run = std::min<std::size_t>(run * 3, 40000 - at);
            SUPPLE_TRY(to.write(in.data(), run));
            for (const float*& channel : in) channel += run;
        }
        return {};
    };
    REQUIRE(media.add("runs", make));
    REQUIRE(media.add(audio, "whole"));
    const auto sources =
        requireValue(media.attach(*f.app, [](Sources made) -> Result<Sources> { return made; }));
    REQUIRE(sources.size() == 2);
    CHECK(sources[0].frames == 40000);
    CHECK(sources[0].channels == 5);
    CHECK(sources[0].sampleRate == 48000);
    CHECK(sources[0].hash == sources[1].hash);

    // One that fails on the way, or holds what is no number, leaves nothing.
    {
        NewMedia other(*f.app);
        const auto failing = [&](FrameSink& to) -> Status {
            SUPPLE_TRY(make(to));
            return Error("test.stop", "stopped", {}, "go on");
        };
        CHECK(requireError(other.add("failed", failing)).code == "test.stop");
        audio.channels[4][20000] = std::numeric_limits<float>::quiet_NaN();
        CHECK(requireError(other.add("nan", make)).code == "render.nonfinite");
    }
    CHECK(f.files() == Names{"runs.wav", "whole.wav"});
}

TEST_CASE("new media named after something with a very long name gets a file") {
    Rig f;
    NewMedia media(*f.app);
    const std::string name(300, 'a');
    REQUIRE(media.add(sound(0.1f), name));
    REQUIRE(media.add(sound(0.2f), name));
    requireValue(media.attach(*f.app, [](Sources made) -> Result<Sources> { return made; }));
    const std::string stem = name.substr(0, 100);
    CHECK(f.files() == Names{stem + "-2.wav", stem + ".wav"});
}

TEST_CASE("new media leaves nothing behind unless the project takes it") {
    Rig f;
    {
        NewMedia media(*f.app);
        REQUIRE(media.add(sound(0.1f), "dropped"));
    }
    CHECK(f.files().empty());
    {
        NewMedia media(*f.app);
        REQUIRE(media.add(sound(0.1f), "refused"));
        const auto refused = media.attach(*f.app, [&](Sources) -> Status {
            CHECK(f.files() == Names{"refused.wav"});
            return Error("test.refused", "no");
        });
        CHECK_FALSE(refused);
    }
    CHECK(f.files().empty());
    auto broken = sound(0.1f);
    broken.channels[1][7] = std::numeric_limits<float>::quiet_NaN();
    NewMedia media(*f.app);
    CHECK(requireError(media.add(broken, "broken")).code == "render.nonfinite");
}

TEST_CASE("a batch that rolls back takes the file of its printed effects along") {
    Rig f;
    setupFixture(*f.app, f.bus, "song_with_audio");
    const auto before = f.files();
    const auto failed = f.bus.execute({"batch", j(R"({"steps":[
        {"command":"item.apply-fx","args":{"item":"it_1"}},
        {"command":"track.remove","args":{"track":"tr_99"}}]})"),
                                       kTest});
    CHECK_FALSE(failed);
    CHECK(f.files() == before);
    REQUIRE(f.bus.execute({"item.apply-fx", j(R"({"item":"it_1"})"), kTest}));
    CHECK(f.files().size() == before.size() + 1);
}

TEST_CASE("a file named by its content is used as it is when it is there") {
    Rig f;
    const std::vector<std::uint8_t> bytes{1, 2, 3};
    model::MediaSource source;
    source.path = "music-abc.wav";
    source.hash = "sha256:abc";
    for (int round = 0; round < 2; ++round) {
        NewMedia media(*f.app);
        REQUIRE(media.addNamed(bytes, source));
        // The second round's edit fails: the first one's file stays.
        const auto done = media.attach(*f.app, [&](Sources) -> Status {
            return round ? Status(Error("test.refused", "no")) : Status{};
        });
        CHECK(bool(done) == (round == 0));
        CHECK(f.files() == Names{"music-abc.wav"});
    }
}

TEST_CASE("a copy gets exactly its name, or the file that has it with the same bytes") {
    Rig f;
    const auto from = f.root.path / "take.wav", media = f.app->mediaDir();
    REQUIRE(writeFileAtomic(from, "take bytes"));
    model::MediaSource source;
    source.path = "take-3.wav";
    source.hash = requireValue(sha256File(from));
    NewMedia copies(*f.app);
    const auto attach = [&] { return copies.attach(*f.app, [](Sources) { return Status{}; }); };
    const auto text = [&] { return requireValue(readTextFile(media / "take-3.wav", 64)); };

    SUBCASE("a new file") {
        REQUIRE(copies.addCopy(from, source));
        CHECK(f.files() == Names{".pending"});
        REQUIRE(attach());
        CHECK(copies.created() == 1);
        CHECK(text() == "take bytes");
    }
    SUBCASE("the same bytes there already") {
        REQUIRE(writeFileAtomic(media / "take-3.wav", "take bytes"));
        REQUIRE(copies.addCopy(from, source));
        CHECK(f.files() == Names{"take-3.wav"});
        REQUIRE(attach());
        CHECK(copies.created() == 0);
    }
    SUBCASE("the same bytes there since") {
        REQUIRE(copies.addCopy(from, source));
        REQUIRE(writeFileAtomic(media / "take-3.wav", "take bytes"));
        REQUIRE(attach());
        CHECK(copies.created() == 0);
    }
    SUBCASE("other bytes there: never replaced") {
        REQUIRE(writeFileAtomic(media / "take-3.wav", "other bytes"));
        REQUIRE(copies.addCopy(from, source));
        CHECK(requireError(attach()).code == "media.changed");
        CHECK(text() == "other bytes");
    }
    SUBCASE("the original changed") {
        REQUIRE(writeFileAtomic(from, "new bytes"));
        CHECK(requireError(copies.addCopy(from, source)).code == "media.changed");
    }
    copies = NewMedia(*f.app);
    CHECK_FALSE(fs::exists(media / ".pending"));
}

TEST_CASE("a file a rolled-back edit took away again is not attached") {
    Rig f;
    const std::vector<std::uint8_t> bytes{1, 2, 3};
    const auto from = f.root.path / "abc";
    REQUIRE(writeFileAtomic(from, bytes));
    model::MediaSource source;
    source.path = "music-abc.wav";
    source.hash = requireValue(sha256File(from));
    NewMedia first(*f.app), second(*f.app);
    REQUIRE(first.addNamed(bytes, source));
    const auto refused = first.attach(*f.app, [&](Sources) -> Status {
        REQUIRE(second.addNamed(bytes, source));  // another job's worker finds it
        return Error("test.refused", "no");
    });
    CHECK_FALSE(refused);
    first = NewMedia(*f.app);
    REQUIRE(f.files().empty());
    CHECK(requireError(second.attach(*f.app, [](Sources) { return Status{}; })).code ==
          "media.changed");
}

TEST_CASE("a file that is there already is read by the worker, not when it is published") {
    Rig f;
    const std::vector<std::uint8_t> bytes{1, 2, 3}, other{1, 2, 4};
    const auto file = f.app->mediaDir() / "music-abc.wav";
    REQUIRE(writeFileAtomic(file, bytes));
    model::MediaSource source;
    source.path = "music-abc.wav";
    source.hash = requireValue(sha256File(file));
    NewMedia media(*f.app);
    REQUIRE(media.addNamed(bytes, source));
    CHECK(f.files() == Names{"music-abc.wav"});  // nothing written a second time
    // Other content under the same size and time: only a read would tell.
    const auto time = fs::last_write_time(file);
    REQUIRE(writeFileAtomic(file, other));
    fs::last_write_time(file, time);
    CHECK(media.attach(*f.app, [&](Sources) { return Status{}; }));
    CHECK(requireValue(f.app->knownHashes().of(file)) == source.hash);
    CHECK(fs::exists(file));
}

TEST_CASE("jobs that write at the same time do not take each other's folder away") {
    Rig f;
    std::vector<std::vector<NewMedia>> work(4);
    for (auto& mine : work)
        for (int i = 0; i < 3000; ++i) mine.emplace_back(*f.app);
    std::atomic<int> failed{0};
    std::vector<std::thread> threads;
    for (auto& mine : work)
        threads.emplace_back([&] {
            const std::vector<std::uint8_t> bytes{1, 2, 3};
            model::MediaSource source;
            source.path = "music-abc.wav";
            source.hash = "sha256:abc";
            for (; !mine.empty(); mine.pop_back())
                if (!mine.back().addNamed(bytes, source)) ++failed;
        });
    for (auto& thread : threads) thread.join();
    CHECK(failed == 0);
    CHECK(f.files().empty());
}

TEST_CASE("a command that writes no file leaves the pending folder alone") {
    Rig f;
    const auto pending = f.app->mediaDir() / ".pending";
    fs::create_directories(pending);
    {
        NewMedia media(*f.app);
        REQUIRE(media.attach(*f.app, [](Sources) -> Status { return {}; }));
    }
    CHECK(fs::is_empty(pending));
}

TEST_CASE("opening a project removes what a crash left, and not what a running copy writes") {
    Rig f, other;
    const auto song = f.root.path / "song" / "song.json";
    for (Rig* app : {&f, &other}) {
        if (app == &f)
            REQUIRE(app->app->save(song));
        else
            REQUIRE(app->app->open(song));
    }
    const auto pending = f.app->mediaDir() / ".pending";
    const auto leave = [&](const char* name, bool locked, bool file, std::chrono::hours age) {
        const auto folder = pending / name;
        fs::create_directories(folder);
        const auto put = [&](const fs::path& at) {
            REQUIRE(writeFileAtomic(at, "unfinished"));
            fs::last_write_time(at, fs::file_time_type::clock::now() - age);
        };
        if (locked) put(folder / engine::detail::kSessionLockName);
        if (file) put(folder / "1");
        fs::last_write_time(folder, fs::file_time_type::clock::now() - age);
        return folder;
    };
    using std::chrono::hours;
    const auto crashed = leave("1-1", true, true, hours(0));
    // Another copy may be about to take the lock, or can have been unable to.
    const auto starting = leave("1-2", false, false, hours(0));
    const auto unlocked = leave("1-3", false, true, hours(20));
    const auto forgotten = leave("1-4", false, true, hours(30));
    NewMedia media(*other.app);
    REQUIRE(media.add(sound(0.1f), "still rendering"));

    REQUIRE(f.app->open(song));
    CHECK_FALSE(fs::exists(crashed));
    CHECK(fs::exists(starting));
    CHECK(fs::exists(unlocked));
    CHECK_FALSE(fs::exists(forgotten));
    CHECK(media.attach(*other.app, [](Sources) -> Status { return {}; }));
    CHECK(fs::exists(f.app->mediaDir() / "still rendering.wav"));

    fs::remove_all(starting);
    fs::remove_all(unlocked);
    leave("1-5", true, true, hours(0));
    REQUIRE(f.app->open(song));
    CHECK_FALSE(fs::exists(pending));
}

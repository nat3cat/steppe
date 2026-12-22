// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Files commands make for the project: named, published and dropped as one (NewMedia).
#include "new_media.h"

#include <supple/base/files.h>
#include <supple/base/sha256.h>

#include <supple/test/result.h>

#include <algorithm>
#include <limits>

#include "app_test_support.h"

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

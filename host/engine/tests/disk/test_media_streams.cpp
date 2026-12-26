// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the media cache reads from the disk is what it would hold in memory,
// sample for sample, and which of the two it does.
#include <algorithm>
#include <fstream>

#include "disk/page_sources.h"
#include "disk/slow_disk.h"
#include "disk/source_audio.h"
#include "supple/model/session.h"

using namespace supple;
using namespace supple::engine;
using namespace disk_audio;
using engine::detail::SourceAudio;
using model::Id;
namespace fs = std::filesystem;

namespace {

const fs::path kSine = fs::path(REPOSITORY_DIR) / "libs/audio-file/tests/data";

// Runs of `audio`, in an order no page follows, against what is held.
void checkSame(const SourceAudio& audio, const audio::AudioData& held) {
    REQUIRE(audio.stream());
    REQUIRE(audio.channels() == held.channelCount());
    REQUIRE(audio.frames() == static_cast<std::int64_t>(held.frames()));
    CHECK(audio.sampleRate() == held.sampleRate);
    CHECK(audio.truncated() == held.truncated);
    std::vector<std::int64_t> starts;
    constexpr std::size_t kRun = 5000;
    for (std::int64_t at = -100; at < audio.frames() + 100; at += kRun) starts.push_back(at);
    std::shuffle(starts.begin(), starts.end(), std::minstd_rand(5));
    std::vector<std::vector<float>> run(audio.channels(), std::vector<float>(kRun));
    std::vector<float*> out;
    for (auto& channel : run) out.push_back(channel.data());
    std::int64_t wrong = 0;
    for (const std::int64_t at : starts) {
        REQUIRE(audio.read(at, kRun, out.data()));
        for (std::size_t c = 0; c < run.size(); ++c)
            for (std::size_t i = 0; i < kRun; ++i) {
                const std::int64_t f = at + static_cast<std::int64_t>(i);
                const bool inside = f >= 0 && f < audio.frames();
                wrong +=
                    run[c][i] != (inside ? held.channels[c][static_cast<std::size_t>(f)] : 0.f);
            }
    }
    CHECK(wrong == 0);
}

std::size_t filesIn(const fs::path& folder) {
    std::error_code ec;
    std::size_t count = 0;
    for (auto it = fs::directory_iterator(folder, ec); !ec && it != fs::directory_iterator();
         it.increment(ec))
        ++count;
    return count;
}

// A session whose track plays each of `takes` for its item's length of a second.
struct Session {
    model::EditTxn t{model::Session::create(model::Project::linear()), 1};
    Id track;
    Session() {
        model::Track tr;
        tr.parent = model::kMaster;
        track = t.create(tr);
        t.modify<model::Track>(model::kMaster,
                               [&](model::Track& m) { m.children.push_back(track); });
    }
    Id media(const std::string& file, double seconds, int channels = 1) {
        return t.create(model::MediaSource{file, "", "wav", 48000, channels,
                                           static_cast<std::int64_t>(seconds * 48000)});
    }
    Id take(Id source, const std::function<void(model::Take&)>& change = {}) {
        model::Take take;
        take.source = source;
        if (change) change(take);
        const Id id = t.create(take);
        model::Item item;
        item.track = track;
        item.length = 2;
        item.takes = {id};
        item.activeTake = id;
        t.create(item);
        return id;
    }
    model::Session done() { return t.commit().value(); }
};

void warp(model::Take& take) { take.stretchMarkers = {{0, 0}, {.4, .5}, {1.1, 1}}; }

}  // namespace

TEST_CASE("every format and variant plays from the disk as it does from memory") {
    const SlowDisk disk("supple-media-streams-");
    const auto sound = noise(1.3, 2, 3, 44100);
    const fs::path folder = disk.folder.path;
    REQUIRE(audio::writeWav(folder / "16.wav", sound, {.format = audio::SampleFormat::Pcm16}));
    REQUIRE(audio::writeWav(folder / "24.wav", sound, {.format = audio::SampleFormat::Pcm24}));
    REQUIRE(audio::writeWav(folder / "float.wav", sound, {.format = audio::SampleFormat::Float32}));
    // One whose header promises more than there is.
    fs::copy_file(folder / "24.wav", folder / "cut.wav");
    fs::resize_file(folder / "cut.wav", fs::file_size(folder / "cut.wav") / 2);
    const std::vector<fs::path> files = {folder / "16.wav",      folder / "24.wav",
                                         folder / "float.wav",   folder / "cut.wav",
                                         kSine / "sine440.flac", kSine / "sine440.mp3"};
    const std::vector<std::pair<double, MediaVariant>> variants = {
        {0, {}},
        {48000, {}},
        {48000, {.playrate = 1.37, .preservePitch = false}},
        {44100, {.playrate = 1, .pitch = -5, .preservePitch = false}},
        {48000, {.playrate = .8}},
        {48000, {.pitch = 3}}};
    MediaCache streamed(disk.streamed()), held(SlowDisk::held());
    for (const fs::path& file : files)
        for (const auto& [rate, variant] : variants) {
            CAPTURE(file.string());
            CAPTURE(rate);
            CAPTURE(variant.playrate);
            CAPTURE(variant.pitch);
            const auto audio = requireValue(streamed.open(file, rate, variant));
            checkSame(*audio, *requireValue(held.get(file, rate, variant)));
            CHECK(requireValue(streamed.open(file, rate, variant)) == audio);
        }
    // What had to be converted is there for the next cache, or the next start.
    const std::size_t made = filesIn(folder / "cache");
    MediaCache again(disk.streamed());
    for (const fs::path& file : files)
        for (const auto& [rate, variant] : variants)
            (void)requireValue(again.open(file, rate, variant));
    CHECK(filesIn(folder / "cache") == made);
}

TEST_CASE("warped takes play from the disk as they do from memory") {
    const SlowDisk disk("supple-warp-streams-");
    REQUIRE(audio::writeWav(disk.folder.path / "media" / "a.wav", noise(2, 2, 1)));
    REQUIRE(audio::writeWav(disk.folder.path / "media" / "b.wav", noise(2, 1, 2)));
    Session s;
    const Id a = s.take(s.media("a.wav", 2, 2), warp), b = s.take(s.media("b.wav", 2), warp);
    for (const Id take : {a, b})
        s.t.modify<model::Take>(take, [&](model::Take& t) { t.warpPeers = {a, b}; });
    SUBCASE("once") {}
    SUBCASE("in a loop, over three and a half passes") {
        for (const Id item : {Id{model::Kind::Item, 1}, Id{model::Kind::Item, 2}})
            s.t.modify<model::Item>(item, [](model::Item& it) {
                it.loop = true;
                it.length = 14;
            });
        for (const Id take : {a, b})
            s.t.modify<model::Take>(take, [](model::Take& t) {
                t.startOffset = 1.7;
                t.stretchMarkers = {{1.7, 0}, {2.3, .5}, {3.7, 2}};
            });
    }
    const auto session = s.done();
    MediaCache streamed(disk.streamed()), held(SlowDisk::held());
    const auto from = requireValue(streamed.prepareSources(session, disk.folder.path, 44100));
    const auto to = requireValue(held.prepareSources(session, disk.folder.path, 44100));
    for (const Id take : {a, b}) {
        REQUIRE(from->takes.at(take).data);
        CHECK(from->takes.at(take).itemLocal);
        REQUIRE(to->takes.at(take).data->held());
        checkSame(*from->takes.at(take).data, *to->takes.at(take).data->held());
    }
}

TEST_CASE("a warped take whose file is missing leaves the others playing") {
    const SlowDisk disk("supple-warp-missing-");
    REQUIRE(audio::writeWav(disk.folder.path / "media" / "a.wav", noise(2, 1, 1)));
    Session s;
    const Id there = s.take(s.media("a.wav", 2), warp), gone = s.take(s.media("b.wav", 2), warp);
    const auto session = s.done();
    for (const auto& options : {disk.streamed(), SlowDisk::held()}) {
        MediaCache cache(options);
        const auto sources = requireValue(cache.prepareSources(session, disk.folder.path, 48000));
        CHECK(sources->takes.at(there).data);
        CHECK_FALSE(sources->takes.at(gone).data);
        CHECK(sources->takes.at(gone).error);
    }
}

TEST_CASE("long audio plays from the disk, and the longest of the rest when it is too much") {
    const SlowDisk disk("supple-media-share-");
    for (const auto& [name, seconds] :
         {std::pair{"long.wav", 5.}, {"a.wav", 3.}, {"b.wav", 2.}, {"c.wav", 1.}})
        REQUIRE(audio::writeWav(disk.folder.path / "media" / name, noise(seconds, 1, 1)));
    Session s;
    const Id source = s.media("long.wav", 5);
    const Id first = s.take(source), second = s.take(source, [](model::Take& t) {
        t.startOffset = 2;
        t.gainDb = -6;
    });
    const Id a = s.take(s.media("a.wav", 3)), b = s.take(s.media("b.wav", 2)),
             c = s.take(s.media("c.wav", 1));
    const auto session = s.done();
    const auto streams = [&](std::int64_t above, std::int64_t most) {
        auto options = disk.streamed();
        options.streamAbove = above * 48000;
        options.holdAtMost = most * 48000;
        MediaCache cache(options);
        const auto sources = requireValue(cache.prepareSources(session, disk.folder.path, 48000));
        CHECK(sources->takes.at(first).data == sources->takes.at(second).data);
        std::string out;
        for (const auto& [name, id] : {std::pair{'l', first}, {'a', a}, {'b', b}, {'c', c}})
            if (sources->takes.at(id).data->stream()) out += name;
        return out;
    };
    CHECK(streams(5, 100).empty());
    CHECK(streams(4, 100) == "l");
    CHECK(streams(4, 6) == "l");
    CHECK(streams(4, 5) == "la");
    CHECK(streams(4, 2) == "lab");
    CHECK(streams(0, 0) == "labc");
}

TEST_CASE("without a folder for converted audio, it is held while that can be") {
    const SlowDisk disk("supple-media-nofolder-");
    std::ofstream(disk.folder.path / "file") << "x";
    auto options = disk.streamed();
    options.folder = disk.folder.path / "file";  // a file is where it should be
    MediaCache cache(options);
    CHECK(requireValue(cache.open(kSine / "sine440.flac", 48000))->held());
    REQUIRE(audio::writeWav(disk.folder.path / "a.wav", noise(1, 1, 1)));
    CHECK(requireValue(cache.open(disk.folder.path / "a.wav", 48000))->stream());  // needs none
    options.holdAtMost = 1000;
    MediaCache small(options);
    const auto refused = small.open(kSine / "sine440.flac", 48000);
    REQUIRE_FALSE(refused);
    CHECK(refused.error().code == "media.cache");
    CHECK_FALSE(refused.error().hint.empty());
}

TEST_CASE("a file that changed while it plays fails, and is opened anew") {
    const SlowDisk disk("supple-media-changed-");
    const fs::path file = disk.folder.path / "a.wav";
    // Written over where it is, as an editor may.
    const auto write = [&](const audio::AudioData& sound) {
        const auto bytes = requireValue(audio::encodeWav(sound));
        std::ofstream(file, std::ios::binary)
            .write(reinterpret_cast<const char*>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
    };
    const auto after = noise(2, 1, 2);
    write(noise(2, 1, 1));
    MediaCache cache(disk.streamed()), other(disk.streamed());
    std::vector<float> out(100);
    float* const to[] = {out.data()};
    const auto audio = requireValue(cache.open(file, 0));
    const auto named = requireValue(other.open(file, 0, {}, "sha256:one"));
    REQUIRE(audio->read(0, 100, to));
    REQUIRE(named->read(0, 100, to));
    write(after);
    fs::last_write_time(file, fs::last_write_time(file) + std::chrono::hours(1));
    const auto failed = audio->read(90000, 100, to);
    REQUIRE_FALSE(failed);
    CHECK(failed.error().code == "engine.media_changed");
    CHECK(audio->read(0, 100, to));  // what had come stays
    // A name that says what it holds is believed, as when it is held.
    CHECK(named->read(90000, 100, to));
    const auto anew = requireValue(cache.open(file, 0));
    CHECK(anew != audio);
    REQUIRE(anew->read(90000, 100, to));
    CHECK(out[5] == requireValue(audio::readAudio(file)).channels[0][90005]);

    // Shorter than it was, it is no longer that audio, whatever its name.
    write(noise(1.5, 1, 1));
    disk.reader->pause();  // it lets go of the file
    disk.reader->resume("/a", "/b");
    const auto shorter = named->read(60000, 100, to);
    REQUIRE_FALSE(shorter);
    CHECK(shorter.error().code == "engine.media_changed");
}

TEST_CASE("a file that was opened and not read yet is not held open") {
    // Any number of them may wait: the reader limits only those it reads.
    const SlowDisk disk("supple-media-unread-");
    const fs::path file = disk.folder.path / "a.wav";
    const auto sound = noise(.1, 1, 1);
    REQUIRE(audio::writeWav(file, sound, {.format = audio::SampleFormat::Float32}));
    const auto pages = requireValue(engine::detail::FilePages::open(file, false));
    CHECK_FALSE(pages->holdsFile());
    CHECK(pages->frames() == static_cast<std::int64_t>(sound.frames()));
    float sample = 0;
    float* const out[] = {&sample};
    REQUIRE(pages->read(100, 1, out));
    CHECK(sample == sound.channels[0][100]);
    CHECK(pages->holdsFile());

    // It has to be the file it was, also before the first read.
    const auto changed = requireValue(engine::detail::FilePages::open(file, false));
    fs::last_write_time(file, fs::last_write_time(file) + std::chrono::hours(1));
    const auto read = changed->read(100, 1, out);
    REQUIRE_FALSE(read);
    CHECK(read.error().code == "engine.media_changed");
}

TEST_CASE("a file that moved with its folder plays on") {
    const SlowDisk disk("supple-media-moved-");
    const fs::path from = disk.folder.path / "from", to = disk.folder.path / "to";
    const auto sound = noise(3, 1, 1);
    REQUIRE(audio::writeWav(from / "media" / "a.wav", sound));
    MediaCache cache(disk.streamed()), held(SlowDisk::held());
    const auto audio = requireValue(cache.open(from / "media" / "a.wav", 44100));
    std::vector<float> out(100);
    float* const into[] = {out.data()};
    REQUIRE(audio->read(0, 100, into));
    disk.reader->pause();
    fs::rename(from, to);
    disk.reader->resume(from, to);
    checkSame(*audio, *requireValue(held.get(to / "media" / "a.wav", 44100)));
}

TEST_CASE("cancelling the preparation of long audio stops it and leaves nothing") {
    const SlowDisk disk("supple-media-cancel-");
    REQUIRE(audio::writeWav(disk.folder.path / "media" / "a.wav", noise(8, 1, 1)));
    fs::create_directories(disk.folder.path / "media");
    fs::copy_file(kSine / "sine440.flac", disk.folder.path / "media" / "b.wav");
    const auto stopsAt = [&](const model::Session& session, int count) {
        MediaCache cache(disk.streamed());
        int asked = 0;
        const auto result = cache.prepareSources(session, disk.folder.path, 48000,
                                                 [&] { return ++asked >= count; });
        REQUIRE_FALSE(result);
        CHECK(result.error().code == "job.cancelled");
        CHECK(asked < count + 5);
        CHECK_FALSE(cache.sources());
        CHECK(filesIn(disk.folder.path / "cache") == 0);
    };
    Session decode, stretch;
    decode.take(decode.media("b.wav", 1));
    stretch.take(stretch.media("a.wav", 8), warp);
    stopsAt(decode.done(), 3);
    stopsAt(stretch.done(), 6);
}

TEST_CASE("media that would last too long is refused") {
    const SlowDisk disk("supple-media-long-");
    // Eight frames a second: 48000 / 8 as many to play, and a hundred times that.
    auto slow = noise(30000. / 8, 1, 1, 8);
    REQUIRE(audio::writeWav(disk.folder.path / "slow.wav", slow));
    MediaCache cache(disk.streamed());
    CHECK(cache.open(disk.folder.path / "slow.wav", 48000));
    const auto refused =
        cache.open(disk.folder.path / "slow.wav", 48000, {.playrate = .01, .preservePitch = false});
    REQUIRE_FALSE(refused);
    CHECK(refused.error().code == "engine.media_too_long");
}

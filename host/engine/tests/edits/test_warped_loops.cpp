// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Audio warp in items that loop: the stretch markers are of one pass, and every pass
// plays through them.
#include <algorithm>
#include <cmath>
#include <random>

#include "edits/warp_host.h"
#include "items/transients.h"
#include "supple/audio/audio_file.h"
#include "supple/model/audio_warp.h"
#include "supple/model/follow.h"

using namespace warp_test;
using model::Id;
using model::Kind;

namespace {

audio::AudioData noise(std::size_t frames, double rate, std::size_t channels) {
    std::minstd_rand random(11);
    std::uniform_real_distribution<float> any(-.5f, .5f);
    audio::AudioData out;
    out.sampleRate = rate;
    out.channels.assign(channels, std::vector<float>(frames));
    for (auto& channel : out.channels)
        for (float& sample : channel) sample = any(random);
    return out;
}

// Drum hits at `at`, in seconds, of mono audio of one second.
audio::AudioData drums(const std::vector<double>& at) {
    audio::AudioData out;
    out.sampleRate = 48000;
    out.channels.assign(1, std::vector<float>(48000));
    for (const double hit : at)
        for (std::size_t n = 0; n < 2400; ++n)
            if (const auto to = static_cast<std::size_t>(hit * 48000) + n; to < out.frames())
                out.channels[0][to] +=
                    static_cast<float>(.8 * std::exp(-double(n) / 250) * std::cos(double(n) * .08));
    return out;
}

// The only item of a song: `sound`, looped over `beats` at 120 bpm.
struct Loop : WarpHost {
    Loop(const audio::AudioData& sound, double beats, double start = 0) {
        run("item.remove", R"({"item":"it_1"})");
        const auto path = root / "loop.wav";
        REQUIRE(audio::writeWav(path, sound, {.format = audio::SampleFormat::Float32}));
        const auto made =
            requireValue(bus->execute({"item.add",
                                       json::Value::object({{"track", "tr_1"},
                                                            {"position", 0},
                                                            {"length", beats},
                                                            {"audio_file", path.string()}}),
                                       {cmd::Origin::Type::Test, "warp", {}}}));
        item = *Id::parse(made.find("item")->asString());
        take = *Id::parse(made.find("take")->asString());
        edit("item.set", {{"item", item.str()}, {"loop", true}});
        edit("take.set", {{"take", take.str()}, {"start_offset", start}});
    }
    template <std::size_t N>
    json::Value edit(const char* name, json::Member (&&args)[N]) {
        return requireValue(bus->execute(
            {name, json::Value::object(std::move(args)), {cmd::Origin::Type::Test, "warp", {}}}));
    }
    const model::Take& taken() const { return *app->head().takes.find(take); }
    double loop() const {
        return model::loopSeconds(app->head(), *app->head().items.find(item), taken());
    }
    audio::AudioData play(double seconds, std::optional<Id> track = {}) {
        return played(app->head(), seconds, track);
    }
    audio::AudioData played(const model::Session& s, double seconds, std::optional<Id> track = {}) {
        InstancePool pool([](const model::PluginRef&) -> Result<host::PluginInfo> {
            return Error("test.plugin", "no plugin");
        });
        OfflineSettings settings;
        settings.endSeconds = seconds;
        settings.projectDir = app->projectDir();
        settings.track = track;
        auto out = requireValue(renderOffline(s, pool, settings));
        CHECK(out.warnings.empty());
        return std::move(out.audio);
    }
    Id item, take;
};

double peak(const audio::AudioData& sound) {
    float most = 0;
    for (const auto& channel : sound.channels)
        for (const float sample : channel) most = std::max(most, std::abs(sample));
    return double(most);
}

// Where the hits of `source` are heard in `seconds` of an item.
void checkHits(const audio::AudioData& sound, const std::vector<double>& expected) {
    const auto hits = requireValue(detectTransients(sound, .5));
    REQUIRE(hits.size() == expected.size());
    for (std::size_t i = 0; i < hits.size(); ++i) {
        CAPTURE(i);
        CHECK(std::abs(hits[i] - expected[i]) < .02);
    }
}

}  // namespace

TEST_CASE("a loop through a map that changes nothing is the loop, sample for sample") {
    double rate = 48000, start = 0;
    SUBCASE("at the project's rate") {}
    SUBCASE("resampled, from inside the audio") {
        rate = 44100;
        start = .2;
    }
    Loop song(noise(30011, rate, 2), 5, start);
    const auto plain = song.play(2.6);
    CHECK(peak(plain) > .1);
    // A point of the second pass, which is one of the first.
    song.edit("take.stretch.add", {{"take", song.take.str()}, {"item_pos", 30011 / rate + .3}});
    REQUIRE(song.taken().stretchMarkers.size() == 3);
    CHECK(song.taken().stretchMarkers[1].itemPos == doctest::Approx(.3));
    REQUIRE(model::activeWarp(song.taken()));
    CHECK(bool(song.play(2.6).channels == plain.channels));
}

TEST_CASE("every pass of a warped loop plays its hits where the markers put them") {
    // At .9 of its speed a pass is a second and a ninth, which no beat follows.
    Loop song(drums({.1, .35, .7}), 8, .2);
    song.edit("take.set", {{"take", song.take.str()}, {"playrate", .9}});
    song.edit("take.stretch.add",
              {{"take", song.take.str()}, {"source_pos", .35}, {"item_pos", .25}});
    const double pass = 1 / .9;
    const double slope = (pass - .25) / .85;  // from the marker to the end of the pass
    std::vector<double> expected;
    for (int k = 0; k < 4; ++k)
        for (const double at : {.25, .25 + .35 * slope, .25 + .75 * slope})
            if (k * pass + at < 4) expected.push_back(k * pass + at);
    CHECK(expected.size() == 11);
    checkHits(song.play(4), expected);
}

TEST_CASE("the markers of a loop are edited in any of its passes") {
    Loop song(drums({.1, .35, .7}), 8);
    const auto take = song.take.str();
    song.edit("take.stretch.add", {{"take", take}, {"source_pos", .35}, {"item_pos", 2.4}});
    REQUIRE(song.taken().stretchMarkers.size() == 3);
    CHECK(song.taken().stretchMarkers[1].sourcePos == doctest::Approx(.35));
    CHECK(song.taken().stretchMarkers[1].itemPos == doctest::Approx(.4));
    CHECK(song.taken().stretchMarkers[2].itemPos == doctest::Approx(1));
    song.edit("take.stretch.move", {{"take", take}, {"index", 1}, {"item_pos", 3.3}});
    CHECK(song.taken().stretchMarkers[1].itemPos == doctest::Approx(.3));
    // Where the start of a pass is, there is a marker already.
    song.edit("take.stretch.add", {{"take", take}, {"item_pos", 3}});
    CHECK(song.taken().stretchMarkers.size() == 3);
    const model::AudioWarpMap map(song.taken(), song.loop());
    CHECK(map.passSeconds() == doctest::Approx(1));
    CHECK(map.sourceAt(2.3) == doctest::Approx(2.35));
    song.edit("take.stretch.remove", {{"take", take}, {"index", 1}});
    CHECK(song.taken().stretchMarkers.size() == 2);
}

TEST_CASE("a warped item that is made to loop repeats the audio its markers cover") {
    // Marked over its two seconds while it did not loop; the audio lasts one.
    Loop song(drums({.1, .35, .7}), 4);
    const auto take = song.take.str();
    song.edit("item.set", {{"item", song.item.str()}, {"loop", false}});
    song.edit("take.stretch.add", {{"take", take}, {"source_pos", .35}, {"item_pos", .45}});
    CHECK(song.taken().stretchMarkers.back().itemPos == doctest::Approx(2));
    song.edit("item.set", {{"item", song.item.str()}, {"loop", true}});
    const double slope = (2 - .45) / (2 - .35);
    const double pass = .45 + .65 * slope;
    std::vector<double> expected;
    for (const double k : {0., pass})
        for (const double at : {.1 * .45 / .35, .45, .45 + .35 * slope})
            if (k + at < 2) expected.push_back(k + at);
    checkHits(song.play(2), expected);
    // The next edit ends the markers where the pass does.
    song.edit("take.stretch.add", {{"take", take}, {"item_pos", .2}});
    CHECK(song.taken().stretchMarkers.back().itemPos == doctest::Approx(pass));
    CHECK(song.taken().stretchMarkers.back().sourcePos == doctest::Approx(1));
    checkHits(song.play(2), expected);
}

TEST_CASE("a split warped loop plays on, and heals") {
    Loop song(noise(48000, 48000, 1), 8, .3);
    song.edit("take.stretch.add",
              {{"take", song.take.str()}, {"source_pos", .5}, {"item_pos", .3}});
    const auto whole = song.taken();
    const auto split = song.edit("item.split", {{"item", song.item.str()}, {"at", 5}});
    const Id right = *Id::parse(split.find("right")->asString());
    const auto& second =
        *song.app->head().takes.find(*song.app->head().items.find(right)->activeTake);
    const model::AudioWarpMap before(whole, song.loop()), after(second, song.loop());
    for (const double at : {0., .1, .55, .9, 1.4})
        CHECK(std::remainder(after.sourceAt(at) - before.sourceAt(at + 2.5), 1.) ==
              doctest::Approx(0));
    song.run("item.heal", R"({"items":[")" + song.item.str() + "\",\"" + right.str() + "\"]}");
    CHECK(song.app->head().items.size() == 1);
    CHECK(song.taken().stretchMarkers == whole.stretchMarkers);
}

TEST_CASE("a part of a loop plays on to the end of its pass when it no longer loops") {
    Loop song(noise(48000, 48000, 1), 8, .2);
    bool markers = false;
    SUBCASE("as it is") {}
    SUBCASE("through markers") {
        markers = true;
        song.edit("take.stretch.add",
                  {{"take", song.take.str()}, {"source_pos", .5}, {"item_pos", .35}});
    }
    const auto split = song.edit("item.split", {{"item", song.item.str()}, {"at", 5}});
    song.item = *Id::parse(split.find("right")->asString());
    song.take = *song.app->head().items.find(song.item)->activeTake;
    const model::Take whole = song.taken();
    const double loop = song.loop();
    const auto before = song.play(4).channels[0];
    song.edit("item.set", {{"item", song.item.str()}, {"loop", false}});
    const auto after = song.play(4).channels[0];
    // From 2.5 s on, .3 s of its third pass are left, or .33 through the markers.
    for (const double at : {0., .1, .2, .29})
        CHECK(model::audioSourceAt(song.taken(), at) + 2 ==
              doctest::Approx(model::audioSourceAt(whole, at, loop)));
    const auto loudest = [&](std::size_t from, std::size_t to) {
        float most = 0;
        for (std::size_t k = from; k < to; ++k) most = std::max(most, std::abs(after[k]));
        return most;
    };
    CHECK(loudest(130000, 134000) > .1f);
    CHECK(loudest(150000, after.size()) < 1e-6f);
    if (!markers) CHECK(std::equal(before.begin(), before.begin() + 134400, after.begin()));
}

TEST_CASE("a part of a loop of notes plays on to the end of its pass when it no longer loops") {
    WarpHost song;
    const auto made = requireValue(
        song.bus->execute({"item.add",
                           *json::parse(R"({"track": "tr_1", "position": 0, "length": 16,
            "notation": "1: C4:q D4:q E4:q F4:q"})"),
                           {cmd::Origin::Type::Test, "warp", {}}}));
    const auto item = made.find("item")->asString();
    song.run("item.set", R"({"item": ")" + item + R"(", "loop": true})");
    const auto split =
        requireValue(song.bus->execute({"item.split",
                                        json::Value::object({{"item", item}, {"at", 10}}),
                                        {cmd::Origin::Type::Test, "warp", {}}}));
    const auto right = split.find("right")->asString();
    const auto keys = [&] {
        std::vector<int> out;
        for (const auto& note : model::soundingNoteList(song.app->head(), *Id::parse(right), 960))
            out.push_back(note.pitch);
        return out;
    };
    CHECK(keys() == std::vector{64, 65, 60, 62, 64, 65});
    song.run("item.set", R"({"item": ")" + right + R"(", "loop": false})");
    CHECK(keys() == std::vector{64, 65});
}

TEST_CASE("peers that loop keep their phase over every pass") {
    // The second microphone heard the inverse, and its file begins elsewhere in the loop.
    const auto first = noise(40000, 48000, 1);
    auto second = first;
    constexpr std::size_t kLater = 7001;
    for (std::size_t i = 0; i < first.frames(); ++i)
        second.channels[0][(i + kLater) % first.frames()] = -first.channels[0][i];
    Loop song(first, 8, .1);
    REQUIRE(audio::writeWav(song.root / "second.wav", second,
                            {.format = audio::SampleFormat::Float32}));
    song.run("track.add", R"({"name":"Second"})");
    const auto s = song.app->head();
    model::EditTxn t(s, s.version + 1);
    auto media = *s.media.find(*song.taken().source);
    media.path = (song.root / "second.wav").string();
    media.hash.clear();
    auto take = song.taken();
    take.source = t.create(media);
    take.stretchMarkers = {{.1, 0, 0}, {.4, .35, 0}, {.1 + 40000. / 48000, .9, 0}};
    const std::vector<Id> peers{song.take, {Kind::Take, s.next[Kind::Take]}};
    take.warpPeers = peers;
    t.modify<model::Take>(song.take, [&](model::Take& other) {
        other.stretchMarkers = take.stretchMarkers;
        other.warpPeers = peers;
    });
    model::slipAudioTake(take, double(kLater) / 48000);
    REQUIRE(t.create(take) == peers[1]);
    auto item = *s.items.find(song.item);
    item.track = {Kind::Track, 2};
    item.takes = {peers[1]};
    item.activeTake = peers[1];
    t.create(item);
    const auto both = requireValue(t.commit());
    CHECK(peak(song.played(both, 4, Id{Kind::Track, 1})) > .1);
    CHECK(peak(song.played(both, 4)) < 1e-5);
}

TEST_CASE("a loop of a bar in an odd metre is quantized to the bar") {
    // Bars of 7/16 last 0.875 s, and the audio a little less.
    auto sound = drums({.012, .26, .51});
    sound.channels[0].resize(41500);
    Loop song(sound, 7);
    song.run("timesig.set", R"({"bar":1,"meter":"7/16"})");
    song.run("take.hits.set",
             R"({"take":")" + song.take.str() + R"(","positions":[0.012,0.26,0.51]})");
    song.run("audio.quantize", R"({"grid":0.5,"items":[")" + song.item.str() + R"("]})");
    CHECK(model::AudioWarpMap(song.taken(), song.loop()).passSeconds() == doctest::Approx(.875));
}

TEST_CASE("quantizing a loop puts the hits of every pass on the grid") {
    // A second and a bit: a pass is 2.06 beats.
    auto sound = drums({.012, .27, .52, .77});
    sound.channels[0].resize(49440);
    Loop song(sound, 7.9);
    const auto item = song.item.str(), take = song.take.str();
    song.run("take.hits.set", R"({"take":")" + take + R"(","positions":[0.012,0.27,0.52,0.77]})");
    const auto onGrid = [&](std::size_t count) {
        const auto hits = requireValue(detectTransients(song.play(3.95), .5));
        CHECK(hits.size() == count);
        for (const double hit : hits) CHECK(std::abs(std::remainder(hit, .25)) < .02);
    };
    SUBCASE("by warping") {
        const auto args = R"({"grid":0.5,"items":[")" + item + "\"]}";
        CHECK(song.run("audio.quantize", args).find("movements")->size() == 4);
        CHECK(model::AudioWarpMap(song.taken(), song.loop()).passSeconds() == doctest::Approx(1));
        onGrid(16);
        // Again, over the markers there are: nothing is left to move.
        const auto before = song.taken().stretchMarkers;
        song.run("audio.quantize", args);
        const auto& after = song.taken().stretchMarkers;
        REQUIRE(after.size() == before.size());
        for (std::size_t i = 0; i < before.size(); ++i) {
            CHECK(after[i].sourcePos == doctest::Approx(before[i].sourcePos));
            CHECK(after[i].itemPos == doctest::Approx(before[i].itemPos));
        }
    }
    SUBCASE("by slicing") {
        song.edit("take.set", {{"take", take}, {"start_offset", .9}});
        song.run("audio.quantize", R"({"grid":0.5,"mode":"slice","items":[")" + item + "\"]}");
        CHECK(song.app->head().items.size() == 16);
        onGrid(15);
    }
    SUBCASE("only with others that loop alike") {
        const auto other = song.edit("item.duplicate", {{"item", item}, {"to", 0}});
        song.edit("item.set", {{"item", item}, {"loop", false}});
        const auto refused =
            requireError(song.call("audio.quantize", R"({"grid":0.5,"items":[")" + item + "\",\"" +
                                                         other.find("id")->asString() + "\"]}"));
        CHECK(refused.code == "audio.alignment");
        CHECK(refused.hint.find("same length") != std::string::npos);
    }
}

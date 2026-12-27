// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Audio clips with stretch markers: what they play, and that they convert and are edited as items.
#include <supple/engine/media_cache.h>
#include <supple/model/audio_warp.h>
#include <supple/model/clip_window.h>
#include <supple/model/schemas.h>
#include <supple/model/stretched_together.h>
#include <supple/test/result.h>

#include <numbers>

#include "clip_player_support.h"

using namespace clip_player_test;

namespace {

constexpr double kRate = 48000;

// A chord, going on from its end to its start without a seam.
std::vector<float> chord(double seconds) {
    std::vector<float> out(static_cast<std::size_t>(seconds * kRate));
    for (std::size_t n = 0; n < out.size(); ++n)
        for (const double hz : {110., 220., 331., 440., 663.})
            out[n] += float(.12 * std::sin(2 * std::numbers::pi * hz * double(n) / kRate + hz));
    return out;
}
// Hits of 20 ms.
std::vector<float> drums(double seconds, const std::vector<double>& at) {
    std::vector<float> out(static_cast<std::size_t>(seconds * kRate));
    for (const double hit : at)
        for (std::size_t n = 0; n < 960; ++n)
            if (const auto to = static_cast<std::size_t>(hit * kRate) + n; to < out.size())
                out[to] += float(.8 * std::exp(-double(n) / 200) * std::cos(double(n) * .3));
    return out;
}

struct Warped : Project {
    fs::path write(const char* name, std::vector<float> samples) {
        audio::AudioData a;
        a.sampleRate = kRate;
        a.channels.push_back(std::move(samples));
        const auto path = root / name;
        REQUIRE(audio::writeWav(path, a, {.format = audio::SampleFormat::Float32}));
        return path;
    }
    // The one item of tr_1, from the song's start.
    void item(std::vector<float> samples) {
        auto args = j(R"({"track":"tr_1","position":0})");
        args["audio_file"] = write("item.wav", std::move(samples)).string();
        runArgs("item.add", args);
    }
    void clip(std::vector<float> samples, const char* track = "tr_1",
              const char* name = "clip.wav") {
        auto args = json::Value::object({{"track", track}, {"scene", "sc_1"}});
        args["audio_file"] = write(name, std::move(samples)).string();
        runArgs("clip.add", args);
    }
    const model::Clip& clipAt(const char* clip = "cl_1") const {
        return *app->head().clips.find(id(clip));
    }
    const model::Take& take(const char* take) const { return *app->head().takes.find(id(take)); }
    // The highest sample of the song.
    float loudest(std::vector<LaunchLogEntry> log) const {
        InstancePool pool = makePool();
        OfflineSettings settings;
        settings.endSeconds = 2;
        settings.projectDir = app->projectDir();
        settings.launches = std::move(log);
        const auto all = renderOffline(app->head(), pool, settings);
        REQUIRE(all);
        float most = 0;
        for (const float x : all->audio.channels[0]) most = std::max(most, std::abs(x));
        return most;
    }
    std::string refused(const char* command, std::string_view args) {
        return requireError(bus->execute({command, j(args), kOrigin})).code;
    }
};

// The first sample of each hit, but for one that a launch at 0 fades in.
std::vector<double> hitsIn(const std::vector<float>& audio) {
    std::vector<double> out;
    for (std::size_t n = 960; n < audio.size(); ++n)
        if (std::abs(audio[n]) > .3f) {
            out.push_back(double(n) / kRate);
            n += 2400;
        }
    return out;
}
void checkHits(const std::vector<float>& audio, const std::vector<double>& at) {
    const auto found = hitsIn(audio);
    CAPTURE(found);
    REQUIRE(found.size() == at.size());
    for (std::size_t i = 0; i < at.size(); ++i) CHECK(std::abs(found[i] - at[i]) < .002);
}
// The greatest step of the slope around each of `at`, over what it is elsewhere.
double worstSeam(const std::vector<float>& audio, std::int64_t period) {
    const auto bend = [&](std::int64_t n) {
        const auto x = [&](std::int64_t k) { return double(audio[std::size_t(n + k)]); };
        return std::abs(x(1) - 3 * x(0) + 3 * x(-1) - x(-2));
    };
    double seam = 0, elsewhere = 0;
    for (std::int64_t n = 1000; n + 2 < std::int64_t(audio.size()); ++n) {
        const std::int64_t to = (n + 8) % period;
        double& most = to < 16 ? seam : elsewhere;
        if (to < 16 || (to > 2000 && to < period - 2000)) most = std::max(most, bend(n));
    }
    return seam / elsewhere;
}

}  // namespace

TEST_CASE("a warped clip that plays once plays as its item, sample for sample") {
    Warped p;
    p.item(chord(1));
    p.run("take.stretch.add", R"({"take":"tk_1","source_pos":0.5,"item_pos":0.56})");
    SUBCASE("whole") {}
    SUBCASE("trimmed") {
        p.run("item.split", R"({"item":"it_1","at":0.5})");
        p.run("item.remove", R"({"item":"it_1"})");
        p.run("item.set", R"({"item":"it_2","position":0,"length":1})");
    }
    SUBCASE("a loop") { p.run("item.set", R"({"item":"it_1","loop":true,"length":7})"); }
    SUBCASE("with a take envelope") {
        p.run("env.add", R"({"take":"tk_1","param":"volume","points":[
            {"beat":0,"value":-6},{"beat":1,"value":-1},{"beat":2,"value":-12}]})");
    }
    const auto item = p.app->head().items.begin()->id.str();
    const auto arranged = p.render(4, {});
    p.runArgs("clip.add",
              json::Value::object({{"track", "tr_1"}, {"scene", "sc_1"}, {"item", item}}));
    p.run("clip.set", R"({"clip":"cl_1","mode":"once"})");
    // A launch fades audio in from the arrangement.
    const auto launched = p.render(4, {launch(0, "cl_1")});
    CHECK(differences(launched, kFade, {arranged.begin() + kFade, arranged.end()},
                      arranged.size() - kFade) == "no frame differs");
    CHECK(*std::max_element(arranged.begin(), arranged.end()) > .2f);
}

TEST_CASE("a warped clip goes round as its loop does, with its hits where the markers put them") {
    Warped p;
    SUBCASE("without a seam") {
        p.clip(chord(1));
        SUBCASE("one pass") {}
        SUBCASE("a loop of the whole audio, from inside it") {
            p.run("take.set", R"({"take":"tk_1","start_offset":0.3})");
            p.run("clip.set", R"({"clip":"cl_1","loop":{"on":true,"start":0,"length":1}})");
        }
        p.run("take.stretch.add", R"({"take":"tk_1","source_pos":0.6,"item_pos":0.35})");
        CHECK(p.clipAt().length == 1);
        const auto audio = p.render(4.5, {launch(0, "cl_1")});
        CHECK(worstSeam(audio, 48000) < 3);
        // As loud all along.
        const float most = *std::max_element(audio.begin(), audio.end());
        for (std::size_t n = 2400; n + 2400 < audio.size(); n += 2400)
            CHECK(*std::max_element(audio.begin() + n, audio.begin() + n + 2400) > .3f * most);
    }
    SUBCASE("a loop of the whole audio") {
        p.clip(drums(1, {.1, .6}));
        p.run("clip.set", R"({"clip":"cl_1","loop":{"on":true,"start":0,"length":1},"length":2})");
        p.run("take.stretch.add", R"({"take":"tk_1","source_pos":0.6,"item_pos":1.5})");
        checkHits(p.render(3.9, {launch(0, "cl_1")}),
                  {.083, .5, 1.083, 1.5, 2.083, 2.5, 3.083, 3.5});
    }
    SUBCASE("a loop of a part of it") {
        p.clip(drums(1, {.1, .4, .8}));
        p.run("take.stretch.add", R"({"take":"tk_1","source_pos":0.4,"item_pos":0.5})");
        p.run("clip.set",
              R"({"clip":"cl_1","loop":{"on":true,"start":0.25,"length":0.5},"length":1.25})");
        checkHits(p.render(3, {launch(0, "cl_1")}), {.25, .75, 1.5, 2, 2.75});
    }
    SUBCASE("shorter than its audio") {
        p.clip(drums(1, {.1, .4, .8}));
        p.run("take.stretch.add", R"({"take":"tk_1","source_pos":0.4,"item_pos":0.45})");
        p.run("clip.set", R"({"clip":"cl_1","length":0.5})");
        checkHits(p.render(2, {launch(0, "cl_1")}),
                  {.1125, .45, .6125, .95, 1.1125, 1.45, 1.6125, 1.95});
    }
}

TEST_CASE("a warped clip launched live plays as the offline replay" * doctest::description("rt")) {
    Warped p;
    p.clip(chord(1));
    p.run("take.stretch.add", R"({"take":"tk_1","source_pos":0.5,"item_pos":0.6})");
    p.run("clip.set", R"({"clip":"cl_1","length":0.75})");
    double rate = 1;
    SUBCASE("at the song's speed") {}
    SUBCASE("slower") { rate = .5; }
    SUBCASE("faster") { rate = 1.5; }
    bool keep = true;
    SUBCASE("keeping the pitch") {}
    SUBCASE("like a tape") { keep = false; }
    p.runArgs("transport.playrate.set",
              json::Value::object({{"rate", rate}, {"preserve_pitch", keep}}));
    for (const bool anticipative : {false, true}) {
        CAPTURE(anticipative);
        EngineOptions options;
        options.anticipative = anticipative;
        constexpr std::int64_t kFrames = 240000;
        const Live live = playLive(p.app->head(), p.app->projectDir(), options, 128, kFrames,
                                   {{200, {request("tr_1", "cl_1")}}});
        InstancePool pool = makePool();
        OfflineSettings settings;
        settings.endSeconds = 6;
        settings.blockSize = 128;
        settings.projectDir = p.app->projectDir();
        settings.launches = live.log;
        const auto replay = renderOffline(p.app->head(), pool, settings);
        REQUIRE(replay);
        const auto& again = replay->audio.channels[0];
        const std::size_t length = std::min(live.left.size() - live.latency, again.size());
        INFO(live.report);
        CHECK(differences(live.left, live.latency, again, length) == "no frame differs");
        CHECK(*std::max_element(live.left.begin(), live.left.end()) > .2f);
        CHECK(live.log.size() == 1);
    }
}

TEST_CASE("a long warped clip plays from the disk what it plays from memory") {
    Warped p;
    p.clip(chord(1));
    p.run("take.stretch.add", R"({"take":"tk_1","source_pos":0.5,"item_pos":0.6})");
    p.run("clip.set", R"({"clip":"cl_1","loop":{"on":true,"start":0,"length":1},"length":8})");
    const model::Session s = p.app->head();
    const auto prepared = [&](std::int64_t streamAbove) {
        MediaCacheOptions options;
        options.folder = p.root / "cache";
        options.streamAbove = streamAbove;
        MediaCache media(options);
        const auto sources = requireValue(media.prepareSources(s, p.app->projectDir(), kRate));
        const auto& audio = *sources->takes.at(id("tk_1")).data;
        CHECK((audio.stream() != nullptr) == (streamAbove == 0));
        std::vector<float> out(static_cast<std::size_t>(audio.frames()));
        float* to = out.data();
        REQUIRE(audio.read(0, out.size(), &to));
        return out;
    };
    const auto held = prepared(1 << 24), streamed = prepared(0);
    CHECK(held.size() == 384000);
    CHECK(held == streamed);
}

TEST_CASE("warped audio goes between items and clips and back unchanged") {
    Warped p;
    p.item(drums(2, {.1, .6, 1.1, 1.6}));
    p.run("take.stretch.add", R"({"take":"tk_1","source_pos":0.6,"item_pos":0.5})");
    p.run("take.stretch.add", R"({"take":"tk_1","source_pos":1.6,"item_pos":1.7})");
    SUBCASE("trimmed") {
        p.run("item.split", R"({"item":"it_1","at":0.5})");
        p.run("item.remove", R"({"item":"it_1"})");
    }
    SUBCASE("a loop") { p.run("item.set", R"({"item":"it_1","loop":true,"length":10})"); }
    const model::Id item = p.app->head().items.begin()->id;
    const model::Item before = *p.app->head().items.find(item);
    const auto takeBefore = model::toJson(*p.app->head().takes.find(*before.activeTake));
    p.runArgs("clip.add",
              json::Value::object({{"track", "tr_1"}, {"scene", "sc_1"}, {"item", item.str()}}));
    CHECK(model::toJson(*p.app->head().takes.find(*p.clipAt().activeTake)) == takeBefore);
    const auto made = p.runArgs(
        "item.add", json::Value::object(
                        {{"track", "tr_1"}, {"clip", "cl_1"}, {"position", before.position + 16}}));
    const model::Item& after =
        *p.app->head().items.find(*model::Id::parse(made.find("item")->asString()));
    CHECK(model::toJson(*p.app->head().takes.find(*after.activeTake)) == takeBefore);
    CHECK(after.length == before.length);
    CHECK(after.loop == before.loop);
}

TEST_CASE("a scene with warped clips is laid, and a performance of one is") {
    Warped p;
    p.clip(drums(1, {.1, .6}));
    p.run("take.stretch.add", R"({"take":"tk_1","source_pos":0.6,"item_pos":0.5})");
    std::vector<double> hits;
    SUBCASE("that go round") {
        hits = {.083, .5, 1.083, 1.5, 2.083, 2.5, 3.083, 3.5};
        SUBCASE("in the launcher") {}
        SUBCASE("laid") {
            p.run("scene.insert", R"({"scene":"sc_1","bar":1,"bars":2})");
            CHECK(p.app->head().items.size() == 1);
        }
    }
    SUBCASE("in passes") {
        p.run("clip.set", R"({"clip":"cl_1","length":0.75})");
        hits = {.083, .5, .833, 1.25, 1.583, 2, 2.333, 2.75, 3.083, 3.5, 3.833};
        SUBCASE("laid") {
            p.run("scene.insert", R"({"scene":"sc_1","bar":1,"bars":2})");
            CHECK(p.app->head().items.size() == 6);
        }
        SUBCASE("a performance") {
            auto performance = j(R"({"sample_rate":48000,"start":0,"frames":192000,"launches":[
                {"frame":0,"track":"tr_1","action":"clip","clip":"cl_1","anchor":0,"anchor_beat":0}]})");
            SUBCASE("") {}
            SUBCASE("that wraps inside a pass") {
                performance["loop"] = j(R"({"start":0,"end":96000})");
                hits = {.083, .5, .833, 1.25, 1.583, 2.083, 2.5, 2.833, 3.25, 3.583};
            }
            const auto done =
                p.runArgs("launch.commit", json::Value::object({{"performance", performance}}));
            REQUIRE(done.find("warnings"));
            CHECK(done.find("warnings")->at(0).find("code")->asString() ==
                  "launch.commit.stretched");
            CHECK(done.find("stretched")->size() == 1);
        }
    }
    checkHits(p.app->head().items.size() ? p.render(4, {}) : p.render(4, {launch(0, "cl_1")}),
              hits);
}

TEST_CASE("a section with warped audio is captured as it plays") {
    Warped p;
    p.run("track.add", "{}");
    p.item(drums(2, {.02, .53, 1.04, 1.47}));
    auto inverse = drums(2, {.02, .53, 1.04, 1.47});
    for (float& x : inverse) x = -x;
    auto args = j(R"({"track":"tr_2","position":0})");
    args["audio_file"] = p.write("inverse.wav", inverse).string();
    p.runArgs("item.add", args);
    for (const char* take : {"tk_1", "tk_2"})
        p.runArgs("take.hits.set",
                  json::Value::object({{"take", take}, {"positions", j("[0.02,0.53,1.04,1.47]")}}));
    p.run("audio.quantize", R"({"items":["it_1","it_2"],"grid":1})");
    REQUIRE(p.take("tk_1").warpPeers.size() == 2);
    // From inside the items to their end.
    p.run("region.add", R"({"start":1,"end":4})");
    p.run("scene.capture", R"({"region":"rg_1"})");
    REQUIRE(p.app->head().clips.size() == 2);
    CHECK(p.clipAt().length == doctest::Approx(1.5));
    // Loops of the same shape: stretched as one with no peers to name them.
    std::vector<LaunchLogEntry> log;
    for (const char* clip : {"cl_1", "cl_2"}) {
        CHECK(p.app->head().takes.find(*p.clipAt(clip).activeTake)->warpPeers.empty());
        log.push_back(launch(0, clip));
        log.back().track = p.clipAt(clip).track;
    }
    checkHits(p.render(2.9, {log[0]}), {.5, 1, 1.5, 2, 2.5});
    CHECK(p.loudest(log) == 0);
    CHECK(p.loudest({log[0]}) > .1f);
}

TEST_CASE("a warped clip of whole beats has as many at another tempo") {
    Warped p;
    p.clip(drums(1, {.1, .6}));
    p.run("take.stretch.add", R"({"take":"tk_1","source_pos":0.6,"item_pos":0.5})");
    p.run("tempo.set", R"({"points":[{"beat":0,"bpm":100}],"audio":"stretch"})");
    CHECK(p.clipAt().length == doctest::Approx(1.2));
    checkHits(p.render(3, {launch(0, "cl_1")}), {.1, .6, 1.3, 1.8, 2.5});
}

TEST_CASE("clips of a scene that are warped alike are stretched as one, and so are their items") {
    Warped p;
    p.run("track.add", "{}");
    const auto sound = chord(1);
    auto inverse = sound;
    for (float& x : inverse) x = -x;
    p.clip(sound);
    p.clip(inverse, "tr_2", "inverse.wav");
    // A third voice, of something else.
    p.run("track.add", "{}");
    p.clip(drums(1, {.2, .7}), "tr_3", "drums.wav");
    for (const char* take : {"tk_1", "tk_2", "tk_3"})
        p.runArgs("take.stretch.add",
                  json::Value::object({{"take", take}, {"source_pos", .5}, {"item_pos", .6}}));
    p.run("track.set", R"({"track":"tr_3","mute":true})");
    std::vector<LaunchLogEntry> log;
    SUBCASE("launched") {
        for (const char* clip : {"cl_1", "cl_2"}) {
            log.push_back(launch(0, clip));
            log.back().track = p.clipAt(clip).track;
        }
    }
    SUBCASE("laid") {
        p.run("scene.insert", R"({"scene":"sc_1","bar":1,"bars":1})");
        for (const auto& e : p.app->head().items)
            CHECK(p.app->head().takes.find(*e.value->activeTake)->warpPeers.size() == 3);
    }
    SUBCASE("laid, where they stay as they were when one of them goes") {
        p.run("scene.insert", R"({"scene":"sc_1","bar":1,"bars":1})");
        const auto before = p.render(1, {});
        p.run("item.remove", R"({"item":"it_3"})");
        CHECK(p.app->head().takes.find(id("tk_4"))->warpPeers.size() == 2);
        CHECK(p.render(1, {}) == before);
    }
    CHECK(p.loudest(log) == 0);
    p.run("track.set", R"({"track":"tr_2","mute":true})");
    CHECK(p.loudest(log) > .1f);
}

TEST_CASE("clips that were quantized together sound the same when one of them is gone") {
    Warped p;
    p.run("track.add", "{}");
    p.clip(chord(1));
    p.clip(drums(1, {.02, .53}), "tr_2", "drums.wav");
    for (const char* take : {"tk_1", "tk_2"})
        p.runArgs("take.hits.set",
                  json::Value::object({{"take", take}, {"positions", j("[0.02,0.53]")}}));
    const auto heard = [&] { return p.render(2.5, {launch(0, "cl_1")}); };
    const auto same = [](const std::vector<float>& a, const std::vector<float>& b) {
        float most = 0;
        for (std::size_t n = 0; n < a.size(); ++n) most = std::max(most, std::abs(a[n] - b[n]));
        return most < 1e-6f;
    };
    p.run("audio.quantize", R"({"items":["cl_1"],"grid":1})");
    const auto alone = heard();
    REQUIRE(p.app->history().undo());
    p.run("audio.quantize", R"({"items":["cl_1","cl_2"],"grid":1})");
    const auto together = heard();
    REQUIRE_FALSE(same(together, alone));
    SUBCASE("deleted") { p.run("clip.remove", R"({"clip":"cl_2"})"); }
    SUBCASE("or warped otherwise") {
        p.run("take.stretch.add", R"({"take":"tk_2","source_pos":0.7,"item_pos":0.75})");
    }
    SUBCASE("or as long as something else") { p.run("clip.set", R"({"clip":"cl_2","length":2})"); }
    CHECK(same(heard(), together));
    p.run("audio.quantize", R"({"items":["cl_1"],"grid":1})");
    CHECK(same(heard(), alone));
}

TEST_CASE("audio.quantize puts a clip's hits on the grid of the song's first tempo") {
    Warped p;
    p.run("tempo.set", R"({"points":[{"beat":0,"bpm":120},{"beat":4,"bpm":77}]})");
    SUBCASE("of one pass") {
        p.clip(drums(2, {.02, .53, 1.04, 1.47}));
        p.run("take.hits.set", R"({"take":"tk_1","positions":[0.02,0.53,1.04,1.47]})");
        const auto before = model::toJson(p.take("tk_1"));
        p.run("audio.quantize", R"({"items":["cl_1"],"grid":1})");
        CHECK(p.clipAt().length == 2);
        checkHits(p.render(3.9, {launch(0, "cl_1")}), {.5, 1, 1.5, 2, 2.5, 3, 3.5});
        REQUIRE(p.app->history().undo());
        CHECK(model::toJson(p.take("tk_1")) == before);
    }
    SUBCASE("of a loop that is a little too long, which is whole beats then") {
        p.clip(drums(1.03, {.02, .53}));
        double passes = 1;
        SUBCASE("as it comes from its file") {}
        SUBCASE("twice in the clip") {
            passes = 2;
            p.run("clip.set",
                  R"({"clip":"cl_1","loop":{"on":true,"start":0,"length":1.03},"length":2.06})");
        }
        p.run("take.hits.set", R"({"take":"tk_1","positions":[0.02,0.53]})");
        const auto done = p.run("audio.quantize", R"({"items":["cl_1"],"grid":1})");
        CHECK_FALSE(done.find("warnings"));
        CHECK(p.clipAt().length == doctest::Approx(passes));
        CHECK(p.clipAt().loop.length == doctest::Approx(1));
        CHECK(model::clipWindow(p.app->head(), p.clipAt(), p.take("tk_1")).begins);
        checkHits(p.render(3.9, {launch(0, "cl_1")}), {.5, 1, 1.5, 2, 2.5, 3, 3.5});
        p.run("audio.warp.reset", R"({"items":["cl_1"]})");
        CHECK(p.clipAt().length == doctest::Approx(1.03 * passes));
        CHECK(p.take("tk_1").stretchMarkers.empty());
    }
    SUBCASE("of a part that repeats") {
        p.clip(drums(2, {.02, .53, 1.04, 1.47}));
        p.run("clip.set",
              R"({"clip":"cl_1","loop":{"on":true,"start":0.5,"length":0.5},"length":1})");
        p.run("take.hits.set", R"({"take":"tk_1","positions":[0.02,0.53,1.04,1.47]})");
        p.run("audio.quantize", R"({"items":["cl_1"],"grid":1})");
        checkHits(p.render(1.9, {launch(0, "cl_1")}), {.5, 1, 1.5});
    }
    SUBCASE("of a part that begins off the grid") {
        // From its own start, with the hits it plays and no other.
        const auto play = [&](const char* loop, const char* length) {
            p.run("clip.set",
                  R"({"clip":"cl_1","loop":)" + std::string(loop) + R"(,"length":)" + length + "}");
        };
        const auto quantize = [&] {
            return p.run("audio.quantize", R"({"items":["cl_1"],"grid":1})");
        };
        const auto withHits = [&](const std::vector<double>& at, const char* list) {
            p.clip(drums(2, at));
            p.runArgs("take.hits.set",
                      json::Value::object({{"take", "tk_1"}, {"positions", j(list)}}));
        };
        SUBCASE("just before a hit") {
            withHits({.02, .53, 1.04, 1.47}, "[0.02,0.53,1.04,1.47]");
            play(R"({"on":true,"start":0.52,"length":0.5})", "1");
            const auto done = quantize();
            CHECK_FALSE(done.find("warnings"));
            CHECK(done.find("movements")->size() == 1);
            CHECK(p.clipAt().loop.start == .52);
            checkHits(p.render(1.9, {launch(0, "cl_1")}), {.5, 1, 1.5});
        }
        SUBCASE("between two lines of the whole") {
            withHits({.02, .30, .78, 1.47}, "[0.02,0.3,0.78,1.47]");
            play(R"({"on":true,"start":0.25,"length":1})", "2");
            quantize();
            checkHits(p.render(3.9, {launch(0, "cl_1")}), {.5, 1, 1.5, 2, 2.5, 3, 3.5});
        }
        SUBCASE("and what it doesn't play keeps its place") {
            withHits({.02, .53, 1.04, 1.47}, "[0.02,0.53,1.04,1.47]");
            quantize();
            const auto whole = p.take("tk_1").stretchMarkers;
            play(R"({"on":true,"start":0.95,"length":0.5})", "1");
            quantize();
            const auto& part = p.take("tk_1").stretchMarkers;
            CHECK(part[0] == whole[0]);
            CHECK(part[1] == whole[1]);
            CHECK(part[2] == model::StretchMarker{1.04, .95, 0});
            CHECK(part.back() == whole.back());
            play(R"({"on":true,"start":0,"length":1})", "2");
            const auto offset = p.take("tk_1").startOffset;
            quantize();
            CHECK(p.take("tk_1").startOffset == offset);
            CHECK(p.take("tk_1").stretchMarkers.back() == whole.back());
        }
        SUBCASE("in two clips, one of which is warped before it") {
            withHits({.02, .53, 1.04, 1.47}, "[0.02,0.53,1.04,1.47]");
            p.run("take.stretch.add", R"({"take":"tk_1","source_pos":0.5,"item_pos":0.5})");
            p.run("track.add", R"({"name":"Room"})");
            p.run("clip.duplicate", R"({"clip":"cl_1","track":"tr_2"})");
            p.run("take.stretch.add", R"({"take":"tk_1","source_pos":0.1,"item_pos":0.2})");
            for (const char* clip : {"cl_1", "cl_2"})
                p.run("clip.set", R"({"clip":")" + std::string(clip) +
                                      R"(","loop":{"on":true,"start":0.52,"length":0.5},)" +
                                      R"("length":1})");
            const auto together = [&] {
                return model::StretchedTogether(p.app->head()).with(id("tk_1")).size();
            };
            CHECK(together() == 1);
            p.run("audio.quantize", R"({"items":["cl_1","cl_2"],"grid":1})");
            CHECK(together() == 2);
        }
        SUBCASE("and is no whole number of steps") {
            withHits({.02, .53, 1.04, 1.47}, "[0.02,0.53,1.04,1.47]");
            play(R"({"on":true,"start":0.5,"length":0.52})", "2");
            const auto done = quantize();
            REQUIRE(done.find("warnings"));
            CHECK(done.find("warnings")->at(0).find("code")->asString() == "audio.quantize_length");
        }
    }
    SUBCASE("of a part that is as long as somebody made it") {
        p.clip(drums(2, {.02, .53, 1.04, 1.47}));
        p.run("clip.set", R"({"clip":"cl_1","length":1.2})");
        p.run("take.hits.set", R"({"take":"tk_1","positions":[0.02,0.53,1.04,1.47]})");
        const auto done = p.run("audio.quantize", R"({"items":["cl_1"],"grid":1})");
        CHECK(p.clipAt().length == 1.2);
        REQUIRE(done.find("warnings"));
        CHECK(done.find("warnings")->at(0).find("code")->asString() == "audio.quantize_length");
    }
    SUBCASE("what it refuses") {
        p.clip(drums(2, {.02, .53}));
        p.item(drums(2, {.02, .53}));
        p.run("take.hits.set", R"({"take":"tk_1","positions":[0.02,0.53]})");
        CHECK(p.refused("audio.quantize", R"({"items":["cl_1"],"grid":1,"mode":"slice"})") ==
              "audio.slice_clip");
        CHECK(p.refused("audio.quantize", R"({"items":["cl_1","it_1"],"grid":1})") ==
              "audio.alignment");
        CHECK(p.refused("audio.warp.detach", R"({"items":["cl_1"]})") == "item.kind");
        CHECK(p.refused("take.stretch.add", R"({"take":"tk_1","item_pos":2.5})") ==
              "warp.boundary");
    }
}

TEST_CASE("a warped clip of a frozen track is edited and exported") {
    Warped p;
    p.clip(drums(1, {.1, .6}));
    p.item(chord(1));
    p.run("track.freeze", R"({"track":"tr_1"})");
    p.run("take.stretch.add", R"({"take":"tk_1","source_pos":0.6,"item_pos":0.5})");
    CHECK(p.take("tk_1").stretchMarkers.size() == 3);
    const auto path = p.root / "out.wav";
    p.runArgs("item.export", json::Value::object({{"item", "cl_1"}, {"path", path.string()}}));
    const auto file = requireValue(audio::readAudio(path));
    CHECK(file.frames() == 48000);
    checkHits(file.channels[0], {.1, .6});  // the raw audio that the clip covers
}

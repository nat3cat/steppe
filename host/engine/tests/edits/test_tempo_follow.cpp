// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Audio in beats when the tempo changes: with `audio: "stretch"` each beat plays the audio it did.
#include <supple/audio/audio_file.h>
#include <supple/engine/offline.h>
#include <supple/model/audio_warp.h>
#include <supple/model/comp.h>
#include <supple/model/schemas.h>
#include <supple/model/tempo_follow.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string>
#include <vector>

#include "edits/warp_host.h"

using namespace warp_test;
using model::Id;
using model::Kind;

namespace {

constexpr double kHz = 1000;

// A song at 120 BPM with it_2 on tr_1: two seconds of a tone over beats 0 to 4 (tk_2).
struct Song : WarpHost {
    Song() {
        run("item.remove", R"({"item":"it_1"})");
        audio::AudioData tone;
        tone.sampleRate = 48000;
        tone.channels.assign(1, std::vector<float>(96000));
        for (std::size_t n = 0; n < tone.frames(); ++n)
            tone.channels[0][n] =
                float(.25 * std::sin(2 * std::numbers::pi * kHz * double(n) / 48000));
        file = root / "tone.wav";
        REQUIRE(audio::writeWav(file, tone));
        addFile("item.add", R"({"track":"tr_1","position":0})");
    }
    void addFile(const char* command, std::string_view text) {
        auto args = *json::parse(text);
        args["audio_file"] = file.string();
        requireValue(bus->execute({command, args, {cmd::Origin::Type::Test, "tempo", {}}}));
    }
    json::Value tempo(std::string_view points, const char* audio = "stretch") {
        return run("tempo.set",
                   R"({"points":)" + std::string(points) + R"(,"audio":")" + audio + "\"}");
    }
    const model::Item& item(std::uint32_t n = 2) const {
        return *app->head().items.find({Kind::Item, n});
    }
    const model::Take& take(std::uint32_t n = 2) const {
        return *app->head().takes.find({Kind::Take, n});
    }
    double seconds(std::uint32_t n = 2) const {
        const auto span = model::itemSpan(app->head(), item(n));
        return span.endSec - span.startSec;
    }
    // What of its file the item plays at a beat of the song, in seconds.
    double sourceAt(double beat, std::uint32_t n = 2) const {
        const auto& s = app->head();
        return model::audioSourceAt(
            *s.takes.find(*item(n).activeTake),
            s.timeMap->secondsAt(beat) - model::itemSpan(s, item(n)).startSec,
            model::loopSeconds(s, item(n), take(n)));
    }
    std::filesystem::path file;
};

std::string warning(const json::Value& result) {
    const json::Value* warnings = result.find("warnings");
    if (!warnings || warnings->asArray().empty()) return {};
    CHECK(warnings->size() == 1);
    CHECK(warnings->at(0).find("code")->asString() == "tempo.audio");
    return warnings->at(0).find("message")->asString();
}

}  // namespace

TEST_CASE("audio in beats is as long as its item at another tempo, at the same pitch") {
    Song h;
    h.run("item.set", R"({"item":"it_2","fade_in":0.1,"fade_out":0.2})");
    const auto item = model::toJson(h.item()), take = model::toJson(h.take());
    const auto result = h.tempo(R"([{"beat":0,"bpm":100}])");
    CHECK(warning(result).empty());
    CHECK(h.seconds() == doctest::Approx(2.4));
    CHECK(h.take().playrate == doctest::Approx(100.0 / 120));
    CHECK(h.take().stretchMarkers.empty());
    for (double beat : {0., 1., 2.5, 4.}) CHECK(h.sourceAt(beat) == doctest::Approx(beat / 2));
    CHECK(h.item().fadeIn.length == doctest::Approx(.12));
    CHECK(h.item().fadeOut.length == doctest::Approx(.24));

    InstancePool pool([](const model::PluginRef&) -> Result<host::PluginInfo> {
        return Error("test.plugin", "no plugin");
    });
    OfflineSettings settings;
    settings.endSeconds = 3;
    settings.projectDir = h.app->projectDir();
    const auto played = requireValue(renderOffline(h.app->head(), pool, settings));
    const auto& left = played.audio.channels[0];
    int crossings = 0;  // over the second from 0.5 s
    for (std::size_t n = 24000; n < 72000; ++n) crossings += left[n] < 0 && left[n + 1] >= 0;
    CHECK(std::abs(crossings - kHz) < 10);
    // Heard to the item's end, and no longer.
    const auto peak = [&](std::size_t from, std::size_t to) {
        float most = 0;
        for (std::size_t n = from; n < to; ++n) most = std::max(most, std::abs(left[n]));
        return most;
    };
    CHECK(peak(100800, 103200) > .1f);
    CHECK(peak(115300, left.size()) < 1e-6f);

    REQUIRE(h.app->history().undo());
    CHECK(model::toJson(h.item()) == item);
    CHECK(model::toJson(h.take()) == take);
}

TEST_CASE("the pieces of a split item play on without a gap at another tempo") {
    Song h;
    h.run("item.split", R"({"item":"it_2","at":1.3})");
    h.tempo(R"([{"beat":0,"bpm":126}])");
    const auto& right = h.take(3);
    CHECK(std::abs(h.sourceAt(1.3) - right.startOffset) < 1 / 96000.);
    CHECK(h.sourceAt(4, 3) == doctest::Approx(2));
}

TEST_CASE("the pieces of a split item are still one's after the tempo was another") {
    std::string split = R"({"item":"it_2","at":3})";
    std::vector<std::string> tempi = {"100", "97.3", "113.7", "126", "90"};
    SUBCASE("at one speed") {}
    SUBCASE("a sixteenth note long") { split = R"({"item":"it_2","at":0.25})"; }
    SUBCASE("along markers") { split = R"({"item":"it_2","at":1.1})"; }
    std::string curve;
    SUBCASE("under a curve") {
        curve = R"({"take":"tk_2","param":"volume",)"
                R"("points":[{"beat":0,"value":-4},{"beat":4,"value":0}]})";
    }
    for (const std::string& bpm : tempi) {
        CAPTURE(bpm);
        Song h;
        if (!curve.empty()) h.run("env.add", curve);
        if (split.find("1.1") != std::string::npos)
            h.run("take.stretch.add", R"({"take":"tk_2","source_pos":0.55,"item_pos":0.5})");
        const auto whole = model::toJson(h.take());
        h.run("item.split", split);
        const auto together = [&] {
            CHECK(model::sameSpeed(h.take(2), h.take(3)));
            if (curve.empty())
                CHECK(model::joinablePieces(h.app->head(), {Kind::Item, 2}, {Kind::Item, 3}));
            h.run("item.heal", R"({"items":["it_2","it_3"]})");
            CHECK(h.item().length == doctest::Approx(4));
            CHECK(h.sourceAt(4) == doctest::Approx(2));
            for (const auto& e : h.app->head().envelopes) CHECK(e.value->points.size() == 2);
            REQUIRE(h.app->history().undo());
        };
        h.tempo(R"([{"beat":0,"bpm":)" + bpm + "}]");
        together();
        // At its own speed again it plays its own samples.
        h.tempo(R"([{"beat":0,"bpm":120}])");
        CHECK(h.take(2).playrate == 1);
        CHECK(h.take(3).playrate == 1);
        together();
        h.run("item.heal", R"({"items":["it_2","it_3"]})");
        if (h.take().stretchMarkers.empty()) CHECK(bool(model::toJson(h.take()) == whole));
    }
}

TEST_CASE("the slices of an item are still one's after the tempo was another") {
    for (const char* bpm : {"97.3", "60", "131"}) {
        CAPTURE(bpm);
        Song h;
        h.run("take.hits.set", R"({"take":"tk_2","positions":[0.5,1]})");
        h.run("audio.quantize", R"({"items":["it_2"],"grid":0.5,"mode":"slice","crossfade":0.03})");
        REQUIRE(h.app->head().items.size() == 3);
        h.tempo(R"([{"beat":0,"bpm":)" + std::string(bpm) + "}]");
        h.run("item.heal", R"({"items":["it_2","it_3","it_4"]})");
        CHECK(h.item().length == doctest::Approx(4));
        CHECK(h.sourceAt(4) == doctest::Approx(2));
    }
}

TEST_CASE("the pieces of an item are captured as one clip at another tempo") {
    Song h;
    h.run("item.split", R"({"item":"it_2","at":3})");
    h.tempo(R"([{"beat":0,"bpm":97.3}])");
    h.run("region.add", R"({"start":0,"end":4})");
    h.run("scene.capture", R"({"region":"rg_1"})");
    REQUIRE(h.app->head().clips.size() == 1);
    CHECK(model::clipWholeBeats(h.app->head(), *h.app->head().clips.begin()->value) == 4);
}

TEST_CASE("audio that is placed or measured in time is left alone, and a locked item follows") {
    Song h;
    std::string bases[] = {"time", "beats_position"};
    for (const std::string& base : bases) {
        CAPTURE(base);
        h.run("item.set", R"({"item":"it_2","timebase":")" + base + "\"}");
        CHECK(warning(h.tempo(R"([{"beat":0,"bpm":100}])")).empty());
        CHECK(h.take().playrate == 1);
        CHECK(h.seconds() == doctest::Approx(2));
        CHECK(warning(h.tempo(R"([{"beat":0,"bpm":120}])", "keep")).empty());
    }
    h.run("item.set", R"({"item":"it_2","timebase":"beats"})");
    h.run("item.set", R"({"item":"it_2","locked":true})");
    h.tempo(R"([{"beat":0,"bpm":100}])");
    CHECK(h.sourceAt(4) == doctest::Approx(2));
}

TEST_CASE("audio stays on the beats where the tempo changes inside its item, and back") {
    Song h;
    std::string points;
    SUBCASE("at once") { points = R"([{"beat":0,"bpm":120},{"beat":1.5,"bpm":90}])"; }
    SUBCASE("by and by") { points = R"([{"beat":0,"bpm":150,"ramp":true},{"beat":3,"bpm":70}])"; }
    SUBCASE("in one that is played like a tape") {
        points = R"([{"beat":0,"bpm":120},{"beat":1.5,"bpm":90}])";
        h.run("take.set", R"({"take":"tk_2","preserve_pitch":false})");
    }
    SUBCASE("in an item with a marker of its own") {
        points = R"([{"beat":0,"bpm":120},{"beat":1.5,"bpm":90}])";
        h.run("take.stretch.add", R"({"take":"tk_2","source_pos":0.55,"item_pos":0.5})");
    }
    const auto before = h.take();
    std::vector<double> sources;
    for (double beat = 0; beat <= 4; beat += .25) sources.push_back(h.sourceAt(beat));
    CHECK(warning(h.tempo(points)).empty());
    for (std::size_t i = 0; i < sources.size(); ++i)
        CHECK(std::abs(h.sourceAt(double(i) / 4) - sources[i]) < .001);
    CHECK(h.take().stretchMarkers.size() > before.stretchMarkers.size());
    CHECK(h.sourceAt(4) == doctest::Approx(sources.back()));
    // At one tempo again it needs no marker it did not have.
    h.tempo(R"([{"beat":0,"bpm":120}])");
    CHECK(h.take().playrate == doctest::Approx(1));
    REQUIRE(h.take().stretchMarkers.size() == before.stretchMarkers.size());
    for (std::size_t i = 0; i < before.stretchMarkers.size(); ++i)
        CHECK(h.take().stretchMarkers[i].itemPos ==
              doctest::Approx(before.stretchMarkers[i].itemPos));
}

TEST_CASE("audio that cannot bend is stretched evenly, and the answer says so") {
    Song h;
    SUBCASE("a loop") { h.run("item.set", R"({"item":"it_2","loop":true,"length":8})"); }
    SUBCASE("one that is transposed by its speed") {
        h.run("take.set", R"({"take":"tk_2","preserve_pitch":false,"pitch":2})");
    }
    const double end = h.item().length, source = h.sourceAt(end);
    CHECK(warning(h.tempo(R"([{"beat":0,"bpm":120},{"beat":1,"bpm":100}])")).find("it_2") !=
          std::string::npos);
    CHECK(h.sourceAt(end) == doctest::Approx(source));
    CHECK(h.take().stretchMarkers.empty());
}

TEST_CASE("takes that are warped together are stretched together") {
    Song h;
    h.run("take.hits.set", R"({"take":"tk_2","positions":[0.3,0.8]})");
    h.run("track.add");
    h.run("item.paste", R"({"items":[{"item":"it_2","track":"tr_2","position":0}]})");
    h.run("audio.quantize", R"({"items":["it_2","it_3"],"grid":0.25})");
    h.tempo(R"([{"beat":0,"bpm":100},{"beat":2,"bpm":140}])");
    CHECK(h.take(2).warpPeers.size() == 2);
    CHECK(h.take(2).stretchMarkers == h.take(3).stretchMarkers);
    CHECK(h.sourceAt(.5) == doctest::Approx(.3));
    CHECK(h.sourceAt(1.5) == doctest::Approx(.8));
}

TEST_CASE("of takes that are warped together, those placed in time part from those in beats") {
    const char* audio = "stretch";
    std::string base = "time";
    SUBCASE("which are stretched") {}
    SUBCASE("which keep their speed") { audio = "keep"; }
    SUBCASE("which last in seconds") { base = "beats_position"; }
    Song h;
    h.run("take.hits.set", R"({"take":"tk_2","positions":[0.3,0.8]})");
    h.run("track.add");
    h.run("item.paste", R"({"items":[{"item":"it_2","track":"tr_2","position":0},
                                     {"item":"it_2","track":"tr_2","position":0},
                                     {"item":"it_2","track":"tr_2","position":0}]})");
    h.run("audio.quantize", R"({"items":["it_2","it_3","it_4","it_5"],"grid":0.25})");
    h.run("item.set", R"({"item":"it_4","timebase":")" + base + "\"}");
    REQUIRE(h.take(4).warpPeers.size() == 4);
    const auto markers = h.take(4).stretchMarkers;
    // A tempo that moves none of them leaves them as they are.
    h.tempo(R"([{"beat":0,"bpm":120}])", audio);
    REQUIRE(h.take(4).warpPeers.size() == 4);
    const auto result = h.tempo(R"([{"beat":0,"bpm":100}])", audio);
    CHECK(h.take(4).warpPeers.empty());
    CHECK(h.take(4).stretchMarkers == markers);
    const std::vector<model::Id> rest = {{Kind::Take, 2}, {Kind::Take, 3}, {Kind::Take, 5}};
    for (std::uint32_t n : {2, 3, 5}) CHECK(h.take(n).warpPeers == rest);
    const json::Value& said = result.find("warnings")->asArray().back();
    CHECK(said.find("code")->asString() == "tempo.audio");
    CHECK(said.find("message")->asString().starts_with("it_2, it_3, it_4, it_5 are no longer"));
}

TEST_CASE("without the argument audio keeps its speed, and the answer names what no longer fits") {
    Song h;
    h.run("item.add", R"({"track":"tr_1","position":8,"notation":"voice a; 1: C4:w"})");
    const auto points = R"([{"beat":0,"bpm":100}])";
    const auto kept = h.run("tempo.set", R"({"points":[{"beat":0,"bpm":100}]})");
    const std::string said = warning(kept);
    CHECK(said.find("it_2") != std::string::npos);
    CHECK(said.find("it_3") == std::string::npos);
    CHECK(h.take().playrate == 1);
    // The same tempo again changes nothing.
    CHECK(warning(h.tempo(points, "keep")).empty());
    CHECK(warning(h.tempo(points)).empty());
    CHECK(h.take().playrate == 1);
}

TEST_CASE("a playrate that becomes the tempo leaves the audio as fast as it was heard") {
    Song h;
    h.run("transport.playrate.set", R"({"rate":1.25})");
    h.run("transport.playrate.apply-to-tempo", R"({"audio":"stretch"})");
    CHECK(h.app->head().timeMap->bpmAt(0) == 150);
    CHECK(h.take().playrate == doctest::Approx(1.25));
    CHECK(h.sourceAt(4) == doctest::Approx(2));
}

TEST_CASE("an audio clip of whole beats has as many at another tempo") {
    Song h;
    h.run("scene.add");
    h.run("track.add");
    h.addFile("clip.add", R"({"track":"tr_1","scene":"sc_1"})");  // four beats
    h.addFile("clip.add", R"({"track":"tr_2","scene":"sc_1"})");
    h.run("clip.set", R"({"clip":"cl_1","fade_in":0.1})");
    h.run("clip.set", R"({"clip":"cl_2","length":1.7})");  // not a loop in time
    const auto clip = [&](std::uint32_t n) { return *h.app->head().clips.find({Kind::Clip, n}); };
    h.run("env.add", R"({"take":"tk_3","param":"volume",
        "points":[{"seconds":0,"value":0},{"seconds":1,"value":-6}]})");
    CHECK(warning(h.tempo(R"([{"beat":0,"bpm":100}])", "keep")).find("cl_1") != std::string::npos);
    CHECK(clip(1).length == 2);
    REQUIRE(h.app->history().undo());

    CHECK(warning(h.tempo(R"([{"beat":0,"bpm":100}])")).empty());
    CHECK(clip(1).length == doctest::Approx(2.4));
    CHECK(clip(1).fadeIn.length == doctest::Approx(.12));
    CHECK(model::clipWholeBeats(h.app->head(), clip(1)) == 4);
    CHECK(h.take(3).playrate == doctest::Approx(100. / 120));
    for (const auto& e : h.app->head().envelopes)
        if (e.value->target.object == Id{Kind::Take, 3})
            CHECK(e.value->points[1].pos == doctest::Approx(1.2));
    CHECK(clip(2).length == 1.7);
    CHECK(h.take(4).playrate == 1);
    // A tempo later in the song is not the clip's: it has no place there.
    h.tempo(R"([{"beat":0,"bpm":100},{"beat":16,"bpm":140}])");
    CHECK(clip(1).length == doctest::Approx(2.4));
}

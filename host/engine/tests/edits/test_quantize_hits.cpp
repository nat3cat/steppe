// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// audio.quantize puts the hits on the grid that can go there, and says which cannot.
#include <supple/audio/audio_file.h>
#include <supple/engine/offline.h>
#include <supple/model/audio_warp.h>
#include <supple/model/env_shape.h>
#include <supple/model/schemas.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "edits/warp_host.h"

using namespace warp_test;

namespace {

const model::Take& take(const WarpHost& h, std::uint32_t n) {
    return *h.app->head().takes.find({model::Kind::Take, n});
}

// it_2 on a track of its own (tk_2): two seconds from beat 0 with a click at each of `clicks`,
// in seconds, which are its hits. The song is at 120 BPM.
void addClicks(WarpHost& h, const std::vector<double>& clicks) {
    audio::AudioData signal;
    signal.sampleRate = 48000;
    signal.channels.assign(1, std::vector<float>(96000));
    auto hits = json::Value::array();
    for (std::size_t k = 0; k < clicks.size(); ++k) {
        signal.channels[0][std::size_t(std::llround(clicks[k] * 48000))] = .5f + .1f * float(k);
        hits.push_back(clicks[k]);
    }
    const auto path = h.root / "clicks.wav";
    REQUIRE(audio::writeWav(path, signal));
    h.run("track.add");
    const auto call = [&](const char* name, const json::Value& args) {
        REQUIRE(h.bus->execute({name, args, {cmd::Origin::Type::Test, "clicks", {}}}));
    };
    call("item.add",
         json::Value::object({{"track", "tr_2"}, {"position", 0}, {"audio_file", path.string()}}));
    call("take.hits.set", json::Value::object({{"take", "tk_2"}, {"positions", hits}}));
}

// Where tr_2's clicks are heard, in frames.
std::vector<std::size_t> heardClicks(const WarpHost& h) {
    InstancePool pool([](const model::PluginRef&) -> Result<host::PluginInfo> {
        return Error("test.plugin", "no plugin");
    });
    OfflineSettings settings;
    settings.endSeconds = 2;
    settings.projectDir = h.app->projectDir();
    settings.track = model::Id{model::Kind::Track, 2};
    settings.tap = model::Tap::PreFader;
    const auto out = requireValue(renderOffline(h.app->head(), pool, settings));
    std::vector<std::size_t> found;
    for (std::size_t k = 0; k < out.audio.channels[0].size(); ++k)
        if (std::abs(out.audio.channels[0][k]) > .3f) found.push_back(k);
    return found;
}

bool warned(const json::Value& result) {
    const json::Value* warnings = result.find("warnings");
    return warnings && std::ranges::any_of(warnings->asArray(), [](const json::Value& w) {
               return w.find("code")->asString() == "audio.hits_left";
           });
}
std::vector<double> numbers(const json::Value& list) {
    std::vector<double> out;
    for (const json::Value& each : list.asArray()) out.push_back(each.asDouble());
    return out;
}

}  // namespace

TEST_CASE("a hit that belongs on the item's start is put there") {
    WarpHost h;
    addClicks(h, {.008, .52, 1.01});
    SUBCASE("warped") {
        const auto r = h.run("audio.quantize", R"({"items":["it_2"],"grid":0.5})");
        CHECK(r.find("left")->size() == 0);
        CHECK_FALSE(warned(r));
        const auto& t = take(h, 2);
        REQUIRE(t.stretchMarkers.size() == 4);
        CHECK(t.stretchMarkers[0].itemPos == 0);
        CHECK(t.stretchMarkers[0].sourcePos == .008);
        CHECK(t.startOffset == .008);
        CHECK(t.stretchMarkers[1].itemPos == .5);
        CHECK(t.stretchMarkers[1].sourcePos == .52);
        CHECK(t.stretchMarkers[2].itemPos == 1);
        CHECK(t.stretchMarkers[3].itemPos == 2);
        CHECK(t.stretchMarkers[3].sourcePos == 2);
        // The start is on its line now: again changes nothing.
        const auto before = model::toJson(t);
        h.run("audio.quantize", R"({"items":["it_2"],"grid":0.5})");
        CHECK(bool(model::toJson(take(h, 2)) == before));
    }
    SUBCASE("sliced") {
        h.run("env.add", R"({"take":"tk_2","param":"pan","points":[
            {"beat":0,"value":0},{"beat":0.032,"value":32}]})");
        h.run("audio.quantize", R"({"items":["it_2"],"grid":0.5,"mode":"slice"})");
        CHECK(heardClicks(h) == std::vector<std::size_t>{0, 24000, 48000});
        // The curve on the take moved with its audio.
        const auto& s = h.app->head();
        const auto lane = std::ranges::find_if(
            s.envelopes, [](const auto& e) { return e.value->target.object.str() == "tk_2"; });
        REQUIRE(lane != s.envelopes.end());
        CHECK(lane->value->points.front().pos == doctest::Approx(-.016));
        CHECK(model::pointsValueAt(lane->value->points, 0, 0) == doctest::Approx(16));
        CHECK(lane->value->points[1].pos == doctest::Approx(.016));
    }
    SUBCASE("half way") {
        h.run("audio.quantize", R"({"items":["it_2"],"grid":0.5,"strength":0.5})");
        const auto& t = take(h, 2);
        CHECK(t.stretchMarkers[0].sourcePos == 0);
        CHECK(t.stretchMarkers[1].itemPos == doctest::Approx(.004));
    }
}

TEST_CASE("of hits nearest to one line the closest goes there and the others go with it") {
    WarpHost h;
    addClicks(h, {.21, .27, .30, .52});
    std::string mode = "warp";
    SUBCASE("warped") {}
    SUBCASE("sliced") { mode = "slice"; }
    const auto r =
        h.run("audio.quantize", R"({"items":["it_2"],"grid":0.5,"mode":")" + mode + "\"}");
    CHECK(numbers(*r.find("left")) == std::vector<double>{.21, .30});
    CHECK(warned(r));
    CHECK(r.find("movements")->size() == 2);
    if (mode == "warp") {
        const auto& markers = take(h, 2).stretchMarkers;
        REQUIRE(markers.size() == 4);
        CHECK(markers[1].sourcePos == .27);
        CHECK(markers[1].itemPos == .25);
        CHECK(markers[2].sourcePos == .52);
        CHECK(markers[2].itemPos == .5);
    } else {
        // Each click once, in its order, with the ghost note as far from its neighbour as before.
        CHECK(heardClicks(h) == std::vector<std::size_t>{10080, 12000, 13440, 24000});
    }
}

TEST_CASE("a hit whose line is the item's end stays, and so does the end") {
    WarpHost h;
    addClicks(h, {.52, 1.96});
    const auto r = h.run("audio.quantize", R"({"items":["it_2"],"grid":0.5})");
    CHECK(numbers(*r.find("left")) == std::vector<double>{1.96});
    CHECK(warned(r));
    const auto& markers = take(h, 2).stretchMarkers;
    REQUIRE(markers.size() == 3);
    CHECK(markers[2].sourcePos == 2);
    CHECK(markers[2].itemPos == 2);
}

TEST_CASE("a hit is left when the audio before it could not be squeezed that much") {
    WarpHost h;
    // Nearly on one line at this strength: 40 ms would have to pass in 0.2 ms.
    addClicks(h, {.23, .27});
    const auto r = h.run("audio.quantize", R"({"items":["it_2"],"grid":0.5,"strength":0.995})");
    CHECK(numbers(*r.find("left")) == std::vector<double>{.27});
    CHECK(take(h, 2).stretchMarkers.size() == 3);
}

TEST_CASE("two microphones on one drum kit keep one map when a hit goes to the start") {
    WarpHost h;
    addClicks(h, {.008, .27, .30, .52});
    h.run("track.add");
    h.run("item.paste", R"({"items":[{"item":"it_2","track":"tr_3","position":0}]})");
    h.run("audio.quantize", R"({"items":["it_2","it_3"],"grid":0.5})");
    CHECK(take(h, 2).stretchMarkers == take(h, 3).stretchMarkers);
    CHECK(take(h, 2).startOffset == .008);
    CHECK(take(h, 3).startOffset == .008);
    CHECK(take(h, 2).warpPeers.size() == 2);
}

TEST_CASE("a loop with a late downbeat and a flam goes to the grid in every pass") {
    WarpHost h;
    addClicks(h, {.008, .52, .54, 1.99});
    h.run("item.set", R"({"item":"it_2","loop":true,"length":8})");
    const auto r = h.run("audio.quantize", R"({"items":["it_2"],"grid":0.5})");
    // The last hit's line is the first of the next pass, whose downbeat is nearer to it.
    CHECK(numbers(*r.find("left")) == std::vector<double>{.54, 1.99});
    const auto& t = take(h, 2);
    const model::AudioWarpMap map(t, 2);
    for (int pass = 0; pass < 2; ++pass) {
        CHECK(map.sourceAt(2 * pass) == doctest::Approx(2 * pass + .008));
        CHECK(map.sourceAt(2 * pass + .5) == doctest::Approx(2 * pass + .52));
    }
}

TEST_CASE("a hit that is on the item's start already stays there, and no other takes its place") {
    WarpHost h;
    std::string args = R"({"items":["it_2"],"grid":0.5)";
    SUBCASE("quantized before") {
        addClicks(h, {.008, .10, .52});
        CHECK(h.run("audio.quantize", args + "}").find("left")->size() == 1);
        const auto before = model::toJson(take(h, 2));
        const auto again = h.run("audio.quantize", args + "}");
        CHECK(bool(model::toJson(take(h, 2)) == before));
        CHECK(take(h, 2).startOffset == .008);
        CHECK(again.find("left")->size() == 1);
        CHECK(warned(again));
    }
    SUBCASE("trimmed to it, a rounding off") {
        addClicks(h, {.25, .34, .77});
        h.run("item.split", R"({"item":"it_2","at":0.5})");
        h.run("item.set", R"({"item":"it_3","position":0})");
        h.run("item.remove", R"({"item":"it_2"})");
        const auto hits =
            numbers(*h.run("audio.quantize", R"({"items":["it_3"],"grid":0.5})").find("left"));
        REQUIRE(hits.size() == 1);
        CHECK(hits[0] == doctest::Approx(.09));
        CHECK(take(h, 3).startOffset == doctest::Approx(.25).epsilon(1e-9));
    }
    SUBCASE("sliced") {
        addClicks(h, {0, .10, .52});
        const auto r = h.run("audio.quantize", args + R"(,"mode":"slice"})");
        CHECK(numbers(*r.find("left")) == std::vector<double>{.10});
        CHECK(heardClicks(h) == std::vector<std::size_t>{0, 4800, 24000});
    }
    SUBCASE("which is off the grid: it stays, and is named") {
        addClicks(h, {0, .10, .52});
        h.run("item.set", R"({"item":"it_2","position":0.4})");
        for (const char* mode : {"", R"(,"mode":"slice")"}) {
            CAPTURE(mode);
            const auto r = h.run("audio.quantize", args + mode + "}");
            CHECK(r.find("left")->at(0) == json::Value(0.0));
            CHECK(r.find("movements")->size() == 2);
            h.run("history.undo");
        }
    }
    SUBCASE("alone") {
        addClicks(h, {0});
        CHECK(requireError(h.call("audio.quantize", args + "}")).code == "audio.hits_empty");
    }
}

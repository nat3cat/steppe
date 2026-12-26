// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A scene laid on the timeline sounds as its clips do when launched there, for
// clips that no single looping item plays: one item is laid for each pass.
#include "clip_player_support.h"

using namespace clip_player_test;

namespace {

std::size_t laidItems(const Project& p) {
    std::size_t n = 0;
    for (const auto& e : p.app->head().items) n += e.value->track == id("tr_1") ? 1 : 0;
    return n;
}

// tr_1 with cl_1 launched at 0, then with its scene inserted there.
void checkLaidAsLaunched(Project& p, int bars, std::size_t items, double tolerance = 0) {
    const double seconds = 2.0 * bars;
    const auto launched = p.render(seconds, {launch(0, "cl_1")});
    const std::string before = p.run("session.describe", "{}")["text"].asString();
    auto args = j(R"({"scene": "sc_1", "bar": 1})");
    args["bars"] = bars;
    const json::Value laid = p.runArgs("scene.insert", args);
    CHECK(laid.find("items")->size() == items);
    CHECK(laidItems(p) == items);
    const auto arranged = p.render(seconds, {});
    REQUIRE(launched.size() == arranged.size());
    CHECK(std::any_of(launched.begin(), launched.end(), [](float x) { return x != 0; }));
    // A launch fades in from the arrangement; a curve on a take is rounded in
    // the units of what it is on.
    double most = 0;
    for (std::size_t k = kFade; k < launched.size(); ++k)
        most = std::max(most, std::abs(double(launched[k]) - double(arranged[k])));
    CHECK(most <= tolerance);
    p.run("history.undo", "{}");
    CHECK(p.run("session.describe", "{}")["text"].asString() == before);
}

}  // namespace

TEST_CASE("a clip trimmed out of a longer recording is laid pass after pass") {
    Project p;
    auto args = j(R"({"track": "tr_1", "scene": "sc_1"})");
    args["audio_file"] = p.ramp("long.wav", 480000).string();
    p.runArgs("clip.add", args);
    p.run("clip.set", R"({"clip": "cl_1", "length": 1.6})");
    SUBCASE("from the recording's start") {}
    SUBCASE("from its middle") { p.run("take.set", R"({"take": "tk_1", "start_offset": 3.25})"); }
    checkLaidAsLaunched(p, 3, 4);  // 1.6 s three times, and 1.2 s of the fourth
}

TEST_CASE("a trimmed MIDI clip is laid pass after pass, with its take's FX and envelopes") {
    Project p;
    p.run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.sine"})");
    p.run("clip.add", R"({"track": "tr_1", "scene": "sc_1",
        "notation": "voice bass; 1: C3:q E3:q G3:q C4:q | A3:h F3:h"})");
    SUBCASE("a bar longer than its content") {
        p.run("clip.set", R"({"clip": "cl_1", "length": 12})");
        checkLaidAsLaunched(p, 8, 3);
    }
    SUBCASE("its second bar alone") {
        p.run("take.set", R"({"take": "tk_1", "start_offset": 4})");
        p.run("clip.set", R"({"clip": "cl_1", "length": 4})");
        checkLaidAsLaunched(p, 3, 3);
    }
    SUBCASE("as long as its content, begun a bar in: a bar of silence in each pass") {
        p.run("take.set", R"({"take": "tk_1", "start_offset": 4})");
        checkLaidAsLaunched(p, 4, 2);
    }
    SUBCASE("three beats of it, with a curve on the take's level") {
        p.run("clip.set", R"({"clip": "cl_1", "length": 3})");
        p.run("fx.add", R"({"take": "tk_1", "plugin": "com.suppleaudio.test.sine"})");
        p.run("env.add", R"({"take": "tk_1", "param": "volume",
            "points": [{"beat": 0, "value": 0}, {"beat": 3, "value": -12}]})");
        checkLaidAsLaunched(p, 3, 4, 1e-7);
    }
}

TEST_CASE("a trimmed clip that follows the chords is laid pass after pass as it sounds") {
    Project p;
    p.run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.sine"})");
    p.run("clip.add", R"({"track": "tr_1", "scene": "sc_1",
        "notation": "voice bass; 1: C3:q E3:q G3:q C4:q",
        "context": "1: key C major {C}:w"})");
    p.run("clip.set", R"({"clip": "cl_1", "length": 3, "follow": "chords"})");
    p.run("key.set", R"({"at": 0, "tonic": "C", "scale": "major"})");
    p.run("chord.set", R"({"at": 0, "symbol": "C"})");
    p.run("chord.set", R"({"at": 5, "symbol": "Fm"})");
    checkLaidAsLaunched(p, 3, 4);
}

TEST_CASE("arrangement.build lays a trimmed clip in each of its sections") {
    Project p;
    p.run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.sine"})");
    p.run("clip.add", R"({"track": "tr_1", "scene": "sc_1",
        "notation": "voice bass; 1: C3:q E3:q G3:q C4:q"})");
    p.run("clip.set", R"({"clip": "cl_1", "length": 3})");
    const auto launched = p.render(6, {launch(0, "cl_1")});
    p.run("arrangement.build",
          R"({"sequence": [{"scene": "sc_1", "bars": 3}, {"scene": "sc_1", "bars": 1}]})");
    CHECK(laidItems(p) == 4 + 2);
    CHECK((p.render(6, {}) == launched));
    p.run("history.undo", "{}");
    CHECK(laidItems(p) == 0);
}

TEST_CASE("the passes of a clip that plays as written warn once that its key is another") {
    Project p;
    p.run("clip.add", R"({"track": "tr_1", "scene": "sc_1",
        "notation": "voice bass; 1: D3:q F3:q A3:q D4:q", "context": "1: key D minor ~:w"})");
    p.run("clip.set", R"({"clip": "cl_1", "length": 3})");
    p.run("key.set", R"({"at": 0, "tonic": "C", "scale": "minor"})");
    const json::Value laid = p.run("scene.insert", R"({"scene": "sc_1", "bar": 1, "bars": 3})");
    CHECK(laid.find("items")->size() == 4);
    REQUIRE(laid.find("warnings"));
    CHECK(laid.find("warnings")->size() == 1);
    CHECK(laid.find("warnings")->at(0).find("code")->asString() == "context.mismatch");
}

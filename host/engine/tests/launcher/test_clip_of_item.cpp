// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A clip made of an item plays what the item plays, wherever the item was cut.
#include "clip_player_support.h"

using namespace clip_player_test;

namespace {

// tr_1 with its one item, which is at 0, and then with a clip made of it launched there.
void checkClipPlaysAsItem(Project& p, const std::string& item, double seconds) {
    const auto arranged = p.render(seconds, {});
    auto args = j(R"({"track": "tr_1", "scene": "sc_1"})");
    args["item"] = item;
    p.runArgs("clip.add", args);
    const auto launched = p.render(seconds, {launch(0, "cl_1")});
    CHECK(std::any_of(arranged.begin(), arranged.end(), [](float x) { return x != 0; }));
    // A launch fades audio in from the arrangement.
    CHECK(differences({launched.begin() + kFade, launched.end()}, 0,
                      {arranged.begin() + kFade, arranged.end()},
                      arranged.size() - kFade) == "no frame differs");
}

}  // namespace

TEST_CASE("a clip of a cut MIDI item strikes the note that is held where it was cut") {
    Project p;
    p.run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.sine"})");
    p.run("item.add", R"({"track": "tr_1", "position": 0,
        "notation": "voice pad; 1: C3:h E3:h | G3:w"})");
    SUBCASE("in its first note") {
        p.run("take.set", R"({"take": "tk_1", "start_offset": 1})");
        p.run("item.set", R"({"item": "it_1", "length": 7})");
        checkClipPlaysAsItem(p, "it_1", 3.5);
    }
    SUBCASE("in its last") {
        p.run("take.set", R"({"take": "tk_1", "start_offset": 5})");
        p.run("item.set", R"({"item": "it_1", "length": 3})");
        checkClipPlaysAsItem(p, "it_1", 1.5);
    }
}

TEST_CASE("a clip of an item that loops from inside its content goes round as the item does") {
    Project p;
    SUBCASE("MIDI") {
        p.run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.sine"})");
        p.run("item.add", R"({"track": "tr_1", "position": 0,
            "notation": "voice bass; 1: C3:q E3:q G3:q C4:q"})");
        double offset = 0;
        SUBCASE("on a note") { offset = 3; }
        SUBCASE("in a note") { offset = 2.5; }
        SUBCASE("a pass later") { offset = 7; }
        SUBCASE("before its start") { offset = -1; }
        p.runArgs("take.set", json::Value::object({{"take", "tk_1"}, {"start_offset", offset}}));
        p.run("item.set", R"({"item": "it_1", "loop": true, "length": 10})");
        checkClipPlaysAsItem(p, "it_1", 5);
    }
    SUBCASE("audio") {
        auto args = j(R"({"track": "tr_1", "position": 0})");
        args["audio_file"] = p.ramp("loop.wav", 48000).string();
        p.runArgs("item.add", args);
        double offset = 0;
        SUBCASE("from inside it") { offset = .3; }
        SUBCASE("before its start") { offset = -.3; }
        p.runArgs("take.set", json::Value::object({{"take", "tk_1"}, {"start_offset", offset}}));
        p.run("item.set", R"({"item": "it_1", "loop": true, "length": 7})");
        checkClipPlaysAsItem(p, "it_1", 3.5);
    }
}

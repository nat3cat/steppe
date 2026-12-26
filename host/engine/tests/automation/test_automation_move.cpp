// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Automation that goes along with items: env.move, env.copy and env.paste, and the lanes on a
// take's own plug-ins, which its item carries.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "app_rig.h"
#include "supple/model/env_curve.h"

using namespace app_test;

namespace {
// A synth's item in bar 2 with a ride on the fader, a sweep on a plug-in and a throw on a send, and
// a second channel.
struct Song : AppRig {
    std::string item;

    Song() {
        setupFixture(*app, d, "song_with_fx");
        run("item.remove", R"({"item":"it_1"})");
        run("track.add", R"({"type":"buss"})");
        run("track.add");
        item =
            run("item.add",
                R"({"track":"tr_1","position":4,"notation":"voice bass; 1: C3:q E3:q G3:q C4:q"})")
                ["item"]
                    .asString();
        run("route.add", R"({"from":"tr_1","to":"tr_2","volume_db":-60})");
        run("env.add",
            R"({"track":"tr_1","param":"volume","points":[{"beat":2,"value":0},{"beat":6,"value":-20},{"beat":10,"value":-3}]})");
        run("env.add",
            R"({"fx":"fx_2","param":"gain","points":[{"beat":0,"value":-12},{"beat":7,"value":0},{"beat":12,"value":-12}]})");
        run("env.add",
            R"({"route":"sd_1","param":"volume","points":[{"beat":4,"value":-60},{"beat":5,"value":0,"shape":"square"},{"beat":6,"value":-60}]})");
    }
    std::vector<float> render(double seconds) {
        OfflineSettings settings;
        settings.endSeconds = seconds;
        return requireValue(app->renderSession(app->head(), settings)).audio.channels[0];
    }
    double value(const char* env, double beat) {
        const auto& head = app->head();
        const auto& e = *head.envelopes.find(*model::Id::parse(env));
        return model::EnvCurve(e.points, *head.timeMap, e.timebase).at(beat, 99);
    }
    const model::Envelope* laneOf(model::EnvTarget target) {
        for (const auto& e : app->head().envelopes)
            if (e.value->target == target) return &*e.value;
        return nullptr;
    }
};
const model::Id kFirst{model::Kind::Track, 1}, kThird{model::Kind::Track, 3};
}  // namespace

TEST_CASE_FIXTURE(Song, "an item moved with its automation sounds as it did, four bars later") {
    const auto before = render(4);
    const auto version = app->head().version;
    run("batch",
        R"({"steps":[{"command":"item.move","args":{"item":")" + item +
            R"(","position":20}},{"command":"env.move","args":{"stretches":[{"track":"tr_1","from":4,"to":8,"at":20}]}}]})");
    CHECK(app->head().version == version + 1);
    const auto after = render(12);
    double worst = 0, loudest = 0;
    // From behind the step into the stretch, which glides.
    for (std::size_t at = 98400; at < 189600; ++at) {
        const auto was = static_cast<double>(before[at]);
        const auto is = static_cast<double>(after[at + 8 * 48000]);
        worst = std::max(worst, std::abs(was - is));
        loudest = std::max(loudest, std::abs(was));
    }
    CHECK(loudest > 0.02);
    CHECK(worst < 1e-4);
    run("history.undo");
    CHECK(render(4) == before);
}

TEST_CASE_FIXTURE(Song, "env.move takes every lane of the track, once, and says what cannot go") {
    // Two items that overlap: what lies under both moves once.
    auto reply = run(
        "env.move",
        R"({"stretches":[{"track":"tr_1","from":4,"to":7,"at":24},{"track":"tr_1","from":5,"to":8,"at":25}]})");
    CHECK(reply["lanes"].asInt() == 3);
    CHECK_FALSE(reply.find("warnings"));
    CHECK(value("en_1", 24) == doctest::Approx(-10));
    CHECK(value("en_1", 26) == doctest::Approx(-20));
    CHECK(value("en_1", 27.999) == doctest::Approx(-11.5).epsilon(0.001));
    CHECK(value("en_1", 28) == doctest::Approx(-3));     // as it was from there on
    CHECK(value("en_1", 6) == doctest::Approx(-10.75));  // straight from edge to edge
    CHECK(value("en_3", 25.5) == doctest::Approx(0));
    CHECK(value("en_3", 5.5) == doctest::Approx(-60));
    // On another channel the fader's lane goes; a plug-in's and a send's have no place there.
    reply = run("env.move",
                R"({"stretches":[{"track":"tr_1","from":24,"to":28,"at":4,"to_track":"tr_3"}]})");
    CHECK(reply["lanes"].asInt() == 1);
    const auto& warning = reply["warnings"].asArray()[0];
    CHECK(warning.find("code")->asString() == "automation.not_moved");
    CHECK(warning.find("message")->asString().starts_with("2 lanes"));
    CHECK(warning.find("message")->asString().find("(tr_1)") != std::string::npos);
    REQUIRE(laneOf({kThird, "volume"}));
    CHECK(value("en_1", 26) == doctest::Approx(-3));   // as around it
    CHECK(value("en_3", 25.5) == doctest::Approx(0));  // where it was
    CHECK(run("env.list")["envelopes"].asArray().size() == 4);
    // Without a place to go it is taken away; as a copy it stays too.
    run("env.move", R"({"stretches":[{"track":"tr_1","from":24,"to":28}]})");
    CHECK(value("en_3", 25.5) == doctest::Approx(-60));
    run("env.move", R"({"stretches":[{"track":"tr_3","from":4,"to":8,"at":40}],"copy":true})");
    const auto& points = laneOf({kThird, "volume"})->points;
    CHECK(std::ranges::count(points, -20.0, &model::EnvPoint::value) == 2);
}

TEST_CASE_FIXTURE(Song, "stretches that keep their seconds go their own ways over a tempo change") {
    run("tempo.set", R"({"points":[{"beat":0,"bpm":120},{"beat":16,"bpm":60}]})");
    // Two items in seconds, moved by 16 beats each: 2 s long, they take half the beats there.
    run("env.move",
        R"({"stretches":[{"track":"tr_1","from":2,"to":6,"at":18,"keeps":"time"},{"track":"tr_1","from":6,"to":10,"at":22,"keeps":"time"}]})");
    CHECK(value("en_1", 18) == doctest::Approx(0));
    CHECK(value("en_1", 19.99) == doctest::Approx(-19.9));
    CHECK(value("en_1", 21) == doctest::Approx(-3));  // between them, as it was
    CHECK(value("en_1", 22) == doctest::Approx(-20));
    CHECK(value("en_1", 23) == doctest::Approx(-11.5));
    CHECK(value("en_1", 24.1) == doctest::Approx(-3));
}

TEST_CASE_FIXTURE(Song,
                  "a stretch that does not fit, or a frozen track, is refused with its path") {
    CHECK(refusal("env.move", R"({"stretches":[{"track":"tr_1","from":4,"to":4,"at":8}]})").path ==
          "/args/stretches/0/to");
    CHECK(
        refusal("env.move", R"({"stretches":[{"track":"tr_1","from":4,"to":8,"to_track":"tr_3"}]})")
            .path == "/args/stretches/0/at");
    CHECK(refusal("env.paste",
                  R"({"pieces":[{"track":"tr_1","param":"volume","length":2,"points":[]}]})")
              .path == "/args/pieces/0/at");
    CHECK(
        refusal(
            "env.paste",
            R"({"pieces":[{"fx":"fx_2","param":"gain","at":0,"length":2,"points":[{"pos":3,"value":0}]}]})")
            .path == "/args/pieces/0/points/0/pos");
    run("track.freeze", R"({"track":"tr_1"})");
    CHECK(refusal("env.move", R"({"stretches":[{"track":"tr_1","from":4,"to":8,"at":12}]})").code ==
          "track.frozen");
    CHECK(
        refusal(
            "env.paste",
            R"({"pieces":[{"fx":"fx_2","param":"gain","at":0,"length":2,"points":[{"pos":0,"value":0}]}]})")
            .code == "track.frozen");
}

TEST_CASE_FIXTURE(Song, "a send into a frozen track stays when the item it plays under moves") {
    run("fx.add", R"({"track":"tr_3","plugin":"com.suppleaudio.test.keymix"})");
    run("route.add", R"({"from":"tr_1","fx":"fx_3"})");
    run("env.add",
        R"({"route":"sd_2","param":"volume","points":[{"beat":4,"value":-60},{"beat":5,"value":0}]})");
    run("track.freeze", R"({"track":"tr_3"})");
    const auto sidechain = laneOf({*model::Id::parse("sd_2"), "volume"})->points;
    const auto reply = run(
        "batch",
        R"({"steps":[{"command":"item.move","args":{"item":")" + item +
            R"(","position":20}},{"command":"env.move","args":{"stretches":[{"track":"tr_1","from":4,"to":8,"at":20}]}}]})");
    CHECK(json::writeCompact(reply).find("1 lane of sends from Bass (tr_1) stayed: ch_1 (tr_3)") !=
          std::string::npos);
    CHECK(value("en_1", 22) == doctest::Approx(-20));
    CHECK(value("en_3", 21.5) == doctest::Approx(0));  // the send into a buss
    CHECK(laneOf({*model::Id::parse("sd_2"), "volume"})->points == sidechain);
}

TEST_CASE_FIXTURE(Song,
                  "copied automation is pasted as it was copied, and on a branch that merges") {
    auto pieces =
        run("env.copy", R"({"stretches":[{"track":"tr_1","from":4,"to":8}]})")["stretches"]
            .asArray()[0]["pieces"];
    REQUIRE(pieces.asArray().size() == 3);
    run("env.move", R"({"stretches":[{"track":"tr_1","from":4,"to":8}]})");  // a cut
    run("branch.create", R"({"name":"later"})");
    run("branch.switch", R"({"name":"later"})");
    for (auto& piece : pieces.asArray()) piece["at"] = 16.0;
    run("env.paste", json::Value::object({{"pieces", pieces}}));
    const auto ride = laneOf({kFirst, "volume"})->points;
    CHECK(value("en_1", 18) == doctest::Approx(-20));
    CHECK(value("en_2", 19) == doctest::Approx(0));
    CHECK(value("en_3", 17.5) == doctest::Approx(0));
    run("branch.switch", R"({"name":"main"})");
    CHECK(value("en_1", 18) == doctest::Approx(-3));
    run("branch.merge", R"({"from":"later"})");
    CHECK(laneOf({kFirst, "volume"})->points == ride);
}

TEST_CASE_FIXTURE(Song, "what is pasted on a control without a lane leaves it as it is around") {
    run("rack.add", R"({"track":"tr_1"})");
    run("module.add", R"({"rack":"rk_1","type":"affine"})");
    run("module.set", R"({"module":"mo_2","params":{"bias_a":0.25}})");
    run("fx.param.set", R"({"fx":"fx_2","values":{"gain":-7}})");
    run("env.remove", R"({"env":"en_2"})");
    run("env.paste",
        R"({"pieces":[{"fx":"fx_2","param":"gain","at":16,"length":4,"points":[{"pos":0,"value":-40},{"pos":4,"value":-20}]},)"
        R"({"module":"mo_2","param":"bias_a","at":16,"length":4,"points":[{"pos":0,"value":-1},{"pos":4,"value":-1}]}]})");
    for (const auto& [env, before, inside] :
         {std::tuple{"en_4", -7.0, -30.0}, {"en_5", 0.25, -1.0}}) {
        CAPTURE(env);
        CHECK(value(env, 0) == doctest::Approx(before));
        CHECK(value(env, 15.9) == doctest::Approx(before));
        CHECK(value(env, 18) == doctest::Approx(inside));
        CHECK(value(env, 20.1) == doctest::Approx(before));
    }
}

TEST_CASE_FIXTURE(Song, "a plug-in's list is pasted as it was copied") {
    run("env.add",
        R"({"fx":"fx_2","param":"latency","points":[{"beat":0,"value":"none","shape":"square"},{"beat":5,"value":"short","shape":"square"},{"beat":7,"value":"none"}]})");
    auto pieces =
        run("env.copy", R"({"stretches":[{"track":"tr_1","from":4,"to":8}]})")["stretches"]
            .asArray()[0]["pieces"];
    for (auto& piece : pieces.asArray()) piece["at"] = 16.0;
    run("env.paste", json::Value::object({{"pieces", pieces}}));
    CHECK(value("en_4", 16.5) == 0);
    CHECK(value("en_4", 17.5) == 1);
    CHECK(value("en_4", 19.5) == 0);
    CHECK(value("en_4", 5.5) == 1);
}

TEST_CASE_FIXTURE(Song, "a take's plug-ins keep their automation under the item that is moved") {
    const auto take = app->head().items.find(*model::Id::parse(item))->takes.front().str();
    const auto fx =
        run("fx.add", R"({"take":")" + take + R"(","plugin":"com.suppleaudio.test.gain"})")["fx"]
            .asString();
    const auto env =
        run("env.add",
            R"({"fx":")" + fx +
                R"(","param":"gain","points":[{"beat":4,"value":-6},{"beat":8,"value":0}]})")["env"]
            .asString();
    const auto places = [&](const model::Envelope& e) {
        std::vector<double> out;
        for (const auto& p : e.points) out.push_back(p.pos);
        return out;
    };
    const auto lane = [&] { return *app->head().envelopes.find(*model::Id::parse(env)); };
    run("item.move", R"({"item":")" + item + R"(","position":12})");
    CHECK(places(lane()) == std::vector<double>{12, 16});
    run("item.set", R"({"item":")" + item + R"(","position":8})");
    CHECK(places(lane()) == std::vector<double>{8, 12});
    run("item.set", R"({"item":")" + item + R"(","position":9,"length":3})");  // a trim
    CHECK(places(lane()) == std::vector<double>{8, 12});
    run("item.duplicate", R"({"item":")" + item + R"(","to":20})");
    CHECK(places(*std::prev(app->head().envelopes.end())->value) == std::vector<double>{19, 23});
    run("item.paste", R"({"items":[{"item":")" + item + R"(","track":"tr_3","position":30}]})");
    CHECK(places(*std::prev(app->head().envelopes.end())->value) == std::vector<double>{29, 33});
    CHECK(places(lane()) == std::vector<double>{8, 12});
}

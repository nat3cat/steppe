// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A lane of one point is a level that nobody has drawn on: its control moves it. Where a curve is
// drawn, setting the control says that the curve plays.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <string>
#include <vector>

#include "app_rig.h"

using namespace app_test;

namespace {
struct Levels : AppRig {
    DummyBackend backend{{.mode = DummyBackend::Mode::Manual}};
    ~Levels() { app->stopEngine(); }
    void play() {
        REQUIRE(app->startEngine(backend, {.sampleRate = 48000, .blockSize = 480},
                                 {.anticipative = false}));
        run("transport.play");
        backend.run(4);
    }
    const std::vector<model::EnvPoint>& points(std::uint32_t env = 1) {
        return app->head().envelopes.find({model::Kind::Envelope, env})->points;
    }
    // The envelopes a command said play in place of the value.
    std::vector<std::string> overriding(const char* command, const char* args) {
        std::vector<std::string> out;
        const auto reply = run(command, args);
        if (const auto* warnings = reply.find("warnings"))
            for (const auto& w : warnings->asArray())
                if (w.find("code")->asString() == "automation.overrides")
                    out.push_back(w.find("path")->asString());
        return out;
    }
};
}  // namespace

TEST_CASE_FIXTURE(Levels,
                  "a lane with one point moves with its control and can be undone with it") {
    run("track.add");
    run("track.add", R"({"type":"buss"})");
    run("route.add", R"({"from":"tr_1","to":"tr_2","volume_db":-6,"pan":10})");
    run("group.add", R"({"name":"Band","members":["tr_1"]})");
    run("vca.add", R"({"group":"gr_1"})");
    struct Control {
        const char *lane, *command, *args;
        double value;
    };
    const Control controls[] = {
        {R"({"track":"tr_1","param":"volume","points":[{"beat":2,"value":-6}]})", "track.set",
         R"({"track":"tr_1","volume_db":-12})", -12},
        {R"({"track":"tr_1","param":"pan","points":[{"beat":0,"value":0}]})", "track.set",
         R"({"track":"tr_1","pan":-40})", -40},
        {R"({"track":"tr_1","param":"mute","points":[{"beat":0,"value":0}]})", "track.set",
         R"({"track":"tr_1","mute":true})", 1},
        {R"({"route":"sd_1","param":"volume","points":[{"beat":0,"value":-6}]})", "route.set",
         R"({"route":"sd_1","volume_db":-3})", -3},
        {R"({"route":"sd_1","param":"pan","points":[{"beat":0,"value":10}]})", "route.set",
         R"({"route":"sd_1","pan":25})", 25},
        {R"({"group":"gr_1","param":"volume","points":[{"beat":0,"value":0}]})", "vca.set",
         R"({"group":"gr_1","volume_db":-2})", -2},
        {R"({"track":"tr_0","param":"playrate","points":[{"beat":0,"value":1}]})",
         "transport.playrate.set", R"({"rate":1.5})", 1.5},
    };
    std::uint32_t env = 0;
    for (const Control& c : controls) {
        CAPTURE(c.lane);
        run("env.add", c.lane);
        const auto before = points(++env);
        REQUIRE(before.size() == 1);
        CHECK(overriding(c.command, c.args).empty());
        REQUIRE(points(env).size() == 1);
        CHECK(points(env)[0].value == c.value);
        CHECK(points(env)[0].pos == before[0].pos);
        run("history.undo");
        CHECK(points(env) == before);
    }
}

TEST_CASE_FIXTURE(Levels, "a fader over a lane with one point compiles nothing") {
    run("track.add");
    run("env.add", R"({"track":"tr_1","param":"volume","points":[{"beat":0,"value":-6}]})");
    play();
    const auto generation = app->engine()->planGeneration();
    const auto edits = app->engine()->mixEdits();
    for (const char* args :
         {R"({"track":"tr_1","volume_db":-3})", R"({"track":"tr_1","volume_db":-9})",
          R"({"track":"tr_1","volume_db":-12})"})
        run("track.set", args, cmd::Origin::gui("gui", "mixer:tr_1:1"));
    CHECK(points().size() == 1);
    CHECK(points()[0].value == -12);
    CHECK(app->engine()->planGeneration() == generation);
    CHECK(app->engine()->mixEdits() == edits + 3);
    // The point alone is a change of the curve.
    run("env.points.set", R"({"env":"en_1","points":[{"beat":0,"value":-20}]})");
    CHECK(app->engine()->planGeneration() == generation + 1);
}

TEST_CASE_FIXTURE(Levels, "a level lane moves in its writing modes too while nothing plays") {
    run("track.add");
    run("env.add", R"({"track":"tr_1","param":"volume","points":[{"beat":0,"value":-6}]})");
    for (const char* mode : {"touch", "latch", "write"}) {
        CAPTURE(mode);
        run("env.set", std::string(R"({"env":"en_1","mode":")") + mode + "\"}");
        run("track.set", R"({"track":"tr_1","volume_db":-12})");
        CHECK(points().size() == 1);
        CHECK(points()[0].value == -12);
        run("history.undo");
    }
}

TEST_CASE_FIXTURE(Levels, "a drawn curve stays, and setting its control says that it plays") {
    run("track.add");
    run("env.add",
        R"({"track":"tr_1","param":"volume","points":[{"beat":0,"value":-6},{"beat":4,"value":0}]})");
    const auto before = points();
    const char* const set = R"({"track":"tr_1","volume_db":-12})";
    CHECK(overriding("track.set", set) == std::vector<std::string>{"/envelopes/en_1"});
    CHECK(points() == before);
    CHECK(overriding("track.set", R"({"track":"tr_1","pan":10})").empty());
    // One point with an automation item is a curve too.
    run("env.points.set", R"({"env":"en_1","points":[{"beat":0,"value":-6}]})");
    CHECK(overriding("track.set", set).empty());
    run("autoitem.add",
        R"({"env":"en_1","position":4,"length":4,"points":[{"beat":0,"value":-6},{"beat":4,"value":-20}]})");
    CHECK(overriding("track.set", set) == std::vector<std::string>{"/envelopes/en_1"});
    // Turned off, it plays nothing and keeps its points.
    run("env.set", R"({"env":"en_1","active":false})");
    CHECK(overriding("track.set", R"({"track":"tr_1","volume_db":-20})").empty());
    CHECK(points()[0].value == -12);
}

TEST_CASE_FIXTURE(Levels, "a grouped fader moves the level lanes of all its tracks") {
    run("track.add");
    run("track.add");
    run("group.add", R"({"name":"Drums","members":["tr_1","tr_2"]})");
    run("track.set", R"({"track":"tr_2","volume_db":-10,"bypass_groups":true})");
    run("env.add", R"({"track":"tr_2","param":"volume","points":[{"beat":0,"value":-10}]})");
    run("track.set", R"({"track":"tr_1","volume_db":-3})");
    CHECK(points()[0].value == doctest::Approx(-13));
}

TEST_CASE_FIXTURE(Levels, "a plug-in's parameter moves its level lane in the parameter's unit") {
    setupFixture(*app, d, "song_with_fx");
    run("env.add", R"({"fx":"fx_2","param":"gain","points":[{"beat":0,"value":"-6 dB"}]})");
    run("fx.param.set", R"({"fx":"fx_2","values":{"gain":"-3 dB"}})");
    REQUIRE(points().size() == 1);
    CHECK(points()[0].value == doctest::Approx(-3));
    run("fx.patch.merge", R"({"fx":"fx_2","patch":{"params":{"gain":-9}}})");
    CHECK(points()[0].value == doctest::Approx(-9));
    run("env.points.set",
        R"({"env":"en_1","points":[{"beat":0,"value":-6},{"beat":4,"value":0}]})");
    CHECK(overriding("fx.param.set", R"({"fx":"fx_2","values":{"gain":-3}})") ==
          std::vector<std::string>{"/envelopes/en_1"});
}

TEST_CASE_FIXTURE(Levels, "a patch or a preset moves the level lanes and says what a curve hides") {
    setupFixture(*app, d, "song_with_fx");
    run("fx.param.set", R"({"fx":"fx_2","values":{"gain":-9}})");
    run("fx.preset.save", R"({"fx":"fx_2","name":"Low"})");
    run("fx.param.set", R"({"fx":"fx_2","values":{"gain":-2}})");
    run("env.add", R"({"fx":"fx_2","param":"gain","points":[{"beat":0,"value":-6}]})");
    struct Load {
        const char *command, *args;
        double gain;
    };
    const Load loads[] = {
        {"fx.patch.set",
         R"({"fx":"fx_2","patch":{"schema":"supple.test-gain-patch/1.0","params":{"gain":-4}}})",
         -4},
        {"fx.preset.load", R"({"fx":"fx_2","name":"Low"})", -9},
        // The setting was that already, and the lane was not.
        {"fx.patch.set",
         R"({"fx":"fx_2","patch":{"schema":"supple.test-gain-patch/1.0","params":{"gain":-2}}})",
         -2},
    };
    for (const Load& load : loads) {
        CAPTURE(load.gain);
        CHECK(overriding(load.command, load.args).empty());
        REQUIRE(points().size() == 1);
        CHECK(points()[0].value == doctest::Approx(load.gain));
        run("history.undo");
        CHECK(points()[0].value == -6);
    }
    run("env.points.set",
        R"({"env":"en_1","points":[{"beat":0,"value":-6},{"beat":4,"value":0}]})");
    const auto drawn = points();
    CHECK(overriding(loads[0].command, loads[0].args) ==
          std::vector<std::string>{"/envelopes/en_1"});
    CHECK(overriding(loads[1].command, loads[1].args) ==
          std::vector<std::string>{"/envelopes/en_1"});
    // What the preset leaves as it is is no news.
    CHECK(overriding(loads[1].command, loads[1].args).empty());
    CHECK(points() == drawn);
}

TEST_CASE_FIXTURE(Levels, "a plug-in's list moves its level lane by its index too") {
    setupFixture(*app, d, "song_with_fx");
    run("env.add", R"({"fx":"fx_2","param":"latency","points":[{"beat":0,"value":"none"}]})");
    // As the window's own list of parameters sets it.
    run("fx.param.set", R"({"fx":"fx_2","values":{"latency":1.0}})");
    REQUIRE(points().size() == 1);
    CHECK(points()[0].value == 1);
}

TEST_CASE_FIXTURE(Levels, "a plain plug-in's parameter moves its level lane, named or numbered") {
    run("track.add");
    run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.fixed-gain"})");
    run("env.add", R"({"fx":"fx_1","param":"0","points":[{"beat":0,"value":0.2}]})");
    const auto described = run("fx.describe", R"({"fx":"fx_1","full":true})");
    const std::string name = described.find("params")->asArray().front().find("name")->asString();
    run("fx.param.set", R"({"fx":"fx_1","values":{")" + name + R"(":0.6}})");
    REQUIRE(points().size() == 1);
    CHECK(points()[0].value == doctest::Approx(0.6));
    run("fx.param.set", R"({"fx":"fx_1","values":{"0":0.4}})");
    CHECK(points()[0].value == doctest::Approx(0.4));
}

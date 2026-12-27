// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Racks' knobs written while the transport plays, and write mode, which writes and is heard from
// where a pass begins (ADR-0061).
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "../playback/playback_fixture.h"
#include "app_rig.h"

using namespace app_test;

namespace {
constexpr double kRate = 48000;

// A track whose rack plays a knob: what an Affine with nothing at its input puts out is its bias.
struct Knobs : AppRig {
    DummyBackend backend{{.mode = DummyBackend::Mode::Manual, .captureFrames = 5 * 48000}};
    std::uint64_t now = 10'000;
    bool ahead = false;
    const model::Id lane{model::Kind::Envelope, 1};
    Knobs() {
        app->setFixedClock(now);
        run("project.set", R"({"console_encode":"none","console_decode":"none"})");
        run("track.add");
        run("rack.add", R"({"track":"tr_1"})");
        run("module.add", R"({"rack":"rk_1","type":"affine"})");
        run("cable.add", R"({"from":"mo_2.out_a","to":"mo_1.l"})");
    }
    ~Knobs() { app->stopEngine(); }
    void start(bool anticipative = false) {
        ahead = anticipative;
        REQUIRE(app->startEngine(
            backend, {.sampleRate = 48000, .blockSize = 480},
            {.anticipative = anticipative, .renderBlock = 256, .renderAheadMs = 20, .workers = 0}));
    }
    // Song and clock together, served every 10 ms.
    void play(double seconds) {
        for (int i = 0; i < static_cast<int>(std::lround(seconds * 100)); ++i) {
            if (ahead) engine_fixture::settle(*app->engine());
            backend.run(1);
            app->setFixedClock(now += 10);
            app->tick();
        }
    }
    void turn(double value) {
        run("module.set",
            json::Value::object(
                {{"module", "mo_2"}, {"params", json::Value::object({{"bias_a", value}})}}));
    }
    const std::vector<model::EnvPoint>& points() const {
        return app->head().envelopes.find(lane)->points;
    }
    double written(double seconds) const {
        const auto& head = app->head();
        return model::EnvCurve(points(), *head.timeMap, head.envelopes.find(lane)->timebase)
            .at(head.timeMap->beatAt(seconds), 99);
    }
    double heard(double seconds) {
        return static_cast<double>(
            backend.capture().channels[0][static_cast<std::size_t>(seconds * kRate)]);
    }
};
}  // namespace

TEST_CASE("a rack's knob is recorded, and heard in place of its curve, in every writing mode") {
    for (const bool ahead : {false, true})
        for (const std::string mode : {"touch", "latch", "write"}) {
            CAPTURE(ahead);
            CAPTURE(mode);
            Knobs k;
            k.turn(0.3);
            k.run(
                "env.add",
                R"({"module":"mo_2","param":"bias_a","points":[{"beat":0,"value":0.1},{"beat":16,"value":0.1}]})");
            k.run("env.set", R"({"env":"en_1","mode":")" + mode + "\"}");
            k.start(ahead);
            k.run("transport.play");
            const auto turn = [&](double value) {
                const auto plan = k.app->engine()->planGeneration();
                k.turn(value);
                CHECK(k.app->engine()->planGeneration() == plan);  // no move compiles
            };
            k.play(1);
            turn(0.5);
            CHECK(k.app->engine()->writeHolds() ==
                  std::vector<model::EnvTarget>{{{model::Kind::Module, 2}, "bias_a"}});
            k.play(0.5);
            turn(0.7);
            k.play(1.5);
            k.run("transport.stop");

            OfflineSettings settings;
            settings.endSeconds = 3;
            const auto offline =
                requireValue(k.app->renderSession(k.app->head(), settings)).audio.channels[0];
            const double before = mode == "write" ? 0.3 : 0.1, after = mode == "touch" ? 0.1 : 0.7;
            const std::vector<std::pair<double, double>> plays{
                {0.02, before}, {0.9, before}, {1.4, 0.5}, {1.9, 0.7}, {2.8, after}};
            for (const auto& [at, value] : plays) {
                CAPTURE(at);
                CHECK(k.heard(at) == doctest::Approx(value).epsilon(1e-4));
                CHECK(offline[static_cast<std::size_t>(at * kRate)] ==
                      doctest::Approx(value).epsilon(1e-4));
                CHECK(k.written(at) == doctest::Approx(value));
            }
        }
}

TEST_CASE_FIXTURE(Knobs, "a rack's knob over a lane with one point moves it and compiles nothing") {
    run("env.add", R"({"module":"mo_2","param":"bias_a","points":[{"beat":0,"value":0.1}]})");
    start();
    run("transport.play");
    play(0.5);
    const auto plan = app->engine()->planGeneration();
    turn(0.4);
    CHECK(points() == std::vector<model::EnvPoint>{{0, 0.4}});
    play(0.5);
    CHECK(heard(0.9) == doctest::Approx(0.4).epsilon(1e-4));
    turn(0);  // its default, which the project does not keep
    CHECK(points() == std::vector<model::EnvPoint>{{0, 0}});
    CHECK(app->engine()->planGeneration() == plan);
    play(0.5);
    CHECK(heard(1.4) == doctest::Approx(0).epsilon(1e-4));
    // A drawn curve plays on, and the command says so.
    run("env.points.set",
        R"({"env":"en_1","points":[{"beat":0,"value":0.1},{"beat":16,"value":0.1}]})");
    const auto reply = run("module.set", R"({"module":"mo_2","params":{"bias_a":0.2}})");
    REQUIRE(reply.find("warnings"));
    CHECK(reply.find("warnings")->asArray()[0].find("code")->asString() == "automation.overrides");
    // A preset or a chance move is one as well; what it leaves alone is not.
    run("env.set", R"({"env":"en_1","mode":"latch"})");
    const auto before = points();
    run("module.set", R"({"module":"mo_2","params":{"gain_a":50}})");
    CHECK(points() == before);
    run("module.randomize", R"({"module":"mo_2","seed":7})");
    CHECK(points() != before);
}

TEST_CASE_FIXTURE(Knobs, "a choice is written as steps, with nothing between its values") {
    run("module.add", R"({"rack":"rk_1","type":"vca"})");
    run("env.add",
        R"({"module":"mo_3","param":"response","points":[{"beat":0,"value":0},{"beat":16,"value":0}]})");
    run("env.set", R"({"env":"en_1","mode":"touch"})");
    start();
    run("transport.play");
    play(1);
    const auto choose = [&](int choice) {
        run("module.set",
            R"({"module":"mo_3","params":{"response":)" + std::to_string(choice) + "}}");
    };
    choose(1);
    play(0.05);
    choose(0);
    play(0.05);
    choose(1);
    play(1);
    run("transport.stop");
    for (const auto& [at, value] : std::vector<std::pair<double, double>>{{0.5, 0},
                                                                          {0.9999, 0},
                                                                          {1.001, 1},
                                                                          {1.049, 1},
                                                                          {1.051, 0},
                                                                          {1.099, 0},
                                                                          {1.101, 1},
                                                                          {1.55, 1},
                                                                          {1.7, 0}})
        CHECK_MESSAGE(written(at) == value, at);
    for (const auto& p : points())
        if (p.pos > 0 && p.pos < 3.1) CHECK(p.shape == model::PointShape::Square);
}

TEST_CASE("write mode writes a plug-in's own value from where the pass begins") {
    DummyBackend backend{{.mode = DummyBackend::Mode::Manual}};
    AppRig rig;
    setupFixture(*rig.app, rig.d, "song_with_fx");
    rig.run("fx.param.set", R"({"fx":"fx_2","values":{"gain":-6}})");
    rig.run(
        "env.add",
        R"({"fx":"fx_2","param":"gain","points":[{"beat":0,"value":-20},{"beat":16,"value":-20}]})");
    REQUIRE(rig.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 480},
                                 {.anticipative = false}));
    const model::Id fx{model::Kind::Fx, 2}, env{model::Kind::Envelope, 1};
    const auto stands = [&] {  // the plug-in now, in dB
        const auto got = rig.run("fx.param.get", R"({"fx":"fx_2","param":"gain"})");
        CAPTURE(got);
        const host::Instance* in = rig.app->instances().find(fx);
        REQUIRE(in);
        const auto id = in->params().front().id;
        return requireValue(in->paramValue(id));
    };
    // In read mode the curve has it.
    rig.run("transport.play");
    backend.run(50);
    const double curve = stands();
    rig.run("transport.stop");
    rig.run("env.set", R"({"env":"en_1","mode":"write"})");
    rig.run("transport.play");
    CHECK(rig.app->engine()->writeHolds() == std::vector<model::EnvTarget>{{fx, "gain"}});
    backend.run(50);
    CHECK(stands() != doctest::Approx(curve));
    const double own = stands();
    backend.run(50);
    rig.run("transport.stop");
    const auto& points = rig.app->head().envelopes.find(env)->points;
    REQUIRE(points.size() == 4);
    CHECK(points[0] == model::EnvPoint{0, -6});
    CHECK(points[1].value == -6);
    CHECK(points[1].pos == doctest::Approx(2));  // a second at 120 bpm
    CHECK(points[2].pos < 2.01);                 // and the curve again
    CHECK(points[2].value == doctest::Approx(-20));
    CHECK(points[3] == model::EnvPoint{16, -20});
    // What was heard is what is written.
    rig.run("env.set", R"({"env":"en_1","mode":"read"})");
    rig.run("transport.play");
    backend.run(50);
    CHECK(stands() == doctest::Approx(own));
    rig.app->stopEngine();
}

TEST_CASE_FIXTURE(Knobs, "write mode writes a control nobody moves on both sides of a seek") {
    run("env.add",
        R"({"module":"mo_2","param":"bias_a","points":[{"beat":0,"value":0.1},{"beat":16,"value":0.1}]})");
    turn(0.4);
    run("env.set", R"({"env":"en_1","mode":"write"})");
    start();
    run("transport.play");
    play(1);
    run("transport.seek", R"({"seconds":2})");
    play(1);
    run("transport.stop");
    for (const auto& [at, value] : std::vector<std::pair<double, double>>{
             {0, 0.4}, {0.9, 0.4}, {1.1, 0.1}, {1.9, 0.1}, {2.1, 0.4}, {2.9, 0.4}})
        CHECK_MESSAGE(written(at) == doctest::Approx(value), at);
}

TEST_CASE_FIXTURE(Knobs, "a recording is a write pass too") {
    run("env.add",
        R"({"module":"mo_2","param":"bias_a","points":[{"beat":0,"value":0.1},{"beat":16,"value":0.1}]})");
    turn(0.4);
    run("env.set", R"({"env":"en_1","mode":"write"})");
    run("track.add", R"({"name":"Keys"})");
    run("track.set", R"({"track":"tr_2","armed":true,"record_midi":"*"})");
    REQUIRE(app->startEngine(backend, {.sampleRate = 48000, .blockSize = 480, .midiInputs = true},
                             {.anticipative = false}));
    run("transport.record");
    play(1);
    run("transport.stop");
    CHECK(written(0) == doctest::Approx(0.4));
    CHECK(written(0.9) == doctest::Approx(0.4));
    CHECK(heard(0.5) == doctest::Approx(0.4).epsilon(1e-4));
}

namespace {
// A drawn lane on the knob, which stands elsewhere, and a bar of two seconds before the song.
struct CountedIn : Knobs {
    CountedIn(const std::string& mode, bool anticipative) {
        turn(0.3);
        run("env.add",
            R"({"module":"mo_2","param":"bias_a","points":[{"beat":0,"value":0.1},{"beat":16,"value":0.1}]})");
        run("env.set", R"({"env":"en_1","mode":")" + mode + "\"}");
        run("transport.metronome", R"({"count_in_bars":1,"count_in_playback":true})");
        start(anticipative);
        run("transport.play");
    }
    void wrote(const std::vector<std::pair<double, double>>& values) const {
        for (const auto& [seconds, value] : values)
            CHECK_MESSAGE(written(seconds) == doctest::Approx(value), seconds);
    }
};
}  // namespace

TEST_CASE("write mode begins with what the count-in left the knob at") {
    for (const bool ahead : {false, true}) {
        CAPTURE(ahead);
        CountedIn k("write", ahead);
        const auto before = k.points();
        k.play(0.5);
        k.turn(0.5);
        k.play(0.5);
        k.turn(0.7);
        CHECK(k.points() == before);
        k.play(0.5);
        // Stopped before the song moved, it has written nothing.
        k.run("transport.stop");
        CHECK(k.points() == before);
        CHECK(k.app->engine()->writeHolds().empty());
        k.run("transport.play");
        k.play(1);
        k.turn(0.6);
        k.play(1.99);  // to 0.99 s of the song
        CHECK(k.heard(1.5 + 2.5) == doctest::Approx(0.6).epsilon(1e-4));
        k.turn(0.2);
        k.play(0.51);
        k.run("transport.stop");
        k.wrote({{0, 0.6}, {0.9, 0.6}, {1.01, 0.2}, {1.49, 0.2}, {1.51, 0.1}, {7, 0.1}});
    }
}

TEST_CASE("a touch in the count-in counts if it is held as the song starts") {
    for (const bool ahead : {false, true}) {
        CAPTURE(ahead);
        CountedIn k("touch", ahead);
        const auto before = k.points();
        k.play(0.2);
        k.turn(0.5);
        k.play(1.3);  // let go after half a second
        CHECK(k.points() == before);
        CHECK(k.app->engine()->writeHolds().empty());
        k.play(1.5);
        CHECK(k.points() == before);
        k.run("transport.stop");
        CHECK(k.points() == before);
        k.run("transport.play");
        k.play(1.8);
        k.turn(0.8);
        k.play(1);  // held for 0.3 s of the song
        k.run("transport.stop");
        k.wrote({{0, 0.8}, {0.29, 0.8}, {0.31, 0.1}, {0.7, 0.1}, {7, 0.1}});
    }
}

TEST_CASE("latch mode holds what was moved in the count-in from the start on") {
    for (const bool ahead : {false, true}) {
        CAPTURE(ahead);
        CountedIn k("latch", ahead);
        const auto before = k.points();
        k.play(0.2);
        k.turn(0.5);
        k.play(1);
        k.run("transport.seek", R"({"seconds":1})");  // while it counts
        CHECK(k.points() == before);
        k.play(1.3);  // to half a second behind the place it was sent to
        k.run("transport.stop");
        k.wrote({{0, 0.1}, {0.99, 0.1}, {1, 0.5}, {1.49, 0.5}, {1.51, 0.1}});
    }
}

TEST_CASE_FIXTURE(Knobs, "a lane with one point follows its knob while the song is counted in") {
    run("env.add", R"({"module":"mo_2","param":"bias_a","points":[{"beat":0,"value":0.1}]})");
    run("transport.metronome", R"({"count_in_bars":1,"count_in_playback":true})");
    start();
    for (const std::string mode : {"read", "touch", "latch", "write"}) {
        CAPTURE(mode);
        run("env.set", R"({"env":"en_1","mode":")" + mode + "\"}");
        run("transport.play");
        play(0.5);
        turn(0.4);
        CHECK(points() == std::vector<model::EnvPoint>{{0, 0.4}});
        play(0.7);
        run("transport.stop");
        CHECK(points() == std::vector<model::EnvPoint>{{0, 0.4}});
        turn(0.1);
    }
}

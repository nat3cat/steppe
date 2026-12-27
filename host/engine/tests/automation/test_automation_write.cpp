// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Writing automation while the transport plays (ADR-0061).
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <tuple>
#include <vector>

#include "../../../clap-host/tests/gain_control.h"
#include "app_rig.h"

using namespace app_test;

namespace {
struct Playing : AppRig {
    DummyBackend backend{{.mode = DummyBackend::Mode::Manual}};
    bool ahead = false;  // the renderer is 0.1 s ahead at each step of the test
    ~Playing() { app->stopEngine(); }
    void start() {
        REQUIRE(app->startEngine(backend, {.sampleRate = 48000, .blockSize = 480},
                                 {.anticipative = ahead, .renderAheadMs = 100}));
    }
    std::vector<model::EnvPoint> points(model::Id env) {
        return app->head().envelopes.find(env)->points;
    }
    // A mode set behind the command's back, as an older file may hold it.
    void setMode(model::Id env, model::EnvMode mode) {
        const auto txn = requireValue(app->beginTransaction(kTest, "Mode"));
        app->txn().modify<model::Envelope>(env, [&](auto& e) { e.mode = mode; });
        REQUIRE(app->commitTransaction(txn));
    }
};

// Song and clock run together, and the app is served as its loop would: every block of 10 ms.
struct Performing : Playing {
    std::uint64_t now = 10'000;
    const model::Id lane{model::Kind::Envelope, 1};
    bool down = false;  // the mouse button
    Performing() {
        app->setFixedClock(now);
        app->automation().handDown = [this] { return down; };
    }
    void play(double seconds) {
        for (int i = 0; i < static_cast<int>(std::lround(seconds * 100)); ++i) {
            if (ahead) REQUIRE(app->engine()->awaitRendered(1 << 20));
            backend.run(1);
            app->setFixedClock(now += 10);
            app->tick();
        }
        if (ahead) REQUIRE(app->engine()->awaitRendered(1 << 20));
    }
    // A mouse on a control of the interface: its moves have a gesture.
    void drag(const char* args, const char* gesture = "mixer:tr_1:1") {
        down = true;
        run("track.set", args, cmd::Origin::gui("gui", gesture));
    }
    void drop() { down = false; }
    void lane120(std::string_view points) {
        run("track.add");
        run("env.add", std::string(R"({"track":"tr_1","param":"volume","points":)") +
                           std::string(points) + "}");
        run("env.set", R"({"env":"en_1","mode":"touch"})");
        start();
        run("transport.play");
    }
    double at(const std::vector<model::EnvPoint>& points, double seconds) {
        const auto& head = app->head();
        const auto timebase = head.envelopes.find(lane)->timebase;
        return model::EnvCurve(points, *head.timeMap, timebase)
            .at(timebase == model::Timebase::Time ? seconds : head.timeMap->beatAt(seconds), 99);
    }
    // The lane plays `value` in [from, to], or what `before` did there.
    void plays(double from, double to, double value) {
        for (int i = 0; i <= 50; ++i) {
            const double t = from + (to - from) * i / 50;
            CAPTURE(t);
            CHECK(at(points(lane), t) == doctest::Approx(value));
        }
    }
    void playsAs(const std::vector<model::EnvPoint>& before, double from, double to,
                 double tolerance = 1e-6) {
        for (int i = 0; i <= 200; ++i) {
            const double t = from + (to - from) * i / 200;
            CAPTURE(t);
            CHECK(std::abs(at(points(lane), t) - at(before, t)) < tolerance);
        }
    }
};
// The way into a written stretch and out of it: a thousandth of a beat.
constexpr double kEdge = 0.0006;
}  // namespace

TEST_CASE_FIXTURE(Playing, "a take's envelope is never written into") {
    setupFixture(*app, d, "song_with_audio");
    const auto audio =
        std::find_if(app->head().takes.begin(), app->head().takes.end(), [](const auto& e) {
            return e.value->source && e.value->source->kind == model::Kind::Media;
        });
    REQUIRE(audio != app->head().takes.end());
    const std::string take = audio->id.str();
    run("env.add",
        R"({"take":")" + take +
            R"(","param":"volume","points":[{"beat":0,"value":-6},{"beat":2,"value":-12}]})");
    for (const auto& env : app->head().envelopes) {
        const auto before = env.value->points;
        CAPTURE(env.id.str());
        CHECK_FALSE(model::recordable(app->head(), env.value->target));
        for (const char* mode : {"touch", "latch", "write"}) {
            const auto refused =
                refusal("env.set", R"({"env":")" + env.id.str() + R"(","mode":")" + mode + "\"}");
            CHECK(refused.code == "env.mode");
            CHECK(refused.path == "/args/mode");
        }
        run("env.set", R"({"env":")" + env.id.str() + R"(","mode":"read"})");
        setMode(env.id, model::EnvMode::Write);
        start();
        run("transport.play");
        backend.run(100);
        run("transport.stop");
        app->stopEngine();
        CHECK(points(env.id) == before);
    }
}

TEST_CASE_FIXTURE(Playing,
                  "playing again while playing keeps the write pass and the return point") {
    run("track.add");
    run("env.add",
        R"({"track":"tr_1","param":"volume","points":[{"beat":0,"value":-6},{"beat":8,"value":-6}]})");
    run("env.set", R"({"env":"en_1","mode":"latch"})");
    start();
    run("transport.play");
    backend.run(100);
    run("track.set", R"({"track":"tr_1","volume_db":-20})");
    backend.run(50);
    run("transport.play");
    backend.run(50);
    const auto stopped = run("transport.stop");
    CHECK(stopped.find("seconds")->asDouble() == 0);
    const auto written = points({model::Kind::Envelope, 1});
    CHECK(std::any_of(written.begin(), written.end(), [](const auto& p) {
        return p.pos == doctest::Approx(4) && p.value == -20;  // held to the stop at 2 s
    }));
}

TEST_CASE_FIXTURE(Performing, "touch gives the curve back after each touch of a pass") {
    lane120(
        R"([{"beat":0,"value":-6},{"beat":5,"value":-10},{"beat":7,"value":-20},{"beat":9,"value":-3},{"beat":16,"value":-12}])");
    const auto before = points(lane);
    play(1);
    run("track.set", R"({"track":"tr_1","volume_db":-30})");
    play(0.05);
    run("track.set", R"({"track":"tr_1","volume_db":-32})");
    play(2);  // half a second on, the curve is back
    CHECK(app->engine()->writeHolds().empty());
    run("track.set", R"({"track":"tr_1","volume_db":-40})");
    play(1);
    run("transport.stop");
    playsAs(before, 0, 1 - kEdge);
    CHECK(at(points(lane), 1) == doctest::Approx(-30));
    plays(1.05, 1.55, -32);
    playsAs(before, 1.55 + kEdge, 3.05 - kEdge);
    plays(3.05, 3.55, -40);
    playsAs(before, 3.55 + kEdge, 10);
}

TEST_CASE_FIXTURE(Performing, "a lane with one point is flat again after a touch") {
    lane120(R"([{"beat":0,"value":-6}])");
    play(1);
    run("track.set", R"({"track":"tr_1","volume_db":-20})");
    play(2);
    run("transport.stop");
    plays(0, 1 - kEdge, -6);
    plays(1, 1.5, -20);
    plays(1.5 + kEdge, 20, -6);
}

TEST_CASE_FIXTURE(Performing, "a touch leaves the shape of the curve it interrupts") {
    for (const char* shape : {"slow", "fast_start", "fast_end", "bezier"}) {
        CAPTURE(shape);
        Performing rig;
        rig.lane120(std::string(R"([{"beat":0,"value":0,"tension":0.8,"shape":")") + shape +
                    R"("},{"beat":8,"value":-40}])");
        const auto before = rig.points(lane);
        rig.play(1);
        rig.run("track.set", R"({"track":"tr_1","volume_db":3})");
        rig.play(1);
        rig.run("transport.stop");
        const double tolerance = std::string_view(shape) == "slow" ? 0.041 : 1e-6;
        rig.playsAs(before, 0, 1 - kEdge, tolerance);
        rig.plays(1, 1.5, 3);
        rig.playsAs(before, 1.5 + kEdge, 5, tolerance);
    }
}

TEST_CASE_FIXTURE(Performing,
                  "a fader the mouse holds still stays written, and one undo takes it back") {
    lane120(
        R"([{"beat":0,"value":-6},{"beat":3,"value":-10},{"beat":4,"value":-2},{"beat":12,"value":-6}])");
    const auto before = points(lane);
    play(1);
    drag(R"({"track":"tr_1","volume_db":-20})");
    play(0.1);
    drag(R"({"track":"tr_1","volume_db":-24})");
    play(1.5);  // far longer than a touch without a hand lasts
    CHECK(app->engine()->writeHolds().size() == 1);
    CHECK_FALSE(app->nextServiceDeadline());
    drop();
    CHECK(app->nextServiceDeadline());
    play(1);
    CHECK(app->engine()->writeHolds().empty());
    run("transport.stop");
    playsAs(before, 0, 1 - kEdge);
    plays(1.1, 2.6, -24);
    playsAs(before, 2.62, 8);
    run("history.undo");
    CHECK(points(lane) == before);
}

TEST_CASE_FIXTURE(Performing, "moves far apart are written as the steps they were heard as") {
    for (const char* mode : {"touch", "latch"}) {
        CAPTURE(mode);
        Performing rig;
        rig.lane120(R"([{"beat":0,"value":-6}])");
        rig.run("env.set", std::string(R"({"env":"en_1","mode":")") + mode + "\"}");
        rig.play(1);
        rig.run("track.set", R"({"track":"tr_1","volume_db":-20})");
        rig.play(0.4);
        rig.run("track.set", R"({"track":"tr_1","volume_db":-30})");
        rig.play(0.4);
        rig.run("transport.stop");
        rig.plays(1, 1.4 - kEdge, -20);
        rig.plays(1.4, 1.8, -30);
    }
}

TEST_CASE_FIXTURE(Performing, "a touch over the loop's end writes both sides and no more") {
    lane120(
        R"([{"beat":0,"value":-6},{"beat":3,"value":-10},{"beat":5,"value":-2},{"beat":12,"value":-6}])");
    run("transport.loop", R"({"start_seconds":1,"end_seconds":3})");
    const auto before = points(lane);
    play(2.8);
    drag(R"({"track":"tr_1","volume_db":-20})");
    play(0.5);  // to 1.3 s in the next round
    drop();
    play(0.1);
    playsAs(before, 0, 1 - kEdge);
    plays(1, 1.3, -20);
    playsAs(before, 1.32, 2.8 - kEdge);
    plays(2.8, 3, -20);
    playsAs(before, 3 + kEdge, 8);
    // Held for more than a round, it is in all of it.
    drag(R"({"track":"tr_1","volume_db":-24})", "mixer:tr_1:2");
    play(4.5);
    drop();
    play(0.1);
    playsAs(before, 0, 1 - kEdge);
    plays(1, 3, -24);
    playsAs(before, 3 + kEdge, 8);
    CHECK(points(lane).size() < 24);  // a round leaves nothing behind
    run("transport.stop");
}

TEST_CASE_FIXTURE(Performing, "a pass over several rounds is whole though nobody draws a window") {
    lane120(R"([{"beat":0,"value":-6},{"beat":12,"value":-6}])");
    run("env.set", R"({"env":"en_1","mode":"latch"})");
    run("transport.loop", R"({"start_seconds":1,"end_seconds":3})");
    // The app ticks when it says that something is due.
    const auto served = [&](double seconds) {
        for (int i = 0; i < static_cast<int>(std::lround(seconds * 100)); ++i) {
            backend.run(1);
            app->setFixedClock(now += 10);
            if (app->nextServiceDelayMs() == 0) app->tick();
        }
    };
    served(1.5);
    run("track.set", R"({"track":"tr_1","volume_db":-20})");
    served(4.3);  // to 1.8 s in the third round
    run("transport.stop");
    plays(1, 3 - kEdge, -20);
    CHECK(at(points(lane), .9) == doctest::Approx(-6));
    CHECK(at(points(lane), 3.1) == doctest::Approx(-6));
}

TEST_CASE_FIXTURE(Performing, "a seek in a latch pass leaves what it jumps over") {
    lane120(
        R"([{"beat":0,"value":-6},{"beat":6,"value":-10},{"beat":10,"value":-2},{"beat":20,"value":-6}])");
    run("env.set", R"({"env":"en_1","mode":"latch"})");
    const auto before = points(lane);
    play(1);
    run("track.set", R"({"track":"tr_1","volume_db":-20})");
    play(0.5);
    run("transport.seek", R"({"seconds":6})");
    play(0.5);
    run("track.set", R"({"track":"tr_1","volume_db":-30})");
    play(0.5);
    run("transport.stop");
    playsAs(before, 0, 1 - kEdge);
    plays(1, 1.5, -20);
    playsAs(before, 1.52, 6 - kEdge);
    plays(6, 6.5 - kEdge, -20);
    plays(6.5, 7, -30);
}

TEST_CASE_FIXTURE(Performing, "a seek between two frames is no round of the loop") {
    lane120(R"([{"beat":0,"value":-6},{"beat":20,"value":-10}])");
    run("env.set", R"({"env":"en_1","mode":"latch"})");
    run("transport.loop", R"({"start_seconds":1,"end_seconds":5})");
    const auto before = points(lane);
    run("transport.seek", R"({"seconds":1.5})");
    play(0.5);
    run("track.set", R"({"track":"tr_1","volume_db":-20})");
    play(0.5);
    run("transport.seek", R"({"seconds":3.000009})");  // the device plays from 3
    play(0.5);
    run("transport.stop");
    playsAs(before, 0, 2 - kEdge);
    plays(2, 2.5, -20);
    playsAs(before, 2.52, 3 - kEdge);
    plays(3.0001, 3.5, -20);
    playsAs(before, 3.5 + kEdge, 8);
}

TEST_CASE_FIXTURE(Performing, "behind the stop of a latch or a write pass the old curve plays on") {
    for (const std::string mode : {"latch", "write"})
        for (
            const char* curve :
            {R"([{"beat":0,"value":-6},{"beat":2,"value":0,"shape":"slow"},{"beat":16,"value":-40}])",
             R"([{"beat":0,"value":-6}])"}) {
            CAPTURE(mode);
            CAPTURE(curve);
            Performing rig;
            rig.lane120(curve);
            rig.run("transport.stop");
            rig.run("env.set", R"({"env":"en_1","mode":")" + mode + "\"}");
            const auto before = rig.points(lane);
            rig.run("transport.play");
            rig.play(1);
            rig.run("track.set", R"({"track":"tr_1","volume_db":-20})");
            rig.play(1);
            rig.run("transport.stop");
            if (mode == "latch")
                rig.playsAs(before, 0, 1 - kEdge);
            else
                rig.plays(0, 1 - kEdge, 0);  // the fader's own level
            rig.plays(1, 2, -20);
            rig.playsAs(before, 2 + kEdge, 10, 0.041);
        }
}

TEST_CASE_FIXTURE(Performing, "a switch is as it was drawn again behind the stop of a pass") {
    for (const char* mode : {"latch", "write"}) {
        CAPTURE(mode);
        Performing rig;
        rig.run("track.add");
        rig.run(
            "env.add",
            R"({"track":"tr_1","param":"mute","points":[{"beat":0,"value":0,"shape":"square"},{"beat":12,"value":1,"shape":"square"},{"beat":16,"value":0}]})");
        rig.run("env.set", std::string(R"({"env":"en_1","mode":")") + mode + "\"}");
        const auto before = rig.points(lane);
        rig.start();
        rig.run("transport.play");
        rig.play(1);
        rig.run("track.set", R"({"track":"tr_1","mute":true})");
        rig.play(1);
        rig.run("transport.stop");
        rig.plays(0, 1 - kEdge, 0);
        rig.plays(1, 2, 1);
        rig.playsAs(before, 2 + kEdge, 10);
    }
}

TEST_CASE_FIXTURE(Performing, "undo while a control is touched forgets the touch") {
    lane120(R"([{"beat":0,"value":-6},{"beat":8,"value":-10}])");
    const auto before = points(lane);
    play(1);
    drag(R"({"track":"tr_1","volume_db":-20})");
    play(0.2);
    run("history.undo");
    CHECK(points(lane) == before);
    drop();
    play(1);
    run("transport.stop");
    CHECK(points(lane) == before);
}

TEST_CASE_FIXTURE(Performing,
                  "a lane drawn anew while its control is touched takes the next move") {
    struct Drawn {
        const char* points;  // what a script sets between two moves at one moment
        double after;        // the lane when the control is let go
    };
    // Nothing at all, and nothing up to the playhead.
    for (const Drawn& drawn : {Drawn{"[]", 0}, Drawn{R"([{"beat":12,"value":-20}])", -20}}) {
        CAPTURE(drawn.points);
        Performing rig;
        rig.lane120(R"([{"beat":0,"value":-6},{"beat":8,"value":-10}])");
        rig.play(1);
        rig.run(
            "batch",
            std::string(
                R"({"steps":[{"command":"track.set","args":{"track":"tr_1","volume_db":-9}},{"command":"env.points.set","args":{"env":"en_1","points":)") +
                drawn.points +
                R"(}},{"command":"track.set","args":{"track":"tr_1","volume_db":-3}}]})");
        rig.play(1);
        rig.run("transport.stop");
        rig.plays(0, 1 - kEdge, drawn.after);
        rig.plays(1, 1.5, -3);
        rig.plays(1.5 + kEdge, 8, drawn.after);
    }
}

TEST_CASE_FIXTURE(Performing, "a point drawn ahead of a touch leaves the curve that comes back") {
    lane120(R"([{"beat":0,"value":-6},{"beat":8,"value":-10}])");
    const auto before = points(lane);
    play(1);
    run("track.set", R"({"track":"tr_1","volume_db":-20})");
    play(0.2);
    run("env.points.set",
        R"({"env":"en_1","from_beat":10,"to_beat":12,"points":[{"beat":10,"value":-30}]})");
    play(0.1);
    run("track.set", R"({"track":"tr_1","volume_db":-20})");
    play(1);
    run("transport.stop");
    plays(1, 1.8, -20);
    playsAs(before, 1.8 + kEdge, 4);
    CHECK(at(points(lane), 5) == doctest::Approx(-30));
}

TEST_CASE_FIXTURE(Performing, "a merge replays a touch with the curve it gave back") {
    lane120(R"([{"beat":0,"value":0,"shape":"slow"},{"beat":8,"value":-40}])");
    run("transport.stop");
    REQUIRE(app->history().store().createBranch("ride", "main"));
    REQUIRE(app->history().switchBranch("ride"));
    run("transport.play");
    play(1);
    run("track.set", R"({"track":"tr_1","volume_db":3})");
    play(1);
    run("transport.stop");
    const auto written = points(lane);
    REQUIRE(app->history().switchBranch("main"));
    run("track.add");
    run("branch.merge", R"({"from":"ride"})");
    CHECK(points(lane) == written);
}

TEST_CASE_FIXTURE(Performing, "a plug-in's knob gives its curve back where it is let go") {
    run("track.add");
    run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.fixed-gain"})");
    run("env.add",
        R"({"fx":"fx_1","param":"0","points":[{"beat":0,"value":0.2},{"beat":3,"value":0.9},{"beat":16,"value":0.4}]})");
    run("env.set", R"({"env":"en_1","mode":"touch"})");
    const auto before = points(lane);
    start();
    run("transport.play");
    play(1);
    const auto* plugin = app->instanceOf({model::Kind::Fx, 1})->raw();
    const auto* control = supple::test::gainControlOf(plugin);
    REQUIRE(control);
    control->hand(plugin, -20, 1);
    play(0.8);  // it holds the knob for longer than a touch without a hand lasts
    control->hand(plugin, -20, 2);
    play(1);
    run("transport.stop");
    const double hand = 40.0 / 72;  // -20 dB of -60..12
    playsAs(before, 0, 1 - kEdge);
    plays(1.02, 1.78, hand);
    playsAs(before, 1.84, 10);
}

TEST_CASE_FIXTURE(Performing,
                  "a plug-in's knob held through the count-in is written from the start") {
    run("track.add");
    run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.fixed-gain"})");
    run("env.add",
        R"({"fx":"fx_1","param":"0","points":[{"beat":0,"value":0.2},{"beat":16,"value":0.4}]})");
    run("env.set", R"({"env":"en_1","mode":"touch"})");
    run("transport.metronome", R"({"count_in_bars":1,"count_in_playback":true})");
    const auto before = points(lane);
    start();
    run("transport.play");
    play(0.5);
    const auto* plugin = app->instanceOf({model::Kind::Fx, 1})->raw();
    const auto* control = supple::test::gainControlOf(plugin);
    REQUIRE(control);
    control->hand(plugin, -30, 1);
    play(0.5);
    control->hand(plugin, -30, 2);  // let go before the song starts
    play(0.5);
    CHECK(points(lane) == before);
    control->hand(plugin, -20, 1);
    play(1);  // to half a second of the song
    control->hand(plugin, -20, 2);
    play(0.5);
    run("transport.stop");
    plays(0, 0.49, 40.0 / 72);  // -20 dB of -60..12
    playsAs(before, 0.53, 8);
}

TEST_CASE("a recording is a pass of a lane in write mode, as playing is") {
    const char* how = "transport.play";
    SUBCASE("play") {}
    SUBCASE("record") { how = "transport.record"; }
    Playing f;
    f.run("track.add");
    f.run("track.set", R"({"track":"tr_1","armed":true,"record_midi":"*","volume_db":-20})");
    f.run(
        "env.add",
        R"({"track":"tr_1","param":"volume","points":[{"beat":0,"value":-6},{"beat":8,"value":-6}]})");
    f.run("env.set", R"({"env":"en_1","mode":"write"})");
    f.start();
    f.run(how);
    f.backend.run(100);  // two beats
    f.run("transport.stop");
    // Nobody moved the fader: the pass wrote where it stood over what was there.
    const auto written = f.points({model::Kind::Envelope, 1});
    REQUIRE(written.size() == 4);
    CHECK(written[0].value == -20);
    CHECK(written[1].pos == doctest::Approx(2));
    CHECK(written[1].value == -20);
    CHECK(written[2].pos < 2.01);
    CHECK(written[2].value == -6);
    CHECK(written[3] == model::EnvPoint{8, -6});
}

TEST_CASE_FIXTURE(Performing, "a pass leaves what is frozen as it is and writes the rest") {
    setupFixture(*app, d, "song_with_fx");
    run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.keymix"})");
    run("rack.add", R"({"track":"tr_1"})");
    run("module.add", R"({"rack":"rk_1","type":"affine"})");
    run("track.add", R"({"name":"Kick"})");
    run("track.set", R"({"track":"tr_2","pan":30})");
    run("route.add", R"({"from":"tr_2","fx":"fx_3"})");
    const std::vector<const char*> lanes{
        R"({"track":"tr_2","param":"volume")", R"({"track":"tr_2","param":"pan")",
        R"({"track":"tr_1","param":"volume")",  // it acts behind the print
        R"({"fx":"fx_2","param":"host.wet")",  R"({"module":"mo_2","param":"bias_a")",
        R"({"route":"sd_2","param":"volume")"};  // the key, which is in the print
    for (std::size_t i = 0; i < lanes.size(); ++i) {
        const std::string value = i == 3 ? "40" : "-3";
        run("env.add", std::string(lanes[i]) + R"(,"points":[{"beat":0,"value":)" + value +
                           R"(},{"beat":32,"value":)" + value + "}]}");
        run("env.set", R"({"env":"en_)" + std::to_string(i + 1) + R"(","mode":")" +
                           (i == 0 ? "latch" : "write") + "\"}");
    }
    const auto curve = [&](std::size_t i) {
        return points({model::Kind::Envelope, static_cast<std::uint32_t>(i)});
    };
    const auto before = [&] {
        std::vector<std::vector<model::EnvPoint>> out;
        for (std::size_t i = 1; i <= lanes.size(); ++i) out.push_back(curve(i));
        return out;
    }();
    start();
    const auto ride = [&](bool freezes) {
        CAPTURE(freezes);
        run("transport.play");
        play(0.5);
        if (freezes) run("track.freeze", R"({"track":"tr_1"})");
        run("track.set", R"({"track":"tr_2","volume_db":-20})");
        play(0.5);
        run("transport.seek", R"({"seconds":3})");
        play(0.5);
        run("track.set", R"({"track":"tr_2","volume_db":-30})");
        play(0.5);
        run("transport.stop");
        for (const auto& [seconds, volume, pan, fader] : {std::tuple{0.2, -3.0, 30.0, 0.0},
                                                          {0.8, -20.0, 30.0, 0.0},
                                                          {2.0, -3.0, -3.0, -3.0},
                                                          {3.2, -20.0, 30.0, 0.0},
                                                          {3.8, -30.0, 30.0, 0.0}}) {
            CAPTURE(seconds);
            CHECK(at(curve(1), seconds) == doctest::Approx(volume));
            CHECK(at(curve(2), seconds) == doctest::Approx(pan));
            CHECK(at(curve(3), seconds) == doctest::Approx(fader));
        }
        for (std::size_t i = 4; i <= lanes.size(); ++i) {
            CAPTURE(i);
            CHECK(curve(i) == before[i - 1]);
        }
    };
    ride(true);
    for (const auto& [topic, payload] : app->takeEvents()) CHECK(topic != "engine.error");
    while (curve(1) != before[0]) run("history.undo");  // up to the freeze
    ride(false);
}

namespace {
// What ends the engine in the middle of a song without a stop.
struct Ending {
    const char* name;
    void (*end)(Performing&);
};
const Ending kEndings[] = {
    {"the device goes away",
     [](Performing& f) {
         f.backend.requestRestart("the device went away");
         f.app->tick();
     }},
    {"and does not come back",
     [](Performing& f) {
         f.backend.failStarts(100);
         f.backend.requestRestart("the device went away");
         f.app->tick();
     }},
    {"engine.stop", [](Performing& f) { f.run("engine.stop"); }},
};
}  // namespace

TEST_CASE("a pass is written as at a stop however the engine ends") {
    struct Pass {
        const char *name, *mode;
        void (*play)(Performing&);
    };
    const Pass passes[] = {
        {"latch", "latch",
         [](Performing& f) {
             f.play(0.5);
             f.run("track.set", R"({"track":"tr_1","volume_db":-20})");
             f.play(1);
         }},
        {"write", "write", [](Performing& f) { f.play(1.5); }},
        {"a fader still held", "touch",
         [](Performing& f) {
             f.play(0.5);
             f.drag(R"({"track":"tr_1","volume_db":-20})");
             f.play(1);
         }},
        {"round a loop", "latch",
         [](Performing& f) {
             f.play(0.8);
             f.run("track.set", R"({"track":"tr_1","volume_db":-20})");
             f.play(0.5);
         }},
    };
    for (const Pass& pass : passes) {
        CAPTURE(pass.name);
        const auto played = [&](void (*end)(Performing&), bool undone = false) {
            Performing f;
            f.lane120(R"([{"beat":0,"value":-6},{"beat":8,"value":-12}])");
            f.run("transport.stop");
            f.run("env.set", std::string(R"({"env":"en_1","mode":")") + pass.mode + "\"}");
            if (std::string_view(pass.name) == "round a loop")
                f.run("transport.loop", R"({"start_beat":0,"end_beat":2,"enabled":true})");
            f.run("transport.play");
            pass.play(f);
            const auto undos = [&] { return f.app->versions().canUndo(); };
            const auto version = f.app->head().version;
            end(f);
            CHECK(f.app->head().version == version + 1);
            for (const auto& [topic, payload] : f.app->takeEvents()) CHECK(topic != "record.error");
            REQUIRE(undos());
            if (undone) f.run("history.undo");
            return f.points(f.lane);
        };
        void (*const stop)(Performing&) = [](Performing& f) { f.run("transport.stop"); };
        const auto stopped = played(stop);
        const auto undone = played(stop, true);
        CHECK(stopped.size() > 2);
        CHECK(stopped != undone);
        for (const Ending& ending : kEndings) {
            CAPTURE(ending.name);
            CHECK(played(ending.end) == stopped);
            CHECK(played(ending.end, true) == undone);
        }
    }
}

TEST_CASE("the curve of a pass that the device ended plays again") {
    Performing f;
    f.lane120(R"([{"beat":0,"value":-6},{"beat":8,"value":-12}])");
    f.run("transport.stop");
    f.run("env.set", R"({"env":"en_1","mode":"latch"})");
    f.run("transport.play");
    f.play(0.5);
    f.run("track.set", R"({"track":"tr_1","volume_db":-20})");
    f.play(0.5);
    f.backend.requestRestart("the device went away");
    f.app->tick();
    f.app->tick();  // it starts again
    REQUIRE(f.app->engine());
    CHECK(f.app->engine()->writeHolds().empty());
    CHECK(f.app->engine()->latestSession()->version == f.app->head().version);
}

TEST_CASE("a count-in that the device ends writes nothing") {
    for (const Ending& ending : kEndings) {
        CAPTURE(ending.name);
        Performing f;
        f.lane120(R"([{"beat":0,"value":-6},{"beat":8,"value":-12}])");
        f.run("transport.stop");
        f.run("env.set", R"({"env":"en_1","mode":"write"})");
        f.run("transport.metronome", R"({"count_in_bars":1,"count_in_playback":true})");
        const auto before = f.points(f.lane);
        f.run("transport.play");
        f.play(1);
        ending.end(f);
        CHECK(f.points(f.lane) == before);
    }
}

TEST_CASE("a pass that cannot be written where the engine ends says so") {
    Performing f;
    f.lane120(R"([{"beat":0,"value":-6},{"beat":8,"value":-12}])");
    const auto before = f.points(f.lane);
    f.play(0.5);
    f.drag(R"({"track":"tr_1","volume_db":-20})");
    f.play(0.5);
    const auto written = f.points(f.lane);
    (void)f.app->takeEvents();
    const auto txn = requireValue(f.app->beginTransaction(kTest, "Held open"));
    f.backend.requestRestart("the device went away");
    f.app->tick();
    std::vector<std::string> said;
    for (const auto& [topic, payload] : f.app->takeEvents())
        if (topic == "engine.error") said.push_back(json::writeCompact(payload));
    REQUIRE(said.size() == 1);
    CAPTURE(said.front());
    CHECK(said.front().find("utomation") != std::string::npos);
    REQUIRE(f.app->commitTransaction(txn));
    CHECK(f.points(f.lane) == written);
}

TEST_CASE("a plug-in's knob still held when the song ends is written up to there") {
    const Ending stop{"transport.stop", [](Performing& f) { f.run("transport.stop"); }};
    for (const char* mode : {"touch", "latch"}) {
        std::vector<Ending> endings(std::begin(kEndings), std::end(kEndings));
        endings.push_back(stop);
        for (const Ending& ending : endings) {
            CAPTURE(mode);
            CAPTURE(ending.name);
            Performing f;
            f.run("track.add");
            f.run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.fixed-gain"})");
            f.run(
                "env.add",
                R"({"fx":"fx_1","param":"0","points":[{"beat":0,"value":0.2},{"beat":3,"value":0.9},{"beat":16,"value":0.4}]})");
            f.run("env.set", std::string(R"({"env":"en_1","mode":")") + mode + "\"}");
            const auto before = f.points(f.lane);
            f.start();
            f.run("transport.play");
            f.play(1);
            const auto* plugin = f.app->instanceOf({model::Kind::Fx, 1})->raw();
            const auto* control = supple::test::gainControlOf(plugin);
            REQUIRE(control);
            control->hand(plugin, -20, 1);
            f.play(0.8);
            ending.end(f);
            f.playsAs(before, 0, 1 - kEdge);
            f.plays(1.02, 1.78, 40.0 / 72);  // -20 dB of -60..12
            f.playsAs(before, 1.84, 8);
            // The hand lets go of it later, and nothing more is written.
            const auto written = f.points(f.lane);
            if (std::string_view(ending.name) == "transport.stop") control->hand(plugin, -20, 2);
            f.play(0.5);
            CHECK(f.points(f.lane) == written);
        }
    }
}

namespace {
// A knob of a plug-in's own editor whose lane is written, one second into the song.
struct Knob : Performing {
    explicit Knob(bool rendersAhead = false) {
        ahead = rendersAhead;
        run("track.add");
        run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.fixed-gain"})");
        run("env.add",
            R"({"fx":"fx_1","param":"0","points":[{"beat":0,"value":0.2},{"beat":3,"value":0.9},{"beat":16,"value":0.4}]})");
        run("env.set", R"({"env":"en_1","mode":"touch"})");
        start();
        run("transport.play");
        play(1);
    }
    void hand(double db, std::uint32_t what) {
        const auto* plugin = app->instanceOf({model::Kind::Fx, 1})->raw();
        const auto* control = supple::test::gainControlOf(plugin);
        REQUIRE(control);
        control->hand(plugin, db, what);
    }
};
constexpr double kTwenty = 40.0 / 72;  // -20 dB of -60..12
}  // namespace

TEST_CASE_FIXTURE(Knob, "a plug-in's knob held over a seek is written up to it") {
    const auto before = points(lane);
    hand(-20, 1);
    play(0.5);
    run("transport.seek", R"({"seconds":4})");
    hand(-20, 2);
    play(0.5);
    run("transport.stop");
    playsAs(before, 0, 1 - kEdge);
    plays(1.02, 1.48, kTwenty);
    playsAs(before, 1.54, 3.9);
}

TEST_CASE_FIXTURE(Knob, "a plug-in's knob is held on while the project is edited") {
    const auto before = points(lane);
    hand(-20, 1);
    play(0.5);
    run("track.add");
    play(0.5);
    hand(-20, 2);
    play(0.5);
    run("transport.stop");
    playsAs(before, 0, 1 - kEdge);
    plays(1.02, 1.98, kTwenty);
    playsAs(before, 2.04, 8);
}

TEST_CASE("a plug-in's knob let go just before the project is edited is let go") {
    // What a hand does is reported with the audio that has it: at once by the callback, and by the
    // renderer that much before it is heard.
    for (const bool ahead : {false, true}) {
        CAPTURE(ahead);
        Knob k(ahead);
        const double later = ahead ? 0.1 : 0;
        const auto before = k.points(k.lane);
        k.hand(-20, 1);
        k.play(0.5);
        k.hand(-30, 0);
        k.play(0.02);
        k.run("track.add");  // the move may not have been heard
        k.play(0.48);
        k.hand(0, 2 | 4);
        k.backend.run(1);  // reported, and the app has no turn before the edit
        k.run("track.add");
        k.play(1.5);
        k.run("transport.stop");
        k.playsAs(before, 0, 1 - kEdge);
        k.plays(1.03 + later, 1.47 + later, kTwenty);
        k.plays(1.53 + later, 1.97 + later, 30.0 / 72);
        k.playsAs(before, 2.04 + later, 8);
    }
}

TEST_CASE("a plug-in's knob taken and let go just before the project is edited is written") {
    for (const bool ahead : {false, true}) {
        CAPTURE(ahead);
        Knob k(ahead);
        const double later = ahead ? 0.1 : 0;
        const auto before = k.points(k.lane);
        k.hand(-20, 1);
        k.backend.run(1);
        if (ahead) REQUIRE(k.app->engine()->awaitRendered(1 << 20));
        k.hand(-20, 2);
        k.backend.run(1);
        k.run("track.add");
        k.play(1);
        k.run("transport.stop");
        CHECK(std::ranges::any_of(k.points(k.lane), [](const model::EnvPoint& p) {
            return p.value == doctest::Approx(kTwenty);
        }));
        k.playsAs(before, 0, 1 - kEdge);
        k.playsAs(before, 1.04 + later, 8);
    }
}

TEST_CASE_FIXTURE(Knob, "undo while a plug-in's knob is held forgets what was moved") {
    run("track.add");
    play(0.1);
    const auto before = points(lane);
    hand(-20, 1);
    play(0.5);
    run("history.undo");
    play(0.5);
    hand(-20, 2);  // what it reports from here on is a touch of its own
    play(0.5);
    run("transport.stop");
    playsAs(before, 0, 2);
}

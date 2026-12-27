// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Where the transport is when the tempo changes: on its beats, as the items are.
#include <doctest/doctest.h>
#include <supple/base/sleep.h>
#include <supple/engine/app.h>
#include <supple/test/result.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

#include "app_rig.h"

using namespace supple;
using namespace supple::engine;
using namespace app_test;

namespace {
constexpr int kBlock = 240;
constexpr std::array<EngineOptions, 2> kExecutors = {
    EngineOptions{.anticipative = false, .workers = 0}, EngineOptions{.workers = 2}};
using Beats = std::pair<double, double>;

struct Places : AppRig {
    DummyBackend backend{{.mode = DummyBackend::Mode::Manual, .captureFrames = 20 * 48000}};
    bool ahead = false;
    ~Places() { app->stopEngine(); }

    void start(const EngineOptions& options = kExecutors[0], std::uint32_t inputs = 0) {
        ahead = options.anticipative;
        REQUIRE(app->startEngine(
            backend, {.sampleRate = 48000, .blockSize = kBlock, .inputs = inputs}, options));
    }
    void cycles(std::int64_t left) {
        while (left > 0) {
            if (ahead) REQUIRE(app->engine()->awaitRendered(4096));
            const auto count = std::min<std::int64_t>(left, 4096 / kBlock);
            backend.run(count);
            left -= count;
        }
    }
    void play(double seconds) { cycles(std::llround(seconds * 48000 / kBlock)); }
    void tempo(double bpm) {
        run("tempo.set", R"({"points": [{"beat": 0, "bpm": )" + std::to_string(bpm) + "}]}");
    }
    double beatAt(double seconds) { return app->head().timeMap->beatAt(seconds); }
    double secondsAt(double beat) { return app->head().timeMap->secondsAt(beat); }
    Beats beats(const char* range) {
        const auto info = run("transport.get");
        const json::Value& r = *info.find(range);
        return {beatAt(r.find("start_seconds")->asDouble()),
                beatAt(r.find("end_seconds")->asDouble())};
    }
    double beat() { return run("transport.get")["beat"].asDouble(); }
    void on(const Beats& now, double from, double to) {
        CHECK(now.first == doctest::Approx(from).epsilon(1e-9));
        CHECK(now.second == doctest::Approx(to).epsilon(1e-9));
    }
    // A sine that plays each beat's first half second at most: `notation` on a track.
    void sine(const char* notation) {
        run("track.add", R"({"name": "Keys"})");
        run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.sine"})");
        run("item.add",
            std::string(R"({"track": "tr_1", "bar": 1, "notation": ")") + notation + "\"}");
    }
    // Another tempo that waits for audio to be stretched, and is not heard meanwhile: only the
    // app's tick brings it in.
    void waitingTempo(double bpm) {
        audio::AudioData sound;
        sound.sampleRate = 48000;
        sound.channels = {std::vector<float>(48000 * 4, .1f)};
        const auto file = root.path / "loop.wav";
        REQUIRE(audio::writeWav(file, sound));
        auto item = j(R"({"position": 0})");
        item["track"] = run("track.add", R"({"name": "Loop"})")["track"];
        item["audio_file"] = file.string();
        run("item.add", item);
        while (app->preparingAudio()) {
            app->tick();
            supple::sleepFor(std::chrono::milliseconds(1));
        }
        stretched(bpm);
    }
    void stretched(double bpm) {
        run("tempo.set",
            R"({"audio": "stretch", "points": [{"beat": 0, "bpm": )" + std::to_string(bpm) + "}]}");
        REQUIRE(app->preparingAudio());
    }
    // ... until the tick that brings it in, in which nothing plays.
    void audioArrives() {
        while (app->preparingAudio()) {
            app->tick();
            supple::sleepFor(std::chrono::milliseconds(1));
        }
    }
    static bool is(const json::Value& state, const char* what) {
        const json::Value* value = state.find(what);
        return value && value->asBool();
    }
    bool is(const char* what) { return is(run("transport.get"), what); }
    // tr_1 armed for the device's input.
    void arm(const EngineOptions& options) {
        run("track.add", R"({"name": "Vocal"})");
        run("track.set", R"({"track": "tr_1", "armed": true, "record_input": [1]})");
        start(options, 1);
    }
    // ... at beat 8 of a song at 120, and a new tempo that waits; `plays` for a second by then.
    void vocal(const EngineOptions& options, bool plays, double bpm = 60) {
        arm(options);
        run("transport.seek", plays ? R"({"beat": 6})" : R"({"beat": 8})");
        if (plays) run("transport.play");
        if (plays) play(1);
        waitingTempo(bpm);
        CHECK(beat() == doctest::Approx(8));
    }
    std::vector<std::string> errors() {
        std::vector<std::string> codes;
        for (const auto& [topic, payload] : app->takeEvents())
            if (topic == "record.error") codes.push_back(payload.find("code")->asString());
        return codes;
    }
    // The only take on tr_1.
    void took(double from, double beats) {
        REQUIRE(taken().size() == 1);
        CHECK(taken()[0].position == doctest::Approx(from).epsilon(1e-3));
        CHECK(taken()[0].length == doctest::Approx(beats).epsilon(1e-2));
    }
    std::vector<model::Item> taken() const {
        std::vector<model::Item> all;
        for (const auto& e : app->head().items)
            if (e.value->track == model::Id{model::Kind::Track, 1}) all.push_back(*e.value);
        return all;
    }
    // The frames at which the output rises from silence that lasted 2000 frames.
    std::vector<std::int64_t> onsets(std::int64_t from = 0) const {
        const auto& out = backend.capture().channels[0];
        std::vector<std::int64_t> all;
        std::int64_t quiet = 2000;
        for (auto i = static_cast<std::size_t>(from); i < out.size(); ++i) {
            if (std::fabs(out[i]) < 1e-5f) {
                ++quiet;
                continue;
            }
            if (quiet >= 2000) all.push_back(static_cast<std::int64_t>(i));
            quiet = 0;
        }
        return all;
    }
};
}  // namespace

TEST_CASE_FIXTURE(Places, "tempo: loop, punch and position keep their beats while stopped") {
    run("transport.loop", R"({"start_bar": 5, "end_bar": 9})");
    run("transport.punch", R"({"start_bar": 3, "end_bar": 4})");
    SUBCASE("with the engine") {
        start();
        run("transport.seek", R"({"beat": 18.5})");
    }
    SUBCASE("without it") { run("transport.seek", R"({"beat": 18.5})"); }
    const auto still = [&] {
        on(beats("loop"), 16, 32);
        on(beats("punch"), 8, 12);
        CHECK(beat() == doctest::Approx(18.5).epsilon(1e-6));
        CHECK(app->transport().loop().enabled);
    };
    tempo(100);
    still();
    CHECK(app->transport().loop().start == doctest::Approx(9.6));
    // A point before the loop, and one inside it.
    run("tempo.set", R"({"points": [{"beat": 0, "bpm": 100}, {"beat": 6, "bpm": 140}]})");
    still();
    run("tempo.set", R"({"points": [{"beat": 0, "bpm": 100}, {"beat": 6, "bpm": 140, "ramp": true},
                                    {"beat": 20, "bpm": 71}]})");
    still();
    for (int i = 0; i < 3; ++i) run("history.undo");
    still();
    CHECK(app->transport().loop().start == doctest::Approx(8));
    run("history.redo");
    still();
}

TEST_CASE_FIXTURE(Places, "the position is moved without an engine, and the next one takes it") {
    CHECK(run("transport.get")["seconds"].asDouble() == 0);
    auto at = run("transport.seek", R"({"bar": 3})");
    CHECK(at["seconds"].asDouble() == 4);
    CHECK(at["beat"].asDouble() == 8);
    CHECK(at["sample"].asInt() == 4 * 48000);
    CHECK_FALSE(at["playing"].asBool());
    CHECK(refusal("transport.play", "{}").code == "engine.stopped");
    tempo(60);
    CHECK(beat() == 8);
    start();
    CHECK(run("transport.get")["seconds"].asDouble() == 8);
    CHECK(app->engine()->transport().sample == 8 * 48000);
    SUBCASE("switched off while it plays, one stops as Stop does") {
        run("transport.play");
        play(.5);
        CHECK(beat() == doctest::Approx(8.5).epsilon(1e-3));
        app->stopEngine();
        CHECK(beat() == 8);
        run("transport.seek", R"({"beat": 2})");
        CHECK(beat() == 2);
        start(kExecutors[1]);
        CHECK(run("transport.get")["seconds"].asDouble() == 2);
        run("transport.play");
        play(.5);
        CHECK(run("transport.stop")["seconds"].asDouble() == 2);
    }
    SUBCASE("switched off while it stands, it stands there") {
        run("transport.play");
        play(.5);
        run("transport.pause");
        cycles(1);  // the device takes it
        app->stopEngine();
        CHECK(beat() == doctest::Approx(8.5).epsilon(1e-3));
    }
    SUBCASE("another song is at its start") {
        REQUIRE(app->newProject(model::Project::linear()));
        CHECK(run("transport.get")["seconds"].asDouble() == 0);
        app->stopEngine();
        CHECK(run("transport.get")["seconds"].asDouble() == 0);
    }
}

TEST_CASE_FIXTURE(Places, "tempo: a branch of another tempo has the places on the same beats") {
    start();
    run("transport.loop", R"({"start_bar": 2, "end_bar": 3})");
    run("transport.seek", R"({"beat": 5})");
    run("branch.create", R"({"name": "fast"})");
    run("branch.switch", R"({"name": "fast"})");
    tempo(174);
    run("branch.switch", R"({"name": "main"})");
    on(beats("loop"), 4, 8);
    CHECK(beat() == doctest::Approx(5));
    CHECK(app->transport().loop().start == doctest::Approx(2));
    run("branch.switch", R"({"name": "fast"})");
    on(beats("loop"), 4, 8);
    CHECK(beat() == doctest::Approx(5));
    CHECK(app->transport().loop().start == doctest::Approx(4 * 60. / 174));
}

TEST_CASE_FIXTURE(Places, "tempo: many edits leave the places where they were, to the bit") {
    start();
    run("transport.loop", R"({"start_seconds": 1.2345678, "end_seconds": 7.1234567})");
    const auto before = app->transport().loop();
    for (int i = 0; i < 200; ++i) tempo(61.3 + 1.7 * i);
    tempo(120);
    const auto after = app->transport().loop();
    CHECK(after.start == doctest::Approx(before.start).epsilon(1e-14));
    CHECK(after.end == doctest::Approx(before.end).epsilon(1e-14));
}

TEST_CASE_FIXTURE(Places, "tempo: a project in seconds keeps its places in seconds") {
    run("project.set", R"({"timebase": "time"})");
    start();
    run("transport.loop", R"({"start_bar": 2, "end_bar": 4})");
    run("transport.punch", R"({"start_bar": 2, "end_bar": 3})");
    run("transport.seek", R"({"seconds": 3})");
    tempo(90);
    const auto info = run("transport.get");
    CHECK(info.find("seconds")->asDouble() == 3);
    CHECK(app->transport().loop().start == 2);
    CHECK(app->transport().loop().end == 6);
    CHECK(app->transport().punch().end == 4);
    // Once the project is in beats, the places are too, from where they were.
    run("project.set", R"({"timebase": "beats"})");
    CHECK(app->transport().loop().start == 2);
    tempo(120);
    CHECK(app->transport().loop().start == doctest::Approx(1.5));
    CHECK(run("transport.get")["seconds"].asDouble() == doctest::Approx(2.25));
}

TEST_CASE("tempo: a loop that plays goes on at its beat and repeats on its bars" *
          doctest::description("rt")) {
    for (const auto& options : kExecutors) {
        INFO("anticipative " << options.anticipative);
        for (const double bpm : {100., 160.}) {
            CAPTURE(bpm);
            Places f;
            // One note on each bar's first beat, for a sixteenth.
            f.sine(
                "voice bass; 1: C4:s r:s r:e r:q r:h | C4:s r:s r:e r:q r:h"
                " | C4:s r:s r:e r:q r:h");
            f.start(options);
            f.run("transport.loop", R"({"start_bar": 2, "end_bar": 3})");
            f.run("transport.seek", R"({"bar": 2})");
            f.run("transport.play");
            f.play(1);  // half the bar
            const auto edited = f.backend.cycles() * kBlock;
            f.tempo(bpm);
            f.play(6);
            f.on(f.beats("loop"), 4, 8);
            const auto info = f.run("transport.get");
            CHECK(info.find("playing")->asBool());
            CHECK(info.find("beat")->asDouble() >= 4);
            CHECK(info.find("beat")->asDouble() < 8);
            f.app->stopEngine();
            CHECK(f.app->engine() == nullptr);
            // The bar's second half at the new tempo, then whole bars. What was rendered ahead of
            // the edit goes out before it is heard.
            const auto onsets = f.onsets(edited);
            const double bar = 4 * 60 / bpm * 48000;
            REQUIRE(onsets.size() >= 2);
            CHECK(static_cast<double>(onsets[0] - edited) == doctest::Approx(bar / 2).epsilon(.03));
            for (std::size_t i = 1; i < onsets.size(); ++i)
                CHECK(std::fabs(static_cast<double>(onsets[i] - onsets[i - 1]) - bar) <= 1);
        }
    }
}

TEST_CASE_FIXTURE(Places, "tempo: stop returns to the bar that play began on") {
    start();
    run("transport.seek", R"({"beat": 6})");
    run("transport.play");
    play(1);
    tempo(75);
    CHECK(beat() == doctest::Approx(8).epsilon(1e-3));
    play(1);
    CHECK(beat() == doctest::Approx(8 + 75. / 60).epsilon(1e-3));
    const auto stopped = run("transport.stop");
    CHECK(stopped.find("beat")->asDouble() == doctest::Approx(6).epsilon(1e-6));
    CHECK(stopped.find("seconds")->asDouble() == doctest::Approx(4.8).epsilon(1e-6));
}

TEST_CASE_FIXTURE(Places, "tempo: at another playrate the song goes on at its beat too") {
    for (const bool preserve : {false, true}) {
        CAPTURE(preserve);
        for (const auto& options : kExecutors) {
            INFO("anticipative " << options.anticipative);
            Places f;
            f.sine("voice bass; 1: C4:w | C4:w | C4:w");
            f.run("transport.playrate.set", std::string(R"({"rate": 1.25, "preserve_pitch": )") +
                                                (preserve ? "true}" : "false}"));
            f.start(options);
            f.run("transport.loop", R"({"start_bar": 2, "end_bar": 4})");
            f.run("transport.seek", R"({"bar": 2})");
            f.run("transport.play");
            f.play(1.6);  // two seconds of the song, a bar
            CHECK(f.beat() == doctest::Approx(8).epsilon(.02));
            f.tempo(60);
            CHECK(f.beat() == doctest::Approx(8).epsilon(.02));
            f.play(1.6);  // two beats
            CHECK(f.beat() == doctest::Approx(10).epsilon(.02));
            f.play(3.2);  // round, 10 beats and 4 more are 6
            CHECK(f.beat() == doctest::Approx(6).epsilon(.05));
        }
    }
}

TEST_CASE_FIXTURE(Places, "tempo: inside the step that sets it the song is on its beat already") {
    start();
    run("transport.seek", R"({"beat": 2})");
    const auto steps = run("batch", R"({"steps": [
        {"command": "tempo.set", "args": {"points": [{"beat": 0, "bpm": 60}]}},
        {"command": "transport.get", "args": {}}]})");
    const json::Value& inside = steps.find("results")->at(1);
    CHECK(inside.find("beat")->asDouble() == doctest::Approx(2));
    CHECK(inside.find("seconds")->asDouble() == doctest::Approx(2));
    CHECK(run("transport.get")["seconds"].asDouble() == doctest::Approx(2));
}

TEST_CASE_FIXTURE(Places, "tempo: a punch-in after a tempo change is trimmed on its bars") {
    run("track.add", R"({"name": "Vocal"})");
    run("track.set", R"({"track": "tr_1", "armed": true, "record_input": [1]})");
    REQUIRE(app->startEngine(backend, {.sampleRate = 48000, .blockSize = kBlock, .inputs = 1},
                             kExecutors[0]));
    run("transport.punch", R"({"start_beat": 1, "end_beat": 2})");
    tempo(240);
    run("transport.record");
    play(1);
    run("transport.stop");
    REQUIRE(app->head().items.size() == 1);
    const model::Item& item = *(*app->head().items.begin()).value;
    CHECK(item.position == doctest::Approx(1).epsilon(1e-3));
    CHECK(item.length == doctest::Approx(1).epsilon(1e-3));
}

TEST_CASE_FIXTURE(Places, "tempo: the places move once a recording has ended") {
    run("track.add", R"({"name": "Vocal"})");
    run("track.set", R"({"track": "tr_1", "armed": true, "record_input": [1]})");
    REQUIRE(app->startEngine(backend, {.sampleRate = 48000, .blockSize = kBlock, .inputs = 1},
                             kExecutors[0]));
    run("transport.punch", R"({"start_beat": 1, "end_beat": 2})");
    run("transport.record");
    play(.25);
    tempo(60);
    CHECK(app->transport().punch().start == .5);  // what is recorded lies in seconds
    CHECK(run("transport.get")["seconds"].asDouble() == doctest::Approx(.25));
    play(1);
    run("transport.stop");
    CHECK(app->transport().punch().start == doctest::Approx(1));
    CHECK(app->transport().punch().end == doctest::Approx(2));
    REQUIRE(app->head().items.size() == 1);
}

TEST_CASE_FIXTURE(Places, "tempo: a written pass goes on at the beat it had reached") {
    run("track.add");
    run("env.add", R"({"track": "tr_1", "param": "volume",
                       "points": [{"beat": 0, "value": -6}, {"beat": 16, "value": -6}]})");
    run("env.set", R"({"env": "en_1", "mode": "write"})");
    start();
    run("track.set", R"({"track": "tr_1", "volume_db": -20})");
    run("transport.seek", R"({"beat": 2})");
    run("transport.play");
    play(1);  // two beats
    tempo(60);
    play(1);  // and one
    run("transport.stop");
    const auto& env = *app->head().envelopes.find(model::Id{model::Kind::Envelope, 1});
    const auto at = [&](double beat) {
        return model::EnvCurve(env.points, *app->head().timeMap, env.timebase).at(beat, 99);
    };
    CHECK(at(1.9) == doctest::Approx(-6));
    for (const double beat : {2.1, 3.9, 4.1, 4.9}) {
        CAPTURE(beat);
        CHECK(at(beat) == doctest::Approx(-20));
    }
    // It ends where it was stopped; the next point is the lane's own.
    REQUIRE(env.points.size() >= 2);
    CHECK(env.points.rbegin()[1].pos == doctest::Approx(5).epsilon(1e-3));
    CHECK(env.points.back().pos == 16);
}

TEST_CASE_FIXTURE(Places, "tempo: a pass is written on the beats heard while a new one waits") {
    run("track.add");
    run("env.add", R"({"track": "tr_1", "param": "volume",
                       "points": [{"beat": 0, "value": -6}, {"beat": 64, "value": -6}]})");
    start();
    run("transport.seek", R"({"beat": 8})");
    const auto& points = [&]() -> const std::vector<model::EnvPoint>& {
        return app->head().envelopes.find(model::Id{model::Kind::Envelope, 1})->points;
    };
    const auto at = [&](double beat) {
        return model::EnvCurve(points(), *app->head().timeMap, model::Timebase::Beats).at(beat, 99);
    };
    const auto writes = [&](double from, double to, double value) {
        CAPTURE(value);
        CHECK(at(from - .01) == doctest::Approx(-6));
        for (int i = 0; i <= 20; ++i) {
            const double beat = from + .01 + (to - from - .02) * i / 20;
            CAPTURE(beat);
            CHECK(at(beat) == doctest::Approx(value));
        }
    };
    SUBCASE("write mode") {
        run("track.set", R"({"track": "tr_1", "volume_db": -20})");
        run("env.set", R"({"env": "en_1", "mode": "write"})");
        run("transport.play");
        play(1);
        waitingTempo(60);
        play(1);
        REQUIRE(app->preparingAudio());
        CHECK(beat() == doctest::Approx(12));
        SUBCASE("a stop") {
            run("transport.stop");
            CHECK(at(12.1) == doctest::Approx(-6));
        }
        SUBCASE("a seek") {
            run("transport.seek", R"({"beat": 20})");
            CHECK(at(12.1) == doctest::Approx(-6));
            CHECK(beat() == doctest::Approx(20));
            play(1);
            run("transport.stop");
            CHECK(at(19.9) == doctest::Approx(-6));
            CHECK(at(20.1) == doctest::Approx(-20));
            CHECK(at(21.9) == doctest::Approx(-20));
            CHECK(at(22.1) == doctest::Approx(-6));
        }
        SUBCASE("the new tempo comes in") {
            while (app->preparingAudio()) {
                app->tick();
                supple::sleepFor(std::chrono::milliseconds(1));
            }
            CHECK(beat() == doctest::Approx(12));
            play(1);
            CHECK(beat() == doctest::Approx(13));
            run("transport.stop");
            writes(8, 13, -20);
            CHECK(at(13.1) == doctest::Approx(-6));
        }
        writes(8, 12, -20);
    }
    SUBCASE("a fader moved meanwhile") {
        run("env.set", R"({"env": "en_1", "mode": "latch"})");
        run("transport.play");
        play(1);
        waitingTempo(60);
        play(1);
        run("track.set", R"({"track": "tr_1", "volume_db": -20})");
        play(.5);
        run("track.set", R"({"track": "tr_1", "volume_db": -30})");
        play(.5);
        REQUIRE(app->preparingAudio());
        run("transport.stop");
        writes(12, 12.9, -20);
        CHECK(at(13.05) == doctest::Approx(-30));
        CHECK(at(13.95) == doctest::Approx(-30));
        CHECK(at(14.1) == doctest::Approx(-6));
    }
    SUBCASE("a pass that begins meanwhile, over the loop's end") {
        run("track.set", R"({"track": "tr_1", "volume_db": -20})");
        run("env.set", R"({"env": "en_1", "mode": "write"})");
        run("transport.loop", R"({"start_beat": 8, "end_beat": 12})");
        waitingTempo(60);
        run("transport.seek", R"({"beat": 10})");
        run("transport.play");
        play(1.5);
        app->automation().service();
        REQUIRE(app->preparingAudio());
        CHECK(beat() == doctest::Approx(9));
        run("transport.stop");
        writes(8, 9, -20);
        CHECK(at(9.5) == doctest::Approx(-6));
        CHECK(at(10.1) == doctest::Approx(-20));
        CHECK(at(11.9) == doctest::Approx(-20));
        CHECK(at(12.1) == doctest::Approx(-6));
    }
}

TEST_CASE_FIXTURE(Places, "tempo: levels at the playhead are those heard while a new one waits") {
    run("track.add");
    run("env.add", R"({"track": "tr_1", "param": "volume",
                       "points": [{"beat": 0, "value": 0, "shape": "square"},
                                  {"beat": 6, "value": -12, "shape": "square"}]})");
    start();
    run("transport.seek", R"({"beat": 8})");
    waitingTempo(60);
    CHECK(app->transport().position() == doctest::Approx(8));
    CHECK(run("transport.get")["seconds"].asDouble() == doctest::Approx(8));
    for (const json::Value& track :
         {run("track.describe", R"({"track": "tr_1"})"), run("track.list").find("tracks")->at(1)}) {
        CHECK(track.find("effective_volume_db")->asDouble() == doctest::Approx(-12));
        CHECK(track.find("at")->asDouble() == doctest::Approx(8));
    }
}

TEST_CASE("tempo: a recording asked for while a new one waits lies where the song stood") {
    for (const auto& options : kExecutors) {
        INFO("anticipative " << options.anticipative);
        Places f;
        f.vocal(options, false);
        const auto version = f.app->head().version;
        const auto asked = f.run("transport.record");
        CHECK(f.is(asked, "recording"));
        CHECK(f.is(asked, "waiting_for_audio"));
        CHECK_FALSE(f.is(asked, "playing"));
        CHECK(asked.find("beat")->asDouble() == doctest::Approx(8));
        CHECK(f.refusal("transport.record", "{}").code == "record.running");
        f.play(.1);
        CHECK(f.beat() == doctest::Approx(8));
        f.audioArrives();
        CHECK(f.is("recording"));
        CHECK_FALSE(f.is("waiting_for_audio"));
        CHECK(f.beat() == doctest::Approx(8));
        f.play(1);
        CHECK(f.beat() == doctest::Approx(9).epsilon(1e-3));
        const auto stopped = f.run("transport.stop");
        CHECK(stopped.find("recorded")->size() == 1);
        CHECK(stopped.find("beat")->asDouble() == doctest::Approx(8));
        f.took(8, 1);
        CHECK(f.app->head().version == version + 1);
        CHECK(f.errors().empty());
    }
}

TEST_CASE("tempo: a recording punched in while a new one waits begins as the song plays in it") {
    for (const auto& options : kExecutors) {
        INFO("anticipative " << options.anticipative);
        Places f;
        f.vocal(options, true);
        const auto asked = f.run("transport.record");
        CHECK(f.is(asked, "waiting_for_audio"));
        CHECK(f.is(asked, "playing"));
        f.play(.5);  // in the old tempo still
        CHECK(f.beat() == doctest::Approx(9));
        f.audioArrives();
        CHECK(f.is("playing"));
        CHECK_FALSE(f.is("waiting_for_audio"));
        CHECK(f.beat() == doctest::Approx(9).epsilon(1e-3));
        f.play(2);
        CHECK(f.run("transport.record.stop").find("recorded")->size() == 1);
        CHECK(f.is("playing"));
        CHECK(f.beat() == doctest::Approx(11).epsilon(1e-3));
        f.took(9, 2);
        CHECK(f.run("transport.stop").find("beat")->asDouble() == doctest::Approx(6));
    }
}

TEST_CASE("tempo: a recording that waits for a new one is given up without a trace") {
    for (const auto& options : kExecutors)
        for (const bool plays : {false, true})
            for (const std::string how :
                 {"transport.stop", "transport.pause", "transport.record.stop", "engine.stop"}) {
                INFO("anticipative " << options.anticipative);
                CAPTURE(plays);
                CAPTURE(how);
                Places f;
                f.vocal(options, plays);
                const auto version = f.app->head().version;
                CHECK(f.is(f.run("transport.record"), "waiting_for_audio"));
                const auto end = f.run(how);
                if (const auto* recorded = end.find("recorded")) CHECK(recorded->size() == 0);
                if (how != "engine.stop") f.cycles(1);
                CHECK(f.is("playing") == (plays && how == "transport.record.stop"));
                CHECK_FALSE(f.is("recording"));
                CHECK_FALSE(f.is("waiting_for_audio"));
                f.audioArrives();
                CHECK_FALSE(f.is("recording"));
                CHECK(f.app->head().version == version);
                CHECK(f.errors().empty());
            }
}

TEST_CASE("tempo: a recording that waits begins at once when the change is undone") {
    for (const auto& options : kExecutors) {
        INFO("anticipative " << options.anticipative);
        Places f;
        f.vocal(options, false);
        CHECK(f.is(f.run("transport.record"), "waiting_for_audio"));
        f.run("transport.seek", R"({"beat": 4})");
        CHECK(f.beat() == doctest::Approx(4));
        f.run("history.undo");
        f.app->tick();
        CHECK(f.is("recording"));
        CHECK_FALSE(f.is("waiting_for_audio"));
        f.play(1);
        f.run("transport.stop");
        f.took(4, 2);
    }
}

TEST_CASE("tempo: a recording with nothing armed is refused, also while a new one waits") {
    Places f;
    f.vocal(kExecutors[0], false);
    f.run("track.set", R"({"track": "tr_1", "armed": false})");
    CHECK(f.refusal("transport.record", "{}").code == "record.nothing_armed");
    CHECK_FALSE(f.is("recording"));
    f.run("track.set", R"({"track": "tr_1", "armed": true})");
    CHECK(f.is(f.run("transport.record"), "waiting_for_audio"));
    f.run("track.set", R"({"track": "tr_1", "armed": false})");
    f.audioArrives();
    CHECK_FALSE(f.is("recording"));
    CHECK_FALSE(f.is("playing"));
    CHECK(f.errors() == std::vector<std::string>{"record.nothing_armed"});
}

TEST_CASE("tempo: a recording that waits begins after its count-in, which is in the new one") {
    for (const auto& options : kExecutors) {
        INFO("anticipative " << options.anticipative);
        Places f;
        f.vocal(options, false);
        f.run("transport.metronome", R"({"count_in_bars": 1})");
        CHECK_FALSE(f.is(f.run("transport.record"), "counting_in"));
        f.audioArrives();
        CHECK(f.is("counting_in"));
        f.play(3.9);
        CHECK(f.is("counting_in"));
        CHECK(f.beat() == doctest::Approx(8));
        f.play(1.1);
        CHECK_FALSE(f.is("counting_in"));
        CHECK(f.beat() == doctest::Approx(9).epsilon(1e-3));
        f.run("transport.stop");
        f.took(8, 1);
    }
}

TEST_CASE("tempo: one that changes in the count-in of a recording has it counted in anew") {
    for (const auto& options : kExecutors)
        for (const bool waits : {false, true}) {
            INFO("anticipative " << options.anticipative);
            CAPTURE(waits);
            Places f;
            if (waits) {
                f.vocal(options, false, 100);
                f.audioArrives();
            } else {
                f.arm(options);
                f.tempo(100);
                f.run("transport.seek", R"({"beat": 8})");
            }
            f.run("transport.metronome", R"({"count_in_bars": 1})");
            f.run("transport.record");
            f.play(1);  // of 2.4
            CHECK(f.is("counting_in"));
            CHECK(f.beat() == doctest::Approx(8));
            if (waits)
                f.stretched(60);
            else
                f.tempo(60);
            f.app->tick();
            CHECK(f.beat() == doctest::Approx(8));
            CHECK(f.is("recording"));
            if (waits) f.audioArrives();
            CHECK(f.is("counting_in"));
            f.play(3.9);
            CHECK(f.is("counting_in"));
            f.play(1.1);
            CHECK_FALSE(f.is("counting_in"));
            CHECK(f.beat() == doctest::Approx(9).epsilon(1e-3));
            f.run("transport.stop");
            f.took(8, 1);
            CHECK(f.errors().empty());
        }
}

TEST_CASE("tempo: a recording that waits has its punch range and its loop on their beats") {
    for (const auto& options : kExecutors)
        for (const bool loops : {false, true}) {
            INFO("anticipative " << options.anticipative);
            CAPTURE(loops);
            Places f;
            if (loops)
                f.run("transport.loop", R"({"start_beat": 8, "end_beat": 10})");
            else
                f.run("transport.punch", R"({"start_beat": 9, "end_beat": 10})");
            f.vocal(options, false);
            f.run("transport.record");
            f.audioArrives();
            f.play(4);
            f.run("transport.stop");
            f.took(loops ? 8 : 9, loops ? 2 : 1);
            CHECK(f.taken()[0].takes.size() == (loops ? 2 : 1));
        }
}

TEST_CASE("tempo: what is written with a recording that waits lies on the same beats") {
    for (const auto& options : kExecutors) {
        INFO("anticipative " << options.anticipative);
        Places f;
        f.vocal(options, false);
        f.run("env.add", R"({"track": "tr_1", "param": "volume",
                             "points": [{"beat": 0, "value": -6}, {"beat": 64, "value": -6}]})");
        f.run("track.set", R"({"track": "tr_1", "volume_db": -20})");
        f.run("env.set", R"({"env": "en_1", "mode": "write"})");
        REQUIRE(f.app->preparingAudio());
        f.run("transport.record");
        f.audioArrives();
        f.play(1);
        f.run("transport.stop");
        const auto& env = *f.app->head().envelopes.find(model::Id{model::Kind::Envelope, 1});
        const auto at = [&](double beat) {
            return model::EnvCurve(env.points, *f.app->head().timeMap, env.timebase).at(beat, 99);
        };
        CHECK(at(7.9) == doctest::Approx(-6));
        CHECK(at(8.1) == doctest::Approx(-20));
        CHECK(at(8.9) == doctest::Approx(-20));
        CHECK(at(9.1) == doctest::Approx(-6));
        f.took(8, 1);
    }
}

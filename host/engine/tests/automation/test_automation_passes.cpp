// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Automation recorded while the transport plays, over the bus and from plug-in editors.
#include <doctest/doctest.h>
#include <supple/engine/app.h>
#include <supple/params/params.h>
#include <supple/test/result.h>
#include <supple/test/wait.h>

#include <cmath>
#include <filesystem>

#include "../../../clap-host/tests/gain_control.h"
#include "app_rig.h"
#include "engine_test_access.h"

using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;
namespace fs = std::filesystem;
using namespace app_test;

namespace {
// The test gain's control extension (gain_control.h).
const supple::test::GainControl* gainControl(const clap_plugin_t* plugin) {
    const auto* control = supple::test::gainControlOf(plugin);
    REQUIRE(control);
    return control;
}
// A macro at 100 % (no glide: its first reading is the whole offset) routed
// into `target` with `depth`, the engine run until the offset arrives. The
// commands build the macro on tr_1's pan; the route goes straight into the
// model, as a route through an envelope a command could not make.
model::Id macroInto(EngineApp& app, cmd::Dispatcher& bus, DummyBackend& backend,
                    model::EnvTarget target, double depth) {
    const auto run = [&](const char* command, const json::Value& args) {
        return requireValue(bus.execute({command, args, kTest}));
    };
    const json::Value made =
        run("modulate", j(R"({"target":{"track":"tr_1","param":"pan"},"source":"macro"})"));
    auto knob = json::Value::object(
        {{"module", made.find("module")->asString()}, {"params", json::Value::object()}});
    knob["params"][made.find("knob")->asString()] = 100.0;
    knob["params"]["smooth"] = 0.0;
    run("module.set", knob);
    const model::Modulation& pan =
        *app.head().modulations.find(*model::Id::parse(made.find("modulation")->asString()));
    auto routing = requireValue(app.beginTransaction(kTest, "Route into the envelope"));
    model::Modulation into;
    into.source = pan.source;
    into.target = std::move(target);
    into.depth = depth;
    const model::Id route = app.txn().create(into);
    REQUIRE(app.commitTransaction(routing));
    const auto offsetNow = [&] {
        const auto offsets = app.modulationOffsets();
        const auto it = offsets.find(route);
        return it == offsets.end() ? 0.0 : it->second;
    };
    for (int i = 0; i < 200 && offsetNow() == 0.0; ++i) {
        backend.run(1);
        app.tick();
    }
    REQUIRE(app.modulationOffsets().count(route));
    return route;
}
}  // namespace

TEST_CASE_FIXTURE(AppRig,
                  "an LLM automates a plugin parameter over the bus and hears it in the render") {
    auto call = [&](std::string command, std::string_view args) {
        return d.execute({std::move(command), j(args), kTest});
    };
    auto made = call("batch", R"({"steps": [
        {"command": "track.add", "args": {"name": "Pad"}, "as": "t"},
        {"command": "fx.add", "args": {"track": "${t.track}", "plugin": "Test Sine"}},
        {"command": "fx.add", "args": {"track": "${t.track}", "plugin": "com.suppleaudio.test.gain"}, "as": "g"},
        {"command": "item.add", "args": {"track": "${t.track}", "bar": 1, "notation": "voice pad; 1: C4:w"}},
        {"command": "env.add", "args": {"fx": "${g.fx}", "param": "gain",
            "points": [{"beat": 0, "value": "0 dB", "shape": "square"}, {"beat": 2, "value": "-60 dB", "shape": "square"}]}}]})");
    REQUIRE(made);
    auto mix = requireValue(call("render.mix", R"({"name": "automated", "end_beat": 4})"));
    auto audio = requireValue(audio::readAudio(mix["path"].asString()));
    const auto& l = audio.channels[0];
    double before = 0, after = 0;
    for (std::size_t i = 40000; i < 48000; ++i) before = std::max(before, std::fabs(double(l[i])));
    for (std::size_t i = 48000; i < 90000; ++i) after = std::max(after, std::fabs(double(l[i])));
    CHECK(before > 0.05);
    CHECK(after == 0.0);  // silent from beat 2 (sample 48000), off at min

    auto listed = requireValue(call("env.list", "{}"));
    CHECK(listed["envelopes"].size() == 1);
    CHECK(listed["envelopes"].at(0).find("visible")->asBool());
    // Hiding the lane is UI state in the project; the envelope still plays.
    REQUIRE(call("env.set", R"({"env": "en_1", "visible": false})"));
    CHECK_FALSE(app->head().envelopes.find(*model::Id::parse("en_1"))->visible);
    auto hidden = requireValue(call("env.list", "{}"));
    CHECK_FALSE(hidden["envelopes"].at(0).find("visible")->asBool());
    REQUIRE(call("env.set", R"({"env": "en_1", "visible": true})"));
    REQUIRE(call("history.undo", "{}"));  // both visibility edits, so the undo below
    REQUIRE(call("history.undo", "{}"));  // still takes the batch
    // Errors say what to do.
    auto twice = requireError(call("env.add", R"({"fx": "fx_2", "param": "gain"})"));
    CHECK(twice.code == "env.exists");
    auto typo = requireError(call("env.add", R"({"fx": "fx_2", "param": "gian"})"));
    CHECK(typo.code == "env.param");
    CHECK(typo.hint.find("gain") != std::string::npos);
    auto both =
        requireError(call("env.add", R"({"fx": "fx_2", "track": "tr_1", "param": "gain"})"));
    CHECK(both.code == "env.target");
    auto badValue = requireError(
        call("env.points.set", R"({"env": "en_1", "points": [{"beat": 0, "value": "loud"}]})"));
    CHECK(badValue.path == "/args/points/0/value");
    // Undo removes the envelope with the batch.
    REQUIRE(call("history.undo", "{}"));
    CHECK(app->head().envelopes.size() == 0);
}

TEST_CASE_FIXTURE(
    AppRig,
    "automation writing: touch and latch record a strip's control while the transport plays") {
    run("track.add", R"({"name": "Lead"})");
    run("env.add", R"({"track": "tr_1", "param": "volume", "points": [{"beat": 0, "value": -6}]})");
    run("env.add", R"({"track": "tr_1", "param": "pan", "points": [{"beat": 0, "value": 0}]})");
    run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.gain"})");
    run("env.add", R"({"fx": "fx_1", "param": "gain", "points": [{"beat": 0, "value": "0 dB"}]})");
    auto points = [&](const char* env) {
        return app->head().envelopes.find(*model::Id::parse(env))->points;
    };
    // Read mode, or stopped: nothing is written. A lane of one point is a level that follows.
    run("track.set", R"({"track": "tr_1", "volume_db": -4})");
    CHECK(points("en_1").size() == 1);
    run("env.set", R"({"env": "en_1", "mode": "touch"})");
    run("env.set", R"({"env": "en_2", "mode": "latch"})");
    run("env.set", R"({"env": "en_3", "mode": "latch"})");
    run("track.set", R"({"track": "tr_1", "volume_db": -3})");  // stopped
    REQUIRE(points("en_1").size() == 1);
    CHECK(points("en_1")[0].value == -3);

    run("engine.start", R"({"backend": "dummy"})");
    run("transport.play");
    auto waitBeats = [&](double beats) {
        const double until = run("transport.get")["beat"].asDouble() + beats;
        supple::test::waitFor(
            "the song to go on", [&] { return run("transport.get")["beat"].asDouble() >= until; },
            supple::test::Nap{});
    };
    waitBeats(0.5);
    run("track.set", R"({"track": "tr_1", "volume_db": -12, "pan": -50})");
    run("fx.param.set", R"({"fx": "fx_1", "values": {"gain": "-12 dB"}})");  // text, in its unit
    waitBeats(0.5);
    run("track.set", R"({"track": "tr_1", "volume_db": -20, "pan": 40})");
    waitBeats(0.5);
    const double stopBeat = run("transport.get")["beat"].asDouble();
    run("transport.stop");

    // Touch: the hold point before the first write, each value from its move to the next one, and
    // the curve again where the transport stopped.
    const auto vol = points("en_1");
    REQUIRE(vol.size() == 7);  // the start point, hold, -12, held, -20, held, back
    CHECK(vol[1].value == doctest::Approx(-3));
    CHECK(vol[2].value == doctest::Approx(-12));
    CHECK(vol[3].value == doctest::Approx(-12));
    CHECK(vol[4].value == doctest::Approx(-20));
    CHECK(vol[5].value == doctest::Approx(-20));
    CHECK(vol[6].value == doctest::Approx(-3));
    CHECK(vol[2].pos > 0.4);
    CHECK(vol[4].pos > vol[2].pos + 0.4);
    CHECK(vol[5].pos >= stopBeat - 1e-6);
    // Latch: holds the last value to where the transport stopped, and the level again from there.
    const auto pan = points("en_2");
    REQUIRE(pan.size() == 7);
    CHECK(pan[5].value == doctest::Approx(40));
    CHECK(pan[5].pos >= stopBeat - 1e-6);
    CHECK(pan[5].pos > pan[4].pos);
    CHECK(pan[6].value == 0);
    // A plugin parameter set through fx.param.set is recorded too (in its unit).
    const auto gain = points("en_3");
    REQUIRE(gain.size() == 5);  // start, hold, -12 dB, held to the stop, back
    CHECK(gain[2].value == doctest::Approx(-12));
    CHECK(gain[3].value == doctest::Approx(-12));
    CHECK(gain[4].value == doctest::Approx(gain[1].value));
    // The stop's completion is one undo step of its own.
    auto history = run("history.list");
    CHECK(history["versions"].at(0).find("label")->asString() ==
          "Automation written");  // newest first
    run("engine.stop");
}

TEST_CASE("automation timebases govern evaluation erasure guards and stop holds") {
    for (auto timebase : {model::Timebase::Beats, model::Timebase::Time})
        for (auto mode : {model::EnvMode::Touch, model::EnvMode::Latch, model::EnvMode::Write}) {
            DummyBackend backend({.mode = DummyBackend::Mode::Manual});
            AppRig rig;
            auto& app = rig.app;
            rig.run("track.add", "{}");
            rig.run("env.add", R"({"track":"tr_1","param":"volume"})");
            const model::Id env{model::Kind::Envelope, 1};
            const double domain = timebase == model::Timebase::Time ? 1 : 2;
            auto setup = requireValue(app->beginTransaction(kTest, "Envelope clock"));
            app->txn().modify<model::Envelope>(env, [&](auto& e) {
                e.timebase = timebase;
                e.mode = mode;
                e.points = {
                    {0, -6}, {1.25 * domain, -16}, {1.75 * domain, -18}, {2.75 * domain, -21}};
            });
            REQUIRE(app->commitTransaction(setup));
            app->setFixedClock(10'000);
            REQUIRE(app->startEngine(backend, {.sampleRate = 48000, .blockSize = 480},
                                     {.anticipative = false}));
            rig.run("transport.play", "{}");
            backend.run(100);
            if (mode != model::EnvMode::Write) {
                rig.run("track.set", R"({"track":"tr_1","volume_db":-12})");
                const auto& points = app->head().envelopes.find(env)->points;
                const auto hold = std::find_if(points.begin(), points.end(), [&](const auto& p) {
                    return p.pos > .99 * domain && p.pos < domain;
                });
                CHECK(hold != points.end());
                if (hold != points.end())  // on the curve that was there
                    CHECK(hold->value == doctest::Approx(-6 - 8 * hold->pos / domain));
            }
            backend.run(50);
            if (mode != model::EnvMode::Write)
                rig.run("track.set", R"({"track":"tr_1","volume_db":-20})");
            backend.run(10);
            app->setFixedClock(10'500);
            app->tick();  // a touch ends here
            backend.run(40);
            rig.run("transport.stop", "{}");
            const auto& points = app->head().envelopes.find(env)->points;
            auto has = [&](double pos, double value) {
                return std::any_of(points.begin(), points.end(), [&](const auto& p) {
                    return std::abs(p.pos - pos) < 1e-9 && p.value == value;
                });
            };
            CHECK(has(2.75 * domain, -21));
            CHECK_FALSE(has(1.25 * domain, -16));
            if (mode == model::EnvMode::Touch) {
                CHECK(has(1.5 * domain, -20));
                CHECK(has(1.6 * domain, -20));
                CHECK_FALSE(has(2 * domain, -20));
                CHECK(has(1.75 * domain, -18));
            } else {
                CHECK_FALSE(has(1.75 * domain, -18));
                CHECK(has(2 * domain, mode == model::EnvMode::Write ? 0 : -20));
            }
            app->stopEngine();
        }
}

TEST_CASE_FIXTURE(AppRig,
                  "automation timebases preserve plugin output positions through branch replay") {
    run("track.add", "{}");
    run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.edge"})");
    const model::Id fx{model::Kind::Fx, 1}, env{model::Kind::Envelope, 1};
    // The mode first: parameter 7 is automatable only in it (env.add checks).
    setEdgeMode(*app, fx, 35);
    run("env.add", R"({"fx":"fx_1","param":"7","points":[{"beat":0,"value":0}]})");
    auto setup = requireValue(app->beginTransaction(kTest, "Timed editor output"));
    app->txn().modify<model::Envelope>(env, [](auto& e) {
        e.timebase = model::Timebase::Time;
        e.mode = model::EnvMode::Touch;
    });
    REQUIRE(app->commitTransaction(setup));
    run("branch.create", R"({"name":"timed"})");
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    startInCallback(*app, backend);
    REQUIRE(app->transport().play());
    backend.run(1);
    app->tick();
    auto* instance = app->instanceOf(fx);
    REQUIRE(instance);
    REQUIRE(instance->openEditor({nativeWindowKind(), 0x123456789abULL}, 1));
    backend.run(1);
    app->tick();
    backend.run(1);
    app->tick();
    // The gesture's last value, where the plug-in put it, and then the curve again.
    const auto written = [&] {
        const auto& points = app->head().envelopes.find(env)->points;
        REQUIRE(points.size() > 2);
        CHECK(points.back().value == 0);
        return points[points.size() - 2];
    };
    CHECK(written().value == doctest::Approx(10));
    CHECK(written().pos == doctest::Approx(128.0 / 48000));
    // The gesture's step says once what it wrote, and never as a whole envelope.
    const auto* step = app->versions().version(app->head().version);
    REQUIRE(step);
    CHECK(std::ranges::any_of(step->txn.invocations, [](const auto& invocation) {
        return invocation.command == "env.write.commit";
    }));
    CHECK(std::ranges::none_of(step->txn.invocations, [](const auto& invocation) {
        return invocation.command == "env.points.set";
    }));
    instance->closeEditor();
    app->stopEngine();
    run("branch.switch", R"({"name":"main"})");
    run("track.set", R"({"track":"tr_1","name":"Unrelated"})");
    run("branch.merge", R"({"from":"timed"})");
    CHECK(written().value == doctest::Approx(10));
    CHECK(written().pos == doctest::Approx(128.0 / 48000));
}

TEST_CASE_FIXTURE(
    AppRig, "a touch over a parameter modulated through its envelope records the hand's values") {
    // ADR-0096 sends base + offset down the lane; a write pass holds the lane from the plug-in's
    // gesture, so the plug-in plays the hand's values and they are recorded as they are, with no
    // offset taken off. The edge fixture's parameter 7 (mode 35) is automatable, not modulatable,
    // 0..1e9; its editor emits 5, then 10.
    run("track.add", "{}");
    run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.edge"})");
    const model::Id fx{model::Kind::Fx, 1}, env{model::Kind::Envelope, 1};
    // The mode first: parameter 7 is automatable only in it (env.add checks).
    setEdgeMode(*app, fx, 35);
    run("env.add", R"({"fx":"fx_1","param":"7","points":[{"beat":0,"value":0}]})");
    auto setup = requireValue(app->beginTransaction(kTest, "Touch mode"));
    app->txn().modify<model::Envelope>(env, [](auto& e) { e.mode = model::EnvMode::Touch; });
    REQUIRE(app->commitTransaction(setup));
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    startInCallback(*app, backend);
    REQUIRE(app->transport().play());
    backend.run(1);
    app->tick();
    // Depth 1e-9 of the 1e9 range: an offset of 1. The commands read the
    // fixture's parameters in its default state, where 7 is read-only.
    const model::Id route = macroInto(*app, d, backend, {fx, "7"}, 1e-9);
    CHECK(app->modulationOffsets().at(route) * 1e9 == doctest::Approx(1.0));
    auto* instance = app->instanceOf(fx);
    REQUIRE(instance);
    REQUIRE(instance->openEditor({nativeWindowKind(), 0x123456789abULL}, 1));
    for (int i = 0; i < 2; ++i) {
        backend.run(1);
        app->tick();
    }
    const auto& points = app->head().envelopes.find(env)->points;
    REQUIRE(points.size() > 2);
    CHECK(points[points.size() - 2].value == doctest::Approx(10.0));
    CHECK(points.back().value == 0);  // the knob is let go: the curve again
    for (const auto& point : points) {
        CHECK(point.value != doctest::Approx(9.0));  // nothing has the offset taken off
        CHECK(point.value != doctest::Approx(4.0));
    }
    CHECK(app->head().fx.find(fx)->params.at(7) == doctest::Approx(10.0));
    instance->closeEditor();
    app->stopEngine();
}

TEST_CASE("a touch over a moving plug-in lane records the hand's values, modulated or not") {
    // The fixed gain's gain (automatable, not modulatable) has a moving
    // envelope; with `modulated`, a macro at 100 % reaches it through that
    // envelope with depth 0.1 of its range. A hand on the editor's knob over
    // three blocks is recorded as it set it. A latch pass's hold then reaches
    // the engine until the pass ends.
    params::ParamSpec spec;  // the fixture's gain, its CLAP value normalized
    spec.type = params::Type::Float;
    spec.unit = units::Unit::dB;
    spec.min = -60;
    spec.max = 12;
    for (const bool modulated : {false, true})
        for (const char* mode : {"touch", "latch"}) {
            CAPTURE(modulated);
            CAPTURE(mode);
            DummyBackend backend({.mode = DummyBackend::Mode::Manual});
            AppRig rig;
            auto& app = rig.app;
            cmd::Dispatcher& bus = rig.d;
            rig.run("track.add", "{}");
            rig.run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.fixed-gain"})");
            rig.run(
                "env.add",
                R"({"fx":"fx_1","param":"0","points":[{"beat":0,"value":0.2},{"beat":16,"value":0.9}]})");
            rig.run("env.set", std::string(R"({"env":"en_1","mode":")") + mode + "\"}");
            const model::Id fx{model::Kind::Fx, 1}, env{model::Kind::Envelope, 1};
            startInCallback(*app, backend);
            REQUIRE(app->transport().play());
            backend.run(1);
            app->tick();
            if (modulated) {
                const model::Id route = macroInto(*app, bus, backend, {fx, "0"}, 0.1);
                CHECK(app->modulationOffsets().at(route) == doctest::Approx(0.1));
            }
            auto* instance = app->instanceOf(fx);
            REQUIRE(instance);
            const auto* plugin = instance->raw();
            const auto* control = gainControl(plugin);
            const std::vector<std::pair<double, std::uint32_t>> moves{{-20, 1}, {-15, 0}, {-10, 2}};
            for (const auto& [db, what] : moves) {
                control->hand(plugin, db, what);
                backend.run(1);
                app->tick();
            }
            app->tick();
            for (const auto& [topic, payload] : app->takeEvents())
                if (topic == "engine.error") MESSAGE(json::writeCompact(payload));
            const auto& points = app->head().envelopes.find(env)->points;
            for (const auto& [db, what] : moves) {
                const double hand = params::toClap(spec, db);
                CAPTURE(db);
                CHECK(std::any_of(points.begin(), points.end(), [&](const model::EnvPoint& p) {
                    return p.value == doctest::Approx(hand);
                }));
                CHECK_FALSE(
                    std::any_of(points.begin(), points.end(), [&](const model::EnvPoint& p) {
                        return p.value == doctest::Approx(hand - 0.1);
                    }));
            }
            CHECK(app->head().fx.find(fx)->params.at(0) ==
                  doctest::Approx(params::toClap(spec, -10)));
            const auto& holds = app->engine()->writeHolds();
            const bool heldByPass =
                std::find(holds.begin(), holds.end(), model::EnvTarget{fx, "0"}) != holds.end();
            CHECK(heldByPass == (std::string(mode) == "latch"));  // a touch let go at its end
            REQUIRE(app->transport().pause());
            CHECK(app->engine()->writeHolds().empty());
            app->stopEngine();
        }
}

// An envelope named by id on a semantic plug-in is stored by its key, so every lookup by
// parameter finds it: a write pass from
// fx.param.set, the plug-in window's gestures and the lane they hold.
TEST_CASE("an envelope added by id on a semantic plug-in is stored by its key and recorded into") {
    for (const bool byGesture : {false, true}) {
        CAPTURE(byGesture);
        DummyBackend backend({.mode = DummyBackend::Mode::Manual});
        AppRig rig;
        auto& app = rig.app;
        cmd::Dispatcher& bus = rig.d;
        rig.run("track.add", "{}");
        rig.run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.gain"})");
        // The gain's id is 0; its plain values are the plug-in's CLAP range.
        const model::FxInstance& fxModel = *app->head().fx.find({model::Kind::Fx, 1});
        const auto list = requireValue(app->fx().params(fxModel));
        const auto gain =
            std::find_if(list.begin(), list.end(), [](const auto& p) { return p.id == 0; });
        REQUIRE(gain != list.end());
        const double plain = gain->min + 0.5 * (gain->max - gain->min);
        json::Value add = j(R"({"fx":"fx_1","param":"0"})");
        add["points"] = json::Value::array();
        for (const double beat : {0.0, 16.0}) {
            auto pt = json::Value::object({{"beat", beat}, {"value", plain}});
            add["points"].asArray().push_back(std::move(pt));
        }
        auto added = requireValue(bus.execute({"env.add", add, kTest}));
        CHECK(added.find("param")->asString() == "gain");
        REQUIRE(added.find("converted"));
        CHECK(added.find("converted")->asBool());
        const model::Id fx{model::Kind::Fx, 1}, env{model::Kind::Envelope, 1};
        const model::Envelope& stored = *app->head().envelopes.find(env);
        CHECK(stored.target.param == "gain");
        // The plain midpoint, converted to the key's dB.
        auto described = requireValue(app->fx().schema(fxModel));
        REQUIRE(described.isObject());
        auto spec =
            requireValue(params::fromDescription("gain", *described.find("params")->find("gain")));
        CHECK(stored.points.at(0).value == doctest::Approx(params::fromClap(spec->spec, plain)));
        // Named again by key or by name: the same parameter.
        auto again =
            requireError(bus.execute({"env.add", j(R"({"fx":"fx_1","param":"Gain"})"), kTest}));
        CHECK(again.code == "env.exists");
        rig.run("env.set", R"({"env":"en_1","mode":"latch"})");
        startInCallback(*app, backend);
        REQUIRE(app->transport().play());
        backend.run(1);
        app->tick();
        const std::size_t before = app->head().envelopes.find(env)->points.size();
        const std::vector<double> moves{-20, -15, -10};
        for (const double db : moves) {
            if (byGesture) {
                auto* live = app->instanceOf(fx);
                REQUIRE(live);
                const auto* plugin = live->raw();
                const auto* control = gainControl(plugin);
                // Begun on the first move, ended on the last.
                control->hand(plugin, db, db == moves.front() ? 1u : db == moves.back() ? 2u : 0u);
            } else {
                json::Value set = j(R"({"fx":"fx_1"})");
                set["values"] = json::Value::object();
                set["values"]["gain"] = db;
                REQUIRE(bus.execute({"fx.param.set", set, kTest}));
            }
            backend.run(20);
            app->tick();
        }
        app->tick();
        for (const auto& [topic, payload] : app->takeEvents())
            if (topic == "engine.error") MESSAGE(json::writeCompact(payload));
        const auto& points = app->head().envelopes.find(env)->points;
        CHECK(points.size() > before);
        for (const double db : moves) {
            CAPTURE(db);
            CHECK(std::any_of(points.begin(), points.end(), [&](const model::EnvPoint& p) {
                return p.value == doctest::Approx(db).epsilon(1e-4);
            }));
        }
        if (byGesture) {  // the latch pass holds the lane it records into
            const auto& holds = app->engine()->writeHolds();
            CHECK(std::find(holds.begin(), holds.end(), model::EnvTarget{fx, "gain"}) !=
                  holds.end());
        }
        REQUIRE(app->transport().pause());
        app->stopEngine();
    }
}

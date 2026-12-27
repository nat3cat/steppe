// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The host's own controls on an effect, its wet level (host.wet) and its bypass (host.bypass), as
// envelopes: what is heard, sample for sample, and what is written.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

#include <supple/engine/offline.h>

#include "app_rig.h"
#include "realtime/realtime_common.h"
#include "supple/model/env_curve.h"

using namespace app_test;

namespace {
constexpr double kBeat = 24000;  // frames at 120 bpm
constexpr double kRamp = 480;    // frames: how long a jump takes

// A sine through a -12 dB gain that is 64 samples late or so, and one envelope on that gain.
struct Effect {
    model::Session dry, wet;
    Id fx;
    Effect() {
        const model::Session s = synthSession(0.0, "com.suppleaudio.test.gain");
        for (const auto& e : s.fx)
            if (e.value->plugin.id == "com.suppleaudio.test.gain") fx = e.id;
        const auto with = [&](double level) {
            model::EditTxn t(s, 2);
            t.modify<model::FxInstance>(fx, [&](model::FxInstance& f) {
                f.patch = j(
                    R"({"schema":"supple.test-gain-patch/1.0","params":{"gain":-12,"latency":"short"}})");
                f.wet = level;
            });
            return requireValue(t.commit());
        };
        dry = with(0);
        wet = with(100);
    }
    model::Session automated(std::string_view param, std::vector<model::EnvPoint> points,
                             model::Session on) const {
        model::EditTxn t(on, 3);
        model::Envelope env;
        env.target = {fx, std::string(param)};
        env.points = std::move(points);
        t.create(env);
        return requireValue(t.commit());
    }
};

std::vector<float> offline(const model::Session& s, std::uint32_t block = 512) {
    auto pool = makePool();
    const auto r = requireValue(renderOffline(s, pool, {.endSeconds = 2.0, .blockSize = block}));
    CHECK(r.warnings.empty());
    return r.audio.channels[0];
}

std::vector<float> played(const model::Session& s, bool ahead) {
    auto pool = makePool();
    MediaCache media;
    DummyBackend backend({.captureFrames = 48000 * 3});
    Engine engine(pool, media,
                  withoutDeviceFades(ahead ? EngineOptions{.workers = 1} : kInCallback));
    REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 256}));
    REQUIRE(engine.load(s));
    engine.play();
    if (ahead)
        runAhead(engine, backend, 400, 256);
    else
        backend.run(400);
    engine.stop();
    return backend.capture().channels[0];
}

std::size_t firstSound(const std::vector<float>& x) {
    std::size_t i = 0;
    while (i < x.size() && x[i] == 0.0f) ++i;
    return i;
}

// The largest distance between `x` and the mix of `wet` over `dry` by level(frame), in [0, frames).
template <class Level>
double offMix(const std::vector<float>& x, const std::vector<float>& wet,
              const std::vector<float>& dry, std::size_t frames, Level&& level) {
    double worst = 0;
    for (std::size_t i = 0; i < frames; ++i) {
        const double w = level(double(i));
        worst = std::max(worst,
                         std::abs(double(x[i]) - (double(wet[i]) * w + double(dry[i]) * (1 - w))));
    }
    return worst;
}
}  // namespace

TEST_CASE("a new plan goes on with a plug-in's ramp between two of its values" *
          doctest::description("rt")) {
    // Blocks of 48 frames begin between the frames at which a parameter is sent, and so do the
    // plans that are loaded there.
    const Effect e;
    const auto ramp = e.automated("gain", {{0, -20}, {4, 0}}, e.wet);
    for (const bool ahead : {false, true}) {
        CAPTURE(ahead);
        std::vector<float> heard[2];
        for (const bool reloaded : {false, true}) {
            auto [pool, media, backend, engine] =
                ManualRig(withoutDeviceFades(ahead ? EngineOptions{.renderBlock = 48, .workers = 0}
                                                   : kInCallback),
                          {.sampleRate = 48000, .blockSize = 48},
                          {.mode = DummyBackend::Mode::Manual, .captureFrames = 48000});
            REQUIRE(engine.load(ramp));
            engine.play();
            for (int part = 0; part < 8; ++part) {
                if (reloaded && part) REQUIRE(engine.load(ramp));
                if (ahead)
                    runAheadOnState(engine, backend, 105, 48);
                else
                    backend.run(105);
            }
            engine.stop();
            heard[reloaded] = backend.capture().channels[0];
        }
        CHECK(peakOf(heard[0], 0, 40000) > 0.01);
        CHECK(maxDiff(heard[1], 0, heard[0], 40000) == 0);
    }
}

TEST_CASE("a wet lane mixes the effect sample for sample, offline as in real time" *
          doctest::description("rt")) {
    const Effect e;
    const auto wet = offline(e.wet), dry = offline(e.dry);
    // Up over the first beat, held for one, down to a fifth over the third.
    const auto level = [](double frame) {
        const double beat = frame / kBeat;
        return beat < 1 ? beat : beat < 2 ? 1.0 : std::max(0.2, 1.0 - 0.8 * (beat - 2));
    };
    const auto lane = e.automated(model::kWetParam, {{0, 0}, {1, 100}, {2, 100}, {3, 20}}, e.dry);
    const std::size_t frames = wet.size();
    REQUIRE(offMix(wet, wet, dry, frames, level) > 0.05);  // it matters
    std::vector<float> first;
    for (const std::uint32_t block : {512u, 64u, 333u}) {
        CAPTURE(block);
        const auto out = offline(lane, block);
        CHECK(offMix(out, wet, dry, frames, level) < 1e-5);
        if (first.empty()) first = out;
        CHECK(maxDiff(out, 0, first, frames) < 1e-6);
    }
    for (const bool ahead : {false, true}) {
        CAPTURE(ahead);
        const auto live = played(lane, ahead);
        const auto late = firstSound(live) - firstSound(first);
        CHECK(maxDiff(live, late, first, frames - 1000) < 1e-6);
    }
}

TEST_CASE("a bypass lane fades from its own sample and leaves the effect in time" *
          doctest::description("rt")) {
    const Effect e;
    const auto wet = offline(e.wet), dry = offline(e.dry);
    // On, off at an odd sample in the second beat, and on again.
    constexpr double kOff = 1.0 + 12345.0 / kBeat, kOn = 2.5 + 77.0 / kBeat;
    const auto square = model::PointShape::Square;
    const auto lane = e.automated(model::kBypassParam,
                                  {{0, 0, square}, {kOff, 1, square}, {kOn, 0, square}}, e.wet);
    const auto level = [&](double frame) {
        const double off = frame - std::round(kOff * kBeat), on = frame - std::round(kOn * kBeat);
        if (on >= 0) return std::min(1.0, (on + 1) / kRamp);
        return off < 0 ? 1.0 : std::max(0.0, 1.0 - (off + 1) / kRamp);
    };
    std::vector<float> first;
    for (const std::uint32_t block : {512u, 64u, 333u}) {
        CAPTURE(block);
        const auto out = offline(lane, block);
        CHECK(offMix(out, wet, dry, out.size(), level) < 1e-4);
        if (first.empty()) first = out;
        CHECK(maxDiff(out, 0, first, out.size()) < 1e-6);
    }
    const auto live = played(lane, false);
    const auto late = firstSound(live) - firstSound(first);
    CHECK(maxDiff(live, late, first, first.size() - 1000) < 1e-6);
    // Its own switch is what the lane plays over.
    const auto over = e.automated(model::kBypassParam, {{0, 0}}, [&] {
        model::EditTxn t(e.wet, 3);
        t.modify<model::FxInstance>(e.fx, [](model::FxInstance& f) { f.bypass = true; });
        return requireValue(t.commit());
    }());
    CHECK(maxDiff(offline(over), 0, wet, wet.size()) < 1e-6);
}

namespace {
struct Lanes : AppRig {
    DummyBackend backend{{.mode = DummyBackend::Mode::Manual}};
    Lanes() { setupFixture(*app, d, "song_with_fx"); }
    ~Lanes() { app->stopEngine(); }
    void start() {
        REQUIRE(app->startEngine(backend, {.sampleRate = 48000, .blockSize = 480},
                                 {.anticipative = false}));
    }
    const std::vector<model::EnvPoint>& points(std::uint32_t env = 1) const {
        return app->head().envelopes.find({model::Kind::Envelope, env})->points;
    }
};
}  // namespace

TEST_CASE_FIXTURE(Lanes, "an effect's wet level and bypass are recorded while they are moved") {
    run("env.add",
        R"({"fx":"fx_2","param":"host.wet","points":[{"beat":0,"value":"100%"},{"beat":16,"value":100}]})");
    run("env.add",
        R"({"fx":"fx_2","param":"host.bypass","points":[{"beat":0,"value":false,"shape":"square"},{"beat":16,"value":false}]})");
    for (const char* env : {"en_1", "en_2"})
        run("env.set", std::string(R"({"mode":"latch","env":")") + env + "\"}");
    start();
    run("transport.play");
    backend.run(100);
    const auto plan = app->engine()->planGeneration();
    run("fx.set", R"({"fx":"fx_2","wet":40})");
    run("fx.set", R"({"fx":"fx_2","bypass":true})");
    CHECK(app->engine()->planGeneration() == plan);  // no move compiles
    const model::Id fx{model::Kind::Fx, 2};
    auto holds = app->engine()->writeHolds();
    CHECK(holds.size() == 2);
    for (const auto param : {model::kWetParam, model::kBypassParam})
        CHECK(std::ranges::count(holds, model::EnvTarget{fx, std::string(param)}) == 1);
    backend.run(50);
    run("fx.set", R"({"fx":"fx_2","bypass":false})");
    backend.run(50);
    run("transport.stop");
    const auto& head = app->head();
    const auto at = [&](std::uint32_t env, double seconds) {
        return model::EnvCurve(points(env), *head.timeMap, model::Timebase::Beats)
            .at(head.timeMap->beatAt(seconds), 99);
    };
    CHECK(at(1, 0.9) == 100);
    CHECK(at(1, 1.1) == 40);
    CHECK(at(1, 1.9) == 40);
    CHECK(at(2, 0.9) == 0);
    CHECK(at(2, 1.1) == 1);
    CHECK(at(2, 1.45) == 1);  // a step, not a slope
    CHECK(at(2, 1.55) == 0);
}

TEST_CASE_FIXTURE(Lanes, "a wet lane with one point is the level that the wet control sets") {
    run("env.add", R"({"fx":"fx_2","param":"host.wet","points":[{"beat":0,"value":100}]})");
    const auto moved = run("fx.set", R"({"fx":"fx_2","wet":30})");
    CHECK_FALSE(moved.find("warnings"));
    CHECK(points() == std::vector<model::EnvPoint>{{0, 30}});
    run("env.points.set",
        R"({"env":"en_1","points":[{"beat":0,"value":100},{"beat":4,"value":0}]})");
    const auto over = run("fx.set", R"({"fx":"fx_2","wet":60})");
    REQUIRE(over.find("warnings"));
    CHECK(over.find("warnings")->asArray()[0].find("code")->asString() == "automation.overrides");
}

TEST_CASE_FIXTURE(Lanes, "wet and bypass lanes go where their effect goes") {
    run("env.add",
        R"({"fx":"fx_2","param":"host.wet","points":[{"beat":0,"value":100},{"beat":4,"value":0}]})");
    const auto lanes = [&] {
        std::vector<model::Id> on;
        for (const auto& e : app->head().envelopes)
            if (e.value->target.param == model::kWetParam) {
                on.push_back(e.value->target.object);
                CHECK(e.value->points == points());
            }
        return on;
    };
    const auto track = model::trackOfFx(app->head(), {model::Kind::Fx, 2});
    REQUIRE(track);
    run("fx.copy", R"({"fx":"fx_2","automation":true,"track":")" + track->str() + "\"}");
    CHECK(lanes().size() == 2);
    run("track.duplicate", R"({"tracks":[")" + track->str() + "\"]}");
    CHECK(lanes().size() == 4);
    OfflineSettings settings;
    settings.endSeconds = 0.1;
    CHECK(requireValue(app->renderSession(app->head(), settings)).warnings.empty());
}

TEST_CASE_FIXTURE(Lanes, "an instrument that sound goes into has a wet level") {
    // Its catalogue entry says instrument, and it turns down what it hears.
    const auto fx =
        run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.heard-gain","index":2,
                                      "patch":{"params":{"gain":-24}}})")
            .find("fx")
            ->asString();
    const auto heard = [&] {
        OfflineSettings settings;
        settings.endSeconds = 0.5;
        const auto r = requireValue(app->renderSession(app->head(), settings));
        CHECK(r.warnings.empty());
        double most = 0;
        for (const float v : r.audio.channels[0]) most = std::max(most, std::fabs(double(v)));
        return most;
    };
    const double wet = heard();
    REQUIRE(wet > 0);
    CHECK_FALSE(run("fx.set", R"({"fx":")" + fx + R"(","wet":50})").find("warnings"));
    CHECK(heard() > 2 * wet);
    run("fx.learn.set",
        R"({"fx":")" + fx + R"(","param":"host.wet","midi":{"kind":"cc","channel":1,"number":7}})");
    run("env.add",
        R"({"fx":")" + fx + R"(","param":"host.wet","points":[{"beat":0,"value":100}]})");
    CHECK(heard() == doctest::Approx(wet));
}

TEST_CASE_FIXTURE(Lanes, "what cannot be heard as a wet or a bypass lane is refused") {
    // An instrument has no dry sound.
    const auto refused = refusal("env.add", R"({"fx":"fx_1","param":"host.wet"})");
    CHECK(refused.code == "env.param");
    CHECK(refused.path == "/args/param");
    const auto unheard = run("fx.set", R"({"fx":"fx_1","wet":50})");
    REQUIRE(unheard.find("warnings"));
    CHECK(unheard.find("warnings")->asArray()[0].find("code")->asString() == "fx.wet");
    CHECK_FALSE(run("fx.set", R"({"fx":"fx_1","wet":100})").find("warnings"));
    run("env.add", R"({"fx":"fx_1","param":"host.bypass","points":[{"beat":0,"value":true}]})");
    CHECK(refusal("env.add", R"({"fx":"fx_1","param":"host.dry"})").code != "env.exists");
    const auto wet = [&](const std::string& value) {
        return refusal("env.add",
                       R"({"fx":"fx_2","param":"host.wet","points":[{"beat":0,"value":)" + value +
                           "}]}")
            .code;
    };
    CHECK(wet("-1") == "env.value");
    CHECK(wet("101") == "env.value");
    CHECK(wet(R"("120%")") == "env.value");
    CHECK(wet(R"("3 dB")") == "schema.unit");
    CHECK(
        refusal("env.add", R"({"fx":"fx_2","param":"host.bypass","points":[{"beat":0,"value":2}]})")
            .code == "env.value");
}

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Writing automation while the transport plays (ADR-0061).
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <algorithm>

#include "app_rig.h"

using namespace app_test;

namespace {
struct Playing : AppRig {
    DummyBackend backend{{.mode = DummyBackend::Mode::Manual}};
    ~Playing() { app->stopEngine(); }
    void start() {
        REQUIRE(app->startEngine(backend, {.sampleRate = 48000, .blockSize = 480},
                                 {.anticipative = false}));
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
}  // namespace

TEST_CASE_FIXTURE(Playing, "a rack knob's and a take's envelope are never written into") {
    setupFixture(*app, d, "song_with_audio");
    const auto audio =
        std::find_if(app->head().takes.begin(), app->head().takes.end(), [](const auto& e) {
            return e.value->source && e.value->source->kind == model::Kind::Media;
        });
    REQUIRE(audio != app->head().takes.end());
    const std::string take = audio->id.str();
    run("rack.add", R"({"track":"tr_1"})");
    const auto knob = run("module.add", R"({"rack":"rk_1","type":"com.suppleaudio.rack.vco"})");
    run("env.add",
        R"({"module":")" + knob.find("module")->asString() +
            R"(","param":"coarse","points":[{"beat":0,"value":2},{"beat":4,"value":7}]})");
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

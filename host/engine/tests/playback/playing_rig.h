// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A project that is edited while it plays a slow wave, for the tests that look for steps in what is
// heard.
#pragma once

#include <doctest/doctest.h>
#include <supple/engine/app.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <numbers>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "app_rig.h"
#include "supple/audio/audio_file.h"

namespace playing_rig {

using namespace supple;
using namespace supple::engine;
using namespace app_test;

inline constexpr int kBlock = 240;
inline constexpr std::int64_t kSecond = 48000;  // two beats

// Slower than anything heard, so that every step in the output is an edit's.
inline double wave(double seconds) { return 0.25 * std::cos(std::numbers::pi * seconds); }
// Another take of it.
inline double other(double seconds) {
    return seconds < 0 ? 0 : 0.2 * std::sin(std::numbers::pi * seconds);
}

struct Playing : AppRig {
    DummyBackend backend{
        {.mode = DummyBackend::Mode::Manual, .captureFrames = 4 * kSecond, .midiPorts = {}}};
    bool ahead = false;
    ~Playing() { app->stopEngine(); }  // before its backend goes

    std::string file(const char* name, double (*sound)(double)) {
        const auto path = app->mediaDir() / name;
        if (!std::filesystem::exists(path)) {
            audio::AudioData data;
            data.sampleRate = 48000;
            data.channels.assign(1, std::vector<float>(std::size_t(8 * kSecond)));
            for (std::size_t i = 0; i < data.channels[0].size(); ++i)
                data.channels[0][i] = static_cast<float>(sound(double(i) / kSecond));
            std::filesystem::create_directories(path.parent_path());
            REQUIRE(audio::writeWav(path, data, {.format = audio::SampleFormat::Float32}));
        }
        return path.string();
    }
    void add(const char* track, double beat, double (*sound)(double) = wave,
             const char* name = "wave.wav") {
        auto args = json::Value::object({{"track", track}, {"position", beat}, {"length", 15}});
        args["audio_file"] = file(name, sound);
        run("item.add", args);
    }
    void start(const EngineOptions& options, std::uint32_t inputs = 0) {
        ahead = options.anticipative;
        REQUIRE(app->startEngine(
            backend, {.sampleRate = 48000, .blockSize = kBlock, .inputs = inputs}, options));
    }
    void play(const EngineOptions& options, std::uint32_t inputs = 0) {
        start(options, inputs);
        run("transport.play");
    }
    void to(std::int64_t frame) {
        for (auto left = frame / kBlock - backend.cycles(); left > 0;) {
            if (ahead) REQUIRE(app->engine()->awaitRendered(4096));
            const auto count = std::min<std::int64_t>(left, 4096 / kBlock);
            backend.run(count);
            left -= count;
        }
    }
    // Until the plan of the last edit is what is rendered next. With a playrate that is prepared
    // for a place further on.
    void settle() {
        for (int i = 0; i < 20000 && app->engineStatus().preparingAudio; ++i) {
            app->tick();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        REQUIRE_FALSE(app->engineStatus().preparingAudio);
        if (!ahead) return;
        const auto rate = app->transport().playrate();
        const bool places = rate.effectiveRate != 1 || rate.requestedRate != 1;
        for (int i = 0; places && i < 60 && !app->engine()->awaitPlan(0.05); ++i)
            to((backend.cycles() + 1) * kBlock);
        REQUIRE(app->engine()->awaitPlan());
    }
    // A launch of a clip, which has its place when this returns: one that the executors
    // overtook meanwhile gets another at the next tick.
    void launch(const std::string& clip) {
        run("launch.clip", R"({"clip": ")" + clip + "\"}");
        place();
    }
    // The clip of a track stops as soon as it can.
    void stopClip(const char* track) {
        LaunchRequest stop;
        stop.track = *model::Id::parse(track);
        stop.action = LaunchLogEntry::Action::Stop;
        REQUIRE(app->engine()->launch(std::span(&stop, 1), model::LaunchQuantize::None));
        place();
    }
    void place() {
        const auto placing = [&] {
            const auto pending = app->engine()->launchState();
            return std::any_of(pending.begin(), pending.end(), [](const auto& track) {
                return track.queued && track.queued->placed.placing;
            });
        };
        while (placing()) app->tick();
    }
    std::vector<float> stop() {
        CHECK(app->engine()->processErrors() == 0);
        app->stopEngine();
        return backend.capture().channels[0];
    }
};
inline const EngineOptions kExecutors[] = {
    {.anticipative = false, .workers = 0}, {.workers = 0}, {.workers = 2}};

}  // namespace playing_rig

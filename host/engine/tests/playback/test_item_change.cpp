// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Edits of the audio that sounds under the playhead: no click, and none of it where the sound
// stays.
#include <doctest/doctest.h>
#include <supple/engine/app.h>
#include <supple/test/result.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <numbers>
#include <string>
#include <thread>
#include <vector>

#include "app_rig.h"
#include "supple/audio/audio_file.h"

using namespace supple;
using namespace supple::engine;
using namespace app_test;

namespace {
constexpr int kBlock = 240;
constexpr std::int64_t kSecond = 48000;  // two beats

// Slower than anything heard, so that every step in the output is an edit's.
double wave(double seconds) { return 0.25 * std::cos(std::numbers::pi * seconds); }
// Another take of it.
double other(double seconds) {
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
    void play(const EngineOptions& options) {
        ahead = options.anticipative;
        REQUIRE(app->startEngine(backend, {.sampleRate = 48000, .blockSize = kBlock}, options));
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
        const bool places = app->transport().playrate().effectiveRate != 1;
        for (int i = 0; places && i < 60 && !app->engine()->awaitPlan(0.05); ++i)
            to((backend.cycles() + 1) * kBlock);
        REQUIRE(app->engine()->awaitPlan(10));
    }
    std::vector<float> stop() {
        CHECK(app->engine()->processErrors() == 0);
        app->stopEngine();
        return backend.capture().channels[0];
    }
};
const EngineOptions kExecutors[] = {
    {.anticipative = false, .workers = 0}, {.workers = 0}, {.workers = 2}};
}  // namespace

TEST_CASE("an edit of the audio under the playhead makes no step" * doctest::description("rt")) {
    using Steps = std::vector<std::pair<const char*, const char*>>;
    using Sound = std::function<double(double)>;
    struct Edit {
        const char* name;
        Steps before, edit;
        Sound from, to;  // what is heard at a second of the song
    };
    const Sound silent = [](double) { return 0.; };
    const Edit edits[] = {
        {"muted", {}, {{"item.set", R"({"item": "it_1", "mute": true})"}}, wave, silent},
        {"heard again",
         {{"item.set", R"({"item": "it_1", "mute": true})"}},
         {{"item.set", R"({"item": "it_1", "mute": false})"}},
         silent,
         wave},
        {"removed", {}, {{"item.remove", R"({"item": "it_1"})"}}, wave, silent},
        {"brought back",
         {{"item.remove", R"({"item": "it_1"})"}},
         {{"history.undo", "{}"}},
         silent,
         wave},
        {"louder",
         {},
         {{"item.set", R"({"item": "it_1", "gain_db": 6})"}},
         wave,
         [](double at) { return wave(at) * std::pow(10, 6 / 20.); }},
        {"moved in time",
         {},
         {{"item.move", R"({"item": "it_1", "position": 1.6})"}},
         wave,
         [](double at) { return wave(at - 0.8); }},
        {"moved to another track",
         {},
         {{"item.move", R"({"item": "it_1", "track": "tr_2"})"}},
         wave,
         wave},
        {"slipped",
         {},
         {{"take.set", R"({"take": "tk_1", "start_offset": 1})"}},
         wave,
         [](double at) { return wave(at + 1); }},
        {"removed from the master",
         {{"item.move", R"({"item": "it_1", "track": "tr_0"})"}},
         {{"item.remove", R"({"item": "it_1"})"}},
         wave,
         silent},
        {"moved onto the master",
         {},
         {{"item.move", R"({"item": "it_1", "track": "tr_0"})"}},
         wave,
         wave},
        {"doubled on a new track",
         {},
         {{"track.duplicate", R"({"tracks": ["tr_1"]})"}},
         wave,
         [](double at) { return 2 * wave(at); }},
    };
    enum { Plain, Plugins, Varispeed } way = Plain;
    SUBCASE("as it is") {}
    SUBCASE("through its own plug-ins") { way = Plugins; }
    SUBCASE("at another playrate") { way = Varispeed; }
    const double rate = way == Varispeed ? 0.8 : 1;
    for (const EngineOptions& options : kExecutors)
        for (const Edit& edit : edits) {
            INFO(std::string(edit.name)
                 << ", anticipative " << options.anticipative << ", workers " << options.workers);
            Playing f;
            f.run("track.add", "{}");
            f.run("track.add", "{}");
            f.add("tr_1", 0);
            if (way == Plugins) f.run("fx.add", R"({"take": "tk_1", "plugin": "Test Gain"})");
            if (way == Varispeed)
                f.run("transport.playrate.set", R"({"rate": 0.8, "preserve_pitch": false})");
            for (const auto& [name, args] : edit.before) f.run(name, args);
            f.play(options);
            f.to(kSecond);
            for (const auto& [name, args] : edit.edit) f.run(name, args);
            f.settle();
            f.to(kSecond * 3 / 2);
            const auto out = f.stop();
            REQUIRE(out.size() >= std::size_t(kSecond * 3 / 2));
            const auto at = [&](std::int64_t i) { return double(i) / kSecond * rate; };
            const auto off = [&](std::int64_t i, const Sound& sound) {
                return std::fabs(double(out[std::size_t(i)]) - sound(at(i)));
            };
            CHECK(off(kSecond - 1, edit.from) < 1e-3);
            // An edit is heard behind what is rendered already.
            CHECK(off(kSecond * 3 / 2 - 1, edit.to) < 1e-3);
            float step = 0;
            double beside = 0;
            for (std::int64_t i = kSecond / 2; i < kSecond * 3 / 2; ++i) {
                step = std::max(step, std::fabs(out[std::size_t(i)] - out[std::size_t(i - 1)]));
                const auto [low, high] = std::minmax({edit.from(at(i)), edit.to(at(i))});
                beside = std::max({beside, low - double(out[std::size_t(i)]),
                                   double(out[std::size_t(i)]) - high});
            }
            CHECK(step < 0.5 * 1.6 / 144);  // 3 ms
            CHECK(beside < 1e-3);           // no dip on the way
        }
}

TEST_CASE("an edit of a launched clip that plays makes no step" * doctest::description("rt")) {
    struct Edit {
        const char *command, *args;
        double (*to)(double);
    };
    const Edit edits[] = {
        {"clip.set", R"({"clip": "cl_1", "gain_db": -12})",
         [](double at) { return wave(at) * std::pow(10, -12 / 20.); }},
        {"clip.set", R"({"clip": "cl_1", "mute": true})", [](double) { return 0.; }},
        {"take.set", R"({"take": "tk_1", "start_offset": 1})",
         [](double at) { return wave(at + 1); }},
        {"clip.set", R"({"clip": "cl_1", "name": "Voice"})", wave},
    };
    for (const EngineOptions& options : kExecutors)
        for (const Edit& edit : edits) {
            INFO(std::string(edit.args) << ", anticipative " << options.anticipative);
            Playing f;
            f.run("track.add", "{}");
            f.run("scene.add", "{}");
            auto clip = j(R"({"track": "tr_1", "scene": "sc_1"})");
            clip["audio_file"] = f.file("wave.wav", wave);
            f.run("clip.add", clip);
            f.run("clip.set", R"({"clip": "cl_1", "quantize": "none"})");
            f.play(options);
            f.run("transport.seek", R"({"beat": 0})");
            f.run("launch.clip", R"({"clip": "cl_1"})");
            f.to(kSecond);
            f.run(edit.command, edit.args);
            f.settle();
            f.to(kSecond * 3 / 2);
            const auto out = f.stop();
            // It began where the launch was in time.
            const auto began = std::ranges::find_if(out, [](float x) { return x != 0; });
            const auto off = [&](std::int64_t i, double (*sound)(double)) {
                const auto into = double(i - (began - out.begin())) / kSecond;
                return std::fabs(double(out.at(std::size_t(i))) - sound(into));
            };
            CHECK(off(kSecond - 1, wave) < 1e-3);
            CHECK(off(kSecond * 3 / 2 - 1, edit.to) < 1e-3);
            float step = 0;
            for (std::size_t i = kSecond / 2; i < kSecond * 3 / 2; ++i)
                step = std::max(step, std::fabs(out[i] - out[i - 1]));
            CHECK(step < 0.5 * 1.6 / 144);
        }
}

TEST_CASE("an edit that leaves the audio under the playhead alone is not heard" *
          doctest::description("rt")) {
    for (const bool plugins : {false, true})
        for (const EngineOptions& options : kExecutors) {
            INFO("plug-ins " << plugins << ", anticipative " << options.anticipative << ", workers "
                             << options.workers);
            std::vector<float> heard[2];
            for (const bool edited : {false, true}) {
                Playing f;
                f.run("track.add", "{}");
                f.add("tr_1", 0);
                f.add("tr_1", 0.5, other, "other.wav");
                f.run("take.add", R"({"item": "it_1", "from": "tk_1"})");
                if (plugins) f.run("fx.add", R"({"take": "tk_1", "plugin": "Test Gain"})");
                f.play(options);
                f.to(kSecond / 2);
                const std::pair<const char*, const char*> edits[] = {
                    {"item.set", R"({"item": "it_1", "name": "Voice"})"},
                    {"item.split", R"({"item": "it_1", "at": 6})"},
                    {"item.split", R"({"item": "it_2", "at": 0.9})"},
                    {"history.undo", "{}"},
                    {"item.duplicate", R"({"item": "it_2", "to": 20})"},
                    {"item.set", R"({"item": "it_2", "fade_out": 0.5})"},
                    {"track.set", R"({"track": "tr_1", "name": "Voices"})"},
                };
                std::int64_t at = kSecond / 2;
                for (const auto& [name, args] : edits) {
                    if (edited) {
                        f.run(name, args);
                        f.settle();
                    }
                    f.to(at += kSecond / 5);
                }
                heard[edited] = f.stop();
            }
            REQUIRE(heard[0].size() >= std::size_t(kSecond * 3 / 2));
            CHECK((heard[0] == heard[1]));  // too long to print
        }
}

TEST_CASE("an item that begins just where a new plan does begins as it is") {
    for (const EngineOptions& options : kExecutors) {
        INFO("anticipative " << options.anticipative << ", workers " << options.workers);
        std::vector<float> heard[2];
        for (const bool late : {false, true}) {
            Playing f;
            f.run("track.add", "{}");
            if (!late) f.add("tr_1", 2);
            f.play(options);
            f.to(options.anticipative ? kSecond / 2 : kSecond);
            if (late) {
                f.add("tr_1", 2);
                f.settle();
            }
            f.to(kSecond * 3 / 2);
            heard[late] = f.stop();
        }
        CHECK(std::fabs(heard[0].at(std::size_t(kSecond)) - 0.25f) < 1e-3f);
        CHECK((heard[0] == heard[1]));
    }
}

TEST_CASE("notes that sound through their take's instrument are taken away without a step" *
          doctest::description("rt")) {
    for (const EngineOptions& options : kExecutors)
        for (const auto& [command, args] :
             {std::pair("item.remove", R"({"item": "it_1"})"),
              std::pair("item.set", R"({"item": "it_1", "mute": true})")}) {
            INFO(std::string(command) << ", anticipative " << options.anticipative);
            Playing f;
            f.run("track.add", "{}");
            f.run("item.add", R"({"track": "tr_1", "position": 0, "length": 4,
                                  "notation": "1: C4:w"})");
            f.run("fx.add", R"({"take": "tk_1", "plugin": "Test MIDI State"})");
            f.play(options);
            f.to(kSecond);
            f.run(command, args);
            f.settle();
            f.to(kSecond * 3 / 2);
            const auto out = f.stop();
            const float held = std::fabs(out.at(std::size_t(kSecond - 1)));
            REQUIRE(held > 0);
            CHECK(out.at(std::size_t(kSecond * 3 / 2 - 1)) == 0.f);
            float step = 0;
            for (std::size_t i = kSecond / 2; i < kSecond * 3 / 2; ++i)
                step = std::max(step, std::fabs(out[i] - out[i - 1]));
            CHECK(step < held * 1.6f / 144);
        }
}

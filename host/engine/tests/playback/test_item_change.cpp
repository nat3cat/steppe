// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Edits of the audio that sounds under the playhead: no click, and none of it where the sound
// stays.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

#include "engine_test_access.h"
#include "playback/plan.h"
#include "playback/playing_rig.h"
#include "playback/reads_on.h"
#include "playrate/rate_sources.h"

using namespace playing_rig;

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
    enum { Plain, Plugins, Late, Varispeed, LateVarispeed } way = Plain;
    SUBCASE("as it is") {}
    SUBCASE("through its own plug-ins") { way = Plugins; }
    SUBCASE("through a plug-in of its own that is late") { way = Late; }
    SUBCASE("through one that is late, at another playrate") { way = LateVarispeed; }
    SUBCASE("at another playrate") { way = Varispeed; }
    const bool varispeed = way == Varispeed || way == LateVarispeed;
    const double rate = varispeed ? 0.8 : 1;
    for (const EngineOptions& options : kExecutors)
        for (const Edit& edit : edits) {
            INFO(std::string(edit.name)
                 << ", anticipative " << options.anticipative << ", workers " << options.workers);
            Playing f;
            f.run("track.add", "{}");
            f.run("track.add", "{}");
            f.add("tr_1", 0);
            if (way == Plugins) f.run("fx.add", R"({"take": "tk_1", "plugin": "Test Gain"})");
            if (way == Late || way == LateVarispeed)
                f.run("fx.add", R"({"take": "tk_1", "plugin": "Test Gain",
                                    "patch": {"params": {"latency": "short"}}})");
            if (varispeed)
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
        bool withFx = false;  // on its take
    };
    const Edit edits[] = {
        {"clip.remove", R"({"clip": "cl_1"})", [](double) { return 0.; }},
        {"clip.remove", R"({"clip": "cl_1"})", [](double) { return 0.; }, true},
        {"clip.set", R"({"clip": "cl_1", "gain_db": -12})",
         [](double at) { return wave(at) * std::pow(10, -12 / 20.); }},
        {"clip.set", R"({"clip": "cl_1", "mute": true})", [](double) { return 0.; }},
        {"take.set", R"({"take": "tk_1", "start_offset": 1})",
         [](double at) { return wave(at + 1); }},
        {"clip.set", R"({"clip": "cl_1", "name": "Voice"})", wave},
    };
    for (const EngineOptions& options : kExecutors)
        for (const Edit& edit : edits) {
            INFO(std::string(edit.command)
                 << " " << std::string(edit.args) << ", plug-in " << edit.withFx
                 << ", anticipative " << options.anticipative);
            Playing f;
            f.run("track.add", "{}");
            f.run("scene.add", "{}");
            auto clip = j(R"({"track": "tr_1", "scene": "sc_1"})");
            clip["audio_file"] = f.file("wave.wav", wave);
            f.run("clip.add", clip);
            f.run("clip.set", R"({"clip": "cl_1", "quantize": "none"})");
            if (edit.withFx)
                f.run("fx.add", R"({"take": "tk_1", "plugin": "com.suppleaudio.test.gain"})");
            f.play(options);
            f.run("transport.seek", R"({"beat": 0})");
            f.launch("cl_1");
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

TEST_CASE("a clip's instrument keeps its pedal while it goes out, whatever is edited then" *
          doctest::description("rt")) {
    // Blocks much shorter than the 5 ms the clip goes out over, so an edit comes at each point.
    constexpr int block = 48;
    for (EngineOptions options : kExecutors) {
        options.renderBlock = 64;
        INFO("anticipative " << options.anticipative << ", workers " << options.workers);
        for (int edited = 0; edited < 8; ++edited) {
            INFO("edited " << edited << " blocks later");
            Playing f;
            f.run("track.add", "{}");
            for (int i = 0; i < 2; ++i) f.run("scene.add", "{}");
            f.run("clip.add", R"({"track": "tr_1", "scene": "sc_1",
                                  "notation": "1: C4:w\nlane cc sustain\n1.1 127"})");
            f.run("clip.add", R"({"track": "tr_1", "scene": "sc_2", "notation": "1: r:w"})");
            for (const char* clip : {"cl_1", "cl_2"})
                f.run("clip.set", R"({"quantize": "none", "clip": ")" + std::string(clip) + "\"}");
            f.run("fx.add", R"({"take": "tk_1", "plugin": "Test MIDI State"})");
            f.ahead = options.anticipative;
            REQUIRE(f.app->startEngine(
                f.backend, {.sampleRate = 48000, .blockSize = block, .inputs = 0}, options));
            f.run("transport.play");
            const auto play = [&](std::int64_t blocks) {
                for (; blocks > 0; --blocks) {
                    if (f.ahead) REQUIRE(f.app->engine()->awaitRendered(block));
                    f.backend.run(1);
                }
            };
            f.launch("cl_1");
            play(300);
            f.launch("cl_2");
            play(edited);
            f.run("track.add", "{}");
            f.settle();
            play(300);
            f.stop();
            const auto controllers = f.backend.capture().channels[1];
            const float down = controllers[300 * block - 1];
            CHECK(down != 0);
            CHECK(controllers.back() == 0);
            float step = 0;
            for (std::size_t i = 300 * block; i < controllers.size(); ++i)
                step = std::max(step, std::fabs(controllers[i] - controllers[i - 1]));
            CHECK(step < down * 1.6f / 240);
        }
    }
}

TEST_CASE("a clip that is stopped before where it was launched in the loop goes out smoothly" *
          doctest::description("rt")) {
    for (const EngineOptions& options : kExecutors)
        for (const double rate : {1., 0.8})
            for (const bool effect : {false, true}) {
                INFO("rate " << rate << ", effect " << effect << ", anticipative "
                             << options.anticipative << ", workers " << options.workers);
                Playing f;
                f.run("track.add", "{}");
                f.run("scene.add", "{}");
                auto clip = j(R"({"track": "tr_1", "scene": "sc_1"})");
                clip["audio_file"] = f.file("constant.wav", [](double) { return 0.25; });
                f.run("clip.add", clip);
                f.run("clip.set", R"({"clip": "cl_1", "quantize": "none"})");
                if (effect) f.run("fx.add", R"({"take": "tk_1", "plugin": "Test Gain"})");
                f.run("transport.loop",
                      R"({"start_seconds": 0, "end_seconds": 1, "enabled": true})");
                if (rate != 1)
                    f.run("transport.playrate.set", R"({"rate": 0.8, "preserve_pitch": false})");
                f.play(options);
                const auto song = [&](double seconds) {
                    f.to(std::llround(seconds * kSecond / rate / kBlock) * kBlock);
                };
                song(0.4);
                f.launch("cl_1");
                song(1.1);
                f.stopClip("tr_1");
                song(1.9);
                const auto out = f.stop();
                const auto end = std::size_t(std::llround(1.9 * kSecond / rate / kBlock) * kBlock);
                CHECK(std::fabs(out.at(end - 1)) < 1e-6f);
                const auto from = std::size_t(kSecond / rate);
                CHECK(std::fabs(out.at(from + 48) - out.at(from - 48)) < 1e-3f);
                CHECK(std::fabs(out.at(from + 48)) > 0.05f);
                float step = 0;
                for (std::size_t i = from + 48; i < end; ++i)
                    step = std::max(step, std::fabs(out[i] - out[i - 1]));
                CHECK(step < 0.25 * 1.6 / 144);
            }
}

TEST_CASE("a launched clip that plays once from now on, or goes round again, makes no step" *
          doctest::description("rt")) {
    // A second of a constant, which goes round before the edit.
    const char* const once = R"({"clip": "cl_1", "mode": "once"})";
    const char* const loop = R"({"clip": "cl_1", "mode": "loop"})";
    for (const EngineOptions& options : kExecutors)
        for (const double rate : {1., 0.8})
            for (const bool ends : {true, false}) {
                INFO(std::string(ends ? "once" : "round")
                     << ", rate " << rate << ", anticipative " << options.anticipative
                     << ", workers " << options.workers);
                Playing f;
                f.run("track.add", "{}");
                f.run("scene.add", "{}");
                auto clip = j(R"({"track": "tr_1", "scene": "sc_1"})");
                clip["audio_file"] = f.file("constant.wav", [](double) { return 0.25; });
                f.run("clip.add", clip);
                f.run("clip.set", R"({"clip": "cl_1", "quantize": "none", "length": 1})");
                f.run("clip.set", ends ? loop : once);
                if (rate != 1)
                    f.run("transport.playrate.set", R"({"rate": 0.8, "preserve_pitch": false})");
                f.play(options);
                f.launch("cl_1");
                f.to(kSecond * 3 / 2);
                f.run("clip.set", ends ? once : loop);
                f.settle();
                f.to(kSecond * 2);
                const auto out = f.stop();
                CHECK(std::fabs(out.at(kSecond * 3 / 2 - 1) - (ends ? 0.25f : 0.f)) < 1e-3f);
                CHECK(std::fabs(out.at(kSecond * 2 - 1) - (ends ? 0.f : 0.25f)) < 1e-3f);
                float step = 0;
                for (std::size_t i = kSecond * 3 / 2; i < kSecond * 2; ++i)
                    step = std::max(step, std::fabs(out[i] - out[i - 1]));
                CHECK(step < 0.25 * 1.6 / 144);
            }
}

TEST_CASE("an item that is made longer or shorter just before its end plays on at its pitch" *
          doctest::description("rt")) {
    // What keeps the pitch has heard the audio some way ahead, so that it knows the old end when
    // the edit comes.
    const auto tone = [](double at) {  // which ends after 3 s
        return at < 3 ? 0.25 * std::sin(400 * std::numbers::pi * at) : 0;
    };
    struct Edit {
        const char* name;
        double length;  // before it, in beats
        const char* args;
        bool monitored = false;  // the callback plays the track
        // Where it begins and what of the song is silent before the edit, through an item that has
        // the end of the file, in beats.
        double begins = 0, silentFrom = 0, silentTo = 0;
        bool loops = false;  // the song goes back to its start after 1.02 s
    };
    const Edit edits[] = {
        {"longer, 0.4 s before its end", 2.24, R"({"item": "it_1", "length": 8})"},
        {"longer, 0.3 s before its end", 2.08, R"({"item": "it_1", "length": 8})"},
        {"longer, 0.25 s before its end", 2, R"({"item": "it_1", "length": 8})"},
        {"longer, on a monitored track", 2, R"({"item": "it_1", "length": 8})", true},
        {"shorter, and it ends after what is looked at", 8, R"({"item": "it_1", "length": 3})"},
        {"its beginning", 8, R"({"item": "it_1", "position": 0.5, "length": 7.5})"},
        {"what comes behind it", 2, R"({"take": "tk_2", "start_offset": 1})", false, 0, 2, 8},
        {"what the song goes back to", 7, R"({"take": "tk_2", "start_offset": 0})", false, 0.6, 0,
         0.6, true},
    };
    for (const EngineOptions& options : kExecutors)
        for (const Edit& edit : edits) {
            INFO(std::string(edit.name)
                 << ", anticipative " << options.anticipative << ", workers " << options.workers);
            Playing f;
            f.run("track.add", "{}");
            f.add("tr_1", edit.begins, tone, "tone.wav");
            f.run("item.set", json::Value::object({{"item", "it_1"}, {"length", edit.length}}));
            f.run("take.set",
                  json::Value::object({{"take", "tk_1"}, {"start_offset", edit.begins / 2}}));
            const double silent = edit.silentTo - edit.silentFrom;
            if (silent > 0) {
                f.add("tr_1", edit.silentFrom, tone, "tone.wav");
                f.run("take.set", R"({"take": "tk_2", "start_offset": 4})");
                f.run("item.set", json::Value::object({{"item", "it_2"}, {"length", silent}}));
            }
            if (edit.loops)
                f.run("transport.loop",
                      R"({"start_seconds": 0, "end_seconds": 1.02, "enabled": true})");
            f.run("transport.playrate.set", R"({"rate": 0.8, "preserve_pitch": true})");
            if (edit.monitored)
                f.run("track.set", R"({"track": "tr_1", "armed": true, "record_input": [1],
                                       "monitor": "on"})");
            f.play(options, 1);
            f.to(kSecond);
            f.run(silent > 0 ? "take.set" : "item.set", edit.args);
            f.settle();
            f.to(kSecond * 7 / 4);
            const auto out = f.stop();
            double least = 1, step = 0;
            for (std::int64_t from = kSecond / 2; from + 480 <= kSecond * 7 / 4; from += 120) {
                double sum = 0;  // of two of its waves
                for (std::int64_t i = from; i < from + 480; ++i) {
                    sum += double(out[std::size_t(i)]) * double(out[std::size_t(i)]);
                    step = std::max(
                        step, double(std::fabs(out[std::size_t(i)] - out[std::size_t(i - 1)])));
                }
                least = std::min(least, std::sqrt(sum / 480));
            }
            CHECK(least > 0.15);  // (it is .177 where nothing is edited)
            CHECK(step < 0.25 * 400 * std::numbers::pi / double(kSecond) + 0.25 * 2 * 1.6 / 144);
        }
}

TEST_CASE("an item plays on at its pitch if the one behind it loops from now on" *
          doctest::description("rt")) {
    // The converter has read on into the next item, and past the end of its file, where it was
    // silent and no longer is.
    const auto tone = [](double at) { return 0.25 * std::sin(400 * std::numbers::pi * at); };
    for (const EngineOptions& options : kExecutors)
        for (const double begins : {.98, 1.02, 1.06}) {  // the next one, in s
            INFO("behind it from " << begins << " s on, anticipative " << options.anticipative
                                   << ", workers " << options.workers);
            Playing f;
            f.run("track.add", "{}");
            f.add("tr_1", 0, tone, "whole.wav");
            f.run("item.set", json::Value::object({{"item", "it_1"}, {"length", begins * 2}}));
            f.add("tr_1", begins * 2, tone, "whole.wav");
            f.run("take.set", R"({"take": "tk_2", "start_offset": 7.99})");
            f.run("transport.playrate.set", R"({"rate": 0.8, "preserve_pitch": true})");
            f.play(options);
            f.to(kSecond);
            f.run("item.set", R"({"item": "it_2", "loop": true})");
            f.settle();
            f.to(kSecond * 7 / 4);
            const auto out = f.stop();
            double least = 1;
            for (std::int64_t from = kSecond / 2; from + 480 <= kSecond * 7 / 4; from += 120) {
                double sum = 0;  // of two of its waves
                for (std::int64_t i = from; i < from + 480; ++i)
                    sum += double(out[std::size_t(i)]) * double(out[std::size_t(i)]);
                least = std::min(least, std::sqrt(sum / 480));
            }
            CHECK(least > 0.15);  // (it is .177 where nothing is edited)
        }
}

TEST_CASE("an item that loops from now on, or no longer, makes no step where its file has ended" *
          doctest::description("rt")) {
    const auto level = [](double) { return .25; };
    enum { Plain, Plugins, Late } way = Plain;
    SUBCASE("as it is") {}
    SUBCASE("through its own plug-ins") { way = Plugins; }
    SUBCASE("through a plug-in of its own that is late") { way = Late; }
    for (const EngineOptions& options : kExecutors)
        for (const char* const playrate : {"", R"({"rate": 0.8, "preserve_pitch": false})",
                                           R"({"rate": 0.8, "preserve_pitch": true})"})
            for (const bool loops : {false, true}) {
                INFO("playrate " << std::string(playrate) << (loops ? ", no longer" : ", now")
                                 << ", anticipative " << options.anticipative << ", workers "
                                 << options.workers);
                Playing f;
                f.run("track.add", "{}");
                f.add("tr_1", 0, level, "level.wav");
                // Its file ends after half a second.
                f.run("take.set", R"({"take": "tk_1", "start_offset": 7.5})");
                f.run("item.set", json::Value::object({{"item", "it_1"}, {"loop", loops}}));
                if (way != Plain) f.run("fx.add", R"({"take": "tk_1", "plugin": "Test Gain"})");
                if (way == Late)
                    f.run("fx.patch.merge",
                          R"({"fx": "fx_1", "patch": {"params": {"latency": "short"}}})");
                if (*playrate) f.run("transport.playrate.set", playrate);
                f.play(options);
                f.to(kSecond);
                f.run("item.set", json::Value::object({{"item", "it_1"}, {"loop", !loops}}));
                f.settle();
                f.to(kSecond * 7 / 4);
                const auto out = f.stop();
                const double before = loops ? .25 : 0;
                // (A stretch of what doesn't move wavers.)
                CHECK(std::fabs(double(out[std::size_t(kSecond - 1)]) - before) < .05);
                CHECK(std::fabs(double(out[std::size_t(kSecond * 7 / 4 - 1)]) - (.25 - before)) <
                      .05);
                float step = 0;
                for (std::size_t i = kSecond - 1000; i < kSecond * 7 / 4; ++i)
                    step = std::max(step, std::fabs(out[i] - out[i - 1]));
                CHECK(step < 0.25 * 1.6 / 144);
            }
}

TEST_CASE("an item made longer when a late plug-in has heard its end already has no gap there" *
          doctest::description("rt")) {
    for (const char* const playrate : {"", R"({"rate": 0.8, "preserve_pitch": false})"}) {
        INFO("playrate " << std::string(playrate));
        Playing f;
        f.run("track.add", "{}");
        f.add("tr_1", 0);
        f.run("fx.add", R"({"take": "tk_1", "plugin": "Test Gain",
                            "patch": {"params": {"latency": "short"}}})");
        if (*playrate) f.run("transport.playrate.set", playrate);
        const double rate = *playrate ? .8 : 1;
        f.play({.anticipative = false, .workers = 0});
        // The plug-in is 64 frames ahead. Where the plan comes in is told by its end.
        f.to(kSecond / 2);
        const auto ends = [&](std::int64_t frame) {
            f.run("item.set",
                  json::Value::object(
                      {{"item", "it_1"}, {"length", double(frame) / kSecond * 2 * rate}}));
            f.settle();
        };
        ends(kSecond * 2);
        const auto lead = EngineTestAccess::latestPlan(*f.app->engine()).hand.at - kSecond / 2;
        ends(kSecond + std::max<std::int64_t>(lead, 0) + 32);
        f.to(kSecond);
        ends(kSecond * 4);
        f.to(kSecond * 3 / 2);
        const auto out = f.stop();
        float step = 0;
        for (std::size_t i = kSecond / 2; i < kSecond * 3 / 2; ++i)
            step = std::max(step, std::fabs(out[i] - out[i - 1]));
        CHECK(step < 0.25 * 1.6 / 144);
    }
}

TEST_CASE("each of two items of the same audio is played on by its own converter" *
          doctest::description("rt")) {
    const auto tone = [](double at) { return 0.25 * std::cos(400 * std::numbers::pi * at); };
    // The converters that keep the pitch are each elsewhere in the tone's waves.
    for (const EngineOptions& options : kExecutors)
        for (const bool first : {true, false}) {
            INFO(std::string(first ? "the first" : "the second")
                 << " is silent, anticipative " << options.anticipative << ", workers "
                 << options.workers);
            const char *const silent = first ? "it_1" : "it_2", *const heard =
                                                                    first ? "it_2" : "it_1";
            enum { Nothing, TakesAway, TakesOver };
            std::vector<float> outs[3];
            for (const int edit : {Nothing, TakesAway, TakesOver}) {
                Playing f;
                f.run("track.add", "{}");
                for (const bool begins : {!first, first}) {
                    f.add("tr_1", begins ? 0 : 1.2, tone, "same.wav");
                }
                f.run("take.set", json::Value::object(
                                      {{"take", first ? "tk_1" : "tk_2"}, {"start_offset", .6}}));
                f.run("item.set", json::Value::object({{"item", silent}, {"gain_db", -150}}));
                f.run("transport.playrate.set", R"({"rate": 0.8, "preserve_pitch": true})");
                f.play(options);
                f.to(kSecond);
                const auto remove = [](const char* item) {
                    return json::Value::object({{"command", "item.remove"},
                                                {"args", json::Value::object({{"item", item}})}});
                };
                auto steps = json::Value::array();
                if (edit == TakesAway) steps.push_back(remove(silent));
                if (edit == TakesOver) {
                    steps.push_back(remove(heard));
                    steps.push_back(json::Value::object(
                        {{"command", "item.set"},
                         {"args", json::Value::object({{"item", silent}, {"gain_db", 0}})}}));
                }
                if (edit != Nothing) f.run("batch", json::Value::object({{"steps", steps}}));
                f.settle();
                f.to(kSecond * 7 / 4);
                outs[edit] = f.stop();
            }
            CHECK((outs[TakesAway] == outs[Nothing]));  // too long to print
            float step = 0, change = 0;
            for (std::size_t i = kSecond; i < kSecond * 7 / 4; ++i) {
                const std::vector<float>& out = outs[TakesOver];
                step = std::max(step, std::fabs(out[i] - out[i - 1]));
                change = std::max(change, std::fabs(out[i] - outs[Nothing][i]));
            }
            REQUIRE(change > .1);
            CHECK(step < 0.25 * 400 * std::numbers::pi / double(kSecond) + 0.25 * 2 * 1.6 / 144);
        }
}

TEST_CASE("a row of many items goes on through the converter that has read ahead in it") {
    constexpr std::int64_t kPiece = 40, kNow = 57664;  // of the device
    constexpr double kSong = 46131.2;
    constexpr std::size_t kPieces = 600;
    struct Edit {
        const char* name;
        std::uint32_t ids = 1;     // of the first item in the new plan
        std::size_t slipped = -1;  // the item that has other audio there
        bool goesOn = true;
    };
    for (const Edit& edit : {Edit{"nothing"}, Edit{"other items in their place", 1001},
                             Edit{"one slipped behind what was read", 1, 580},
                             Edit{"one slipped within it", 1, 200, false}}) {
        INFO(std::string(edit.name));
        auto audio = std::make_shared<audio::AudioData>();
        audio->sampleRate = 48000;
        audio->channels.assign(1, std::vector<float>(std::size_t(2 * kSecond), .25f));
        const auto source = std::make_shared<detail::SourceAudio>(audio);
        detail::Plan plans[2];
        for (const bool edited : {false, true}) {
            detail::Plan& p = plans[edited];
            p.rate = double(kSecond);
            p.block = kBlock;
            p.rateEnabled = p.rateStretch = true;
            for (auto& clock : p.timelines)
                clock = std::make_unique<detail::PlayrateTimeline>(
                    std::size_t(1) << 18, .8, std::vector<detail::RatePoint>{});
            detail::Node& n = p.nodes.emplace_back();
            n.clips.resize(kPieces);
            for (std::size_t i = 0; i < kPieces; ++i) {
                detail::Clip& clip = n.clips[i];
                clip.item = {model::Kind::Item,
                             (edited ? edit.ids : 1) + static_cast<std::uint32_t>(i)};
                clip.data = source;
                clip.start = 40000 + std::int64_t(i) * kPiece;
                clip.length = kPiece;
                clip.offset = clip.start + (edited && i == edit.slipped ? 128 : 0);
            }
            detail::joinItems(n, true);
            n.reads.prepare(n.clips.size(), 0);
            for (detail::Clip& clip : n.clips) {
                if (clip.reader != &clip) continue;
                clip.rateState = std::make_unique<detail::RateClipState>(1, p.rate, true);
                p.rateHorizon = p.rateCrossHorizon = clip.rateState->stretch->lookahead();
            }
            REQUIRE(detail::prepareRateSources(p, kNow, kSong));
        }
        detail::Node &old = plans[0].nodes[0], &n = plans[1].nodes[0];
        const double read = old.clips[0].rateState->stretch->inputPosition();
        REQUIRE(read > double(n.clips[200].start + kPiece));
        REQUIRE(read < double(n.clips[580].start));
        n.was = &old;
        detail::decideReads(plans[0], plans[1], NodeClass::All, NodeClass::All, kNow);
        CHECK(n.reads.converters[0] == (edit.goesOn ? 0 : -1));
        CHECK(std::count(n.reads.converters.begin(), n.reads.converters.end(), 0) ==
              (edit.goesOn ? 1 : 0));
        CHECK(n.reads.step != edit.goesOn);
    }
}

TEST_CASE("an edit that leaves the audio under the playhead alone is not heard" *
          doctest::description("rt")) {
    const char* const tape = R"({"rate": 0.8, "preserve_pitch": false})";
    const char* const stretch = R"({"rate": 0.8, "preserve_pitch": true})";
    const std::pair<bool, const char*> songs[] = {
        {false, nullptr}, {true, nullptr}, {false, tape}, {false, stretch}, {true, stretch}};
    for (const auto& [plugins, playrate] : songs)
        for (const EngineOptions& options : kExecutors) {
            INFO("plug-ins " << plugins << ", playrate " << std::string(playrate ? playrate : "1")
                             << ", anticipative " << options.anticipative << ", workers "
                             << options.workers);
            std::vector<float> heard[2];
            for (const bool edited : {false, true}) {
                Playing f;
                f.run("track.add", "{}");
                f.add("tr_1", 0);
                f.add("tr_1", 0.5, other, "other.wav");
                f.run("take.add", R"({"item": "it_1", "from": "tk_1"})");
                if (plugins) f.run("fx.add", R"({"take": "tk_1", "plugin": "Test Gain"})");
                if (playrate) f.run("transport.playrate.set", playrate);
                f.play(options);
                f.to(kSecond / 2);
                const std::pair<const char*, const char*> edits[] = {
                    {"item.set", R"({"item": "it_1", "name": "Voice"})"},
                    // Its beginning is cut off.
                    {"batch", R"({"steps": [
                        {"command": "item.set",
                         "args": {"item": "it_1", "position": 0.1, "length": 14.9}},
                        {"command": "take.set", "args": {"take": "tk_1", "start_offset": 0.05}},
                        {"command": "take.set", "args": {"take": "tk_3", "start_offset": 0.05}}]})"},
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

TEST_CASE("the items of a recording master stop and begin around its punch range without a step" *
          doctest::description("rt")) {
    for (const EngineOptions& options : kExecutors) {
        INFO("anticipative " << options.anticipative << ", workers " << options.workers);
        Playing f;
        f.add("tr_0", 0);
        f.run("track.set", R"({"track": "tr_0", "armed": true})");
        f.run("transport.punch", R"({"start_seconds": 0.8, "end_seconds": 1.2, "enabled": true})");
        f.play(options);
        f.run("transport.stop");
        const auto began = f.backend.cycles() * kBlock;
        f.run("transport.record");
        f.to(began + kSecond * 3 / 2);
        f.run("transport.stop");
        const auto out = f.stop();
        const auto at = [&](double second) {
            return double(out.at(std::size_t(began + std::llround(second * kSecond))));
        };
        CHECK(std::fabs(at(0.79) - wave(0.79)) < 1e-3);
        CHECK(at(0.8) == 0);
        CHECK(at(1) == 0);
        CHECK(at(1.1999) == 0);
        CHECK(std::fabs(at(1.21) - wave(1.21)) < 1e-3);
        float step = 0;
        for (auto i = std::size_t(began + kSecond / 2); i < std::size_t(began + kSecond * 7 / 5);
             ++i)
            step = std::max(step, std::fabs(out[i] - out[i - 1]));
        CHECK(step < 0.5 * 1.6 / 144);
    }
}

TEST_CASE("an edit of one of many items that sound at once makes no step" *
          doctest::description("rt")) {
    for (const EngineOptions& options : kExecutors)
        for (const bool heard : {true, false}) {
            INFO("anticipative " << options.anticipative << ", workers " << options.workers
                                 << (heard ? ", muted" : ", renamed"));
            std::vector<float> outs[2];
            for (const bool edited : {false, true}) {
                Playing f;
                f.run("track.add", "{}");
                f.add("tr_1", 0);
                for (int i = 0; i < 48; ++i) f.add("tr_1", 0.01 * (i + 1), other, "other.wav");
                f.run("track.set", R"({"track": "tr_1", "volume_db": -30})");
                f.play(options);
                f.to(kSecond);
                if (edited)
                    f.run("item.set", heard ? R"({"item": "it_1", "mute": true})"
                                            : R"({"item": "it_1", "name": "Voice"})");
                f.settle();
                f.to(kSecond * 3 / 2);
                outs[edited] = f.stop();
            }
            if (!heard) {
                CHECK((outs[0] == outs[1]));
                continue;
            }
            const double level = std::pow(10, -30 / 20.);
            const auto last = std::size_t(kSecond * 3 / 2 - 1);
            CHECK(std::fabs(double(outs[0][last]) - double(outs[1][last]) -
                            level * wave(double(last) / kSecond)) < 1e-4);
            float step = 0;  // of the item alone
            const auto item = [&](std::size_t i) { return outs[1][i] - outs[0][i]; };
            for (std::size_t i = kSecond / 2; i < kSecond * 3 / 2; ++i)
                step = std::max(step, std::fabs(item(i) - item(i - 1)));
            CHECK(step < level * 0.5 * 1.6 / 144);
        }
}

TEST_CASE("another playrate begins and ends without a step" * doctest::description("rt")) {
    for (const EngineOptions& options : kExecutors)
        for (const auto& [from, to] : {std::pair(1., .8), std::pair(.8, 1.), std::pair(1.25, .8)})
            for (const bool preserved : {false, true})
                for (const bool muted : {false, true}) {
                    INFO("from " << from << " to " << to << (preserved ? ", at its pitch" : "")
                                 << (muted ? ", and its item muted" : "") << ", anticipative "
                                 << options.anticipative << ", workers " << options.workers);
                    const auto rate = [&](double value) {
                        return json::Value::object(
                            {{"rate", value}, {"preserve_pitch", preserved}});
                    };
                    Playing f;
                    f.run("track.add", "{}");
                    f.add("tr_1", 0);
                    f.run("transport.playrate.set", rate(from));
                    f.play(options);
                    f.to(kSecond);
                    json::Value steps = json::Value::array();
                    steps.push_back(json::Value::object(
                        {{"command", "transport.playrate.set"}, {"args", rate(to)}}));
                    if (muted)
                        steps.push_back(
                            json::parse(
                                R"({"command": "item.set", "args": {"item": "it_1", "mute": true}})")
                                .value());
                    f.run("batch", json::Value::object({{"steps", steps}}));
                    f.settle();
                    f.to(kSecond * 3 / 2);
                    const auto out = f.stop();
                    const double before = double(out.at(std::size_t(kSecond - 1)));
                    if (preserved)  // (Too low a note for a stretch to know where it is in it.)
                        CHECK(std::fabs(before) > .05);
                    else
                        CHECK(std::fabs(before - wave(from)) < 1e-2);
                    if (muted) CHECK(out.at(std::size_t(kSecond * 3 / 2 - 1)) == 0);
                    float step = 0;
                    for (std::size_t i = kSecond / 2; i < kSecond * 3 / 2; ++i)
                        step = std::max(step, std::fabs(out[i] - out[i - 1]));
                    CHECK(step < 0.5 * 1.6 / 144);
                }
}

TEST_CASE("a freeze under the playhead, an edit of it and its end make no step" *
          doctest::description("rt")) {
    struct Edit {
        const char* name;
        std::vector<std::pair<const char*, const char*>> before, edit;
        double from, to;
    };
    const char* const track = R"({"track": "tr_1"})";
    const Edit edits[] = {
        {"frozen", {}, {{"track.freeze", track}}, 1, 1},
        {"thawed", {{"track.freeze", track}}, {{"track.unfreeze", track}}, 1, 1},
        {"thawed by an undo", {{"track.freeze", track}}, {{"history.undo", "{}"}}, 1, 1},
        {"removed", {{"track.freeze", track}}, {{"track.remove", track}}, 1, 0},
    };
    // What a thawed track plays through a late effect is there only once that has filled.
    for (const EngineOptions& options : kExecutors)
        for (const Edit& edit : edits)
            for (const int late : {0, 64}) {
                INFO(std::string(edit.name)
                     << ", anticipative " << options.anticipative << ", workers " << options.workers
                     << ", late " << late);
                Playing f;
                f.run("track.add", "{}");
                f.add("tr_1", 0);
                f.run("fx.add", R"({"track": "tr_1", "plugin": "Test Gain"})");
                if (late)
                    f.run("fx.patch.merge",
                          R"({"fx": "fx_1", "patch": {"params": {"latency": "short"}}})");
                for (const auto& [name, args] : edit.before) f.run(name, args);
                f.play(options);
                f.to(kSecond);
                for (const auto& [name, args] : edit.edit) f.run(name, args);
                f.settle();
                f.to(kSecond * 3 / 2);
                const auto out = f.stop();
                const auto off = [&](std::int64_t i, double times) {
                    return std::fabs(double(out.at(std::size_t(i))) -
                                     times * wave(double(i - late) / kSecond));
                };
                CHECK(off(kSecond - 1, edit.from) < 1e-3);
                CHECK(off(kSecond * 3 / 2 - 1, edit.to) < 1e-3);
                float step = 0;
                for (std::size_t i = kSecond / 2; i < kSecond * 3 / 2; ++i)
                    step = std::max(step, std::fabs(out[i] - out[i - 1]));
                CHECK(step < 0.5 * 1.6 / 144);
            }
}

TEST_CASE("a frozen track that the others have to wait for makes no step" *
          doctest::description("rt")) {
    // Another track's latency has the print read from an earlier place. What a send takes from
    // before the effects is in the print's other channels.
    for (const EngineOptions& options : kExecutors)
        for (const bool sent : {false, true})
            for (const bool added : {true, false}) {
                INFO((sent ? "sent" : "itself")
                     << (added ? ", added" : ", removed") << ", anticipative "
                     << options.anticipative << ", workers " << options.workers);
                Playing f;
                f.run("track.add", "{}");
                f.run("track.add", R"({"type": "buss"})");
                f.add("tr_1", 0);
                if (sent) {
                    f.run("route.add", R"({"from": "tr_1", "to": "tr_2", "tap": "pre_fx"})");
                    f.run("track.set", R"({"track": "tr_1", "volume_db": -120})");
                }
                f.run("track.freeze", R"({"track": "tr_1"})");
                f.run("track.add", "{}");
                const char* const late =
                    R"({"track": "tr_3", "plugin": "Test Gain",
                        "patch": {"params": {"latency": "short"}}})";
                if (!added) f.run("fx.add", late);
                f.play(options);
                f.to(kSecond / 2);
                // In the steepest part of the wave.
                if (added)
                    f.run("fx.add", late);
                else
                    f.run("fx.remove", R"({"fx": "fx_1"})");
                f.settle();
                f.to(kSecond);
                const auto out = f.stop();
                CHECK(std::fabs(double(out.at(kSecond - 1)) - wave(1)) < 1e-3);
                float step = 0;
                for (std::size_t i = kSecond / 4; i < kSecond; ++i)
                    step = std::max(step, std::fabs(out[i] - out[i - 1]));
                CHECK(step < 1e-4);  // (The wave itself has 2e-5, the 64 frames 1e-3.)
            }
}

TEST_CASE("a frozen track goes round a loop once a playrate was set") {
    // A plan with a playrate counts the device's frames, which go on through a loop.
    for (const EngineOptions& options : kExecutors) {
        INFO("anticipative " << options.anticipative << ", workers " << options.workers);
        Playing f;
        f.run("track.add", "{}");
        f.add("tr_1", 0);
        f.run("transport.loop", R"({"start_seconds": 0.5, "end_seconds": 1, "enabled": true})");
        f.start(options);
        f.run("transport.playrate.set", R"({"rate": 0.8})");
        f.run("transport.playrate.set", R"({"rate": 1})");
        f.run("track.freeze", R"({"track": "tr_1"})");
        f.settle();
        f.run("transport.play");
        f.to(3 * kSecond);
        const auto out = f.stop();
        double off = 0;
        for (std::int64_t i = 0; i < 3 * kSecond; ++i) {
            const auto song = i < kSecond ? i : kSecond / 2 + i % (kSecond / 2);
            off = std::max(off,
                           std::fabs(double(out[std::size_t(i)]) - wave(double(song) / kSecond)));
        }
        CHECK(off < 1e-3);
    }
}

TEST_CASE("an edit makes no step where the end of a loop's pass is still to be heard" *
          doctest::description("rt")) {
    // The song goes back after a second. The track is heard that much later than the transport for
    // another's effects, so an edit in the first blocks of the second pass meets the first one's
    // last item. The tone begins and ends at 0 in each pass, also half a period later.
    constexpr std::int64_t kWait = 20 * 64;
    const auto tone = [](double at) { return 0.25 * std::sin(8 * std::numbers::pi * at); };
    struct Edit {
        const char *command, *args;
        bool heard = true, silences = false;
    };
    const Edit edits[] = {
        {"track.set", R"({"track": "tr_1", "name": "Voice"})", false},
        {"item.set", R"({"item": "it_2", "mute": true})", true, true},
        {"item.remove", R"({"item": "it_2"})", true, true},
        {"take.set", R"({"take": "tk_2", "start_offset": 0.125})"},
        {"transport.playrate.set", R"({"rate": 0.8, "preserve_pitch": false})"},
    };
    const auto played = [&](const EngineOptions& options, const Edit* edit, std::int64_t at,
                            bool plugins) {
        Playing f;
        f.run("track.add", "{}");
        f.run("track.add", "{}");
        f.add("tr_1", 0, tone, "tone.wav");
        if (plugins) f.run("fx.add", R"({"take": "tk_1", "plugin": "Test Gain"})");
        f.run("item.split", R"({"item": "it_1", "at": 3.5})");
        f.run("item.split", R"({"item": "it_2", "at": 4})");
        f.run("item.remove", R"({"item": "it_3"})");
        for (int i = 0; i < 20; ++i)
            f.run("fx.add", R"({"track": "tr_2", "plugin": "com.suppleaudio.test.gain", "patch":
                {"schema": "supple.test-gain-patch/1.0", "params": {"latency": "short"}}})");
        f.play(options);
        f.run("transport.loop", R"({"start_seconds": 0, "end_seconds": 2})");
        f.run("transport.seek", R"({"beat": 2})");
        f.to(at);
        if (edit) {
            f.run(edit->command, edit->args);
            f.settle();
        }
        f.to(3 * kSecond + kWait);
        return f.stop();
    };
    for (const bool plugins : {false, true})
        for (const EngineOptions& options : kExecutors) {
            const auto plain = played(options, nullptr, kSecond, plugins);
            REQUIRE(plain.size() >= std::size_t(3 * kSecond + kWait));
            for (const std::int64_t i : {kSecond, kSecond + 2 * kWait}) {
                const double at = double(i - kWait) / kSecond + 1;
                CHECK(std::fabs(double(plain[std::size_t(i)]) - tone(at)) < 1e-3);
            }
            // What is rendered ahead is so by up to 9600 frames.
            const std::int64_t first = kSecond - (options.anticipative ? 9600 : 0);
            for (std::int64_t at = first; at < first + kWait; at += 2 * kBlock)
                for (const Edit& edit : edits) {
                    INFO(std::string(edit.command)
                         << " " << std::string(edit.args) << " at " << at << ", plug-ins "
                         << plugins << ", anticipative " << options.anticipative << ", workers "
                         << options.workers);
                    const auto out = played(options, &edit, at, plugins);
                    if (!edit.heard) {
                        CHECK((out == plain));
                        continue;
                    }
                    float step = 0;
                    for (std::size_t i = kSecond / 2; i < kSecond * 3 / 2; ++i)
                        step = std::max(step, std::fabs(out[i] - out[i - 1]));
                    CHECK(step < 0.5 * 1.6 / 144);
                    if (edit.silences) CHECK(out.at(std::size_t(3 * kSecond + kWait - 1)) == 0);
                }
        }
}

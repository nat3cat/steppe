// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Launched clips, and a capture of them, when the tempo changes while they play.
#include <thread>

#include "launcher/clip_player_support.h"

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;

namespace {
constexpr std::uint32_t kBlock = 240;

void tempo(Project& p, double bpm) {
    p.run("tempo.set",
          R"({"audio": "stretch", "points": [{"beat": 0, "bpm": )" + std::to_string(bpm) + "}]}");
    // The song goes on in the old tempo until its audio is there in the new one.
    while (p.app->preparingAudio()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        p.app->tick();
    }
}
// The song's beat now, and where in its bar-long clip each track is, in beats at `bpm`.
struct Now {
    double beat = 0, midi = 0, audio = 0;
};
Now now(Project& p, double bpm) {
    const auto state = p.run("launch.state", "{}");
    const auto& tracks = state.find("tracks")->asArray();
    REQUIRE(tracks.size() == 2);
    for (const auto& t : tracks) REQUIRE(t.find("plays")->asString() == "clip");
    return {p.run("transport.get", "{}")["beat"].asDouble(), tracks[0].find("position")->asDouble(),
            tracks[1].find("position")->asDouble() * bpm / 60};
}
// tr_1 plays a note on the first beat of a clip of a bar, tr_2 a bar of audio.
void barClips(Project& p) {
    p.run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.sine"})");
    p.run("clip.add", R"({"track": "tr_1", "scene": "sc_1",
                          "notation": "voice bass; 1: C4:s r:s r:e r:q r:h"})");
    p.run("track.add", R"({"name": "Loop"})");
    auto args = j(R"({"track": "tr_2", "scene": "sc_1"})");
    args["audio_file"] = p.ramp("bar.wav", 4 * kBeat).string();
    p.runArgs("clip.add", args);
    p.run("track.set", R"({"track": "tr_2", "mute": true})");
    p.run("clip.set", R"({"clip": "cl_1", "quantize": "beat"})");
    p.run("clip.set", R"({"clip": "cl_2", "quantize": "beat"})");
}
}  // namespace

TEST_CASE("launched clips stay on their beats when the tempo changes" *
          doctest::description("rt")) {
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}})
        for (const double bpm : {80., 150.}) {
            INFO("anticipative " << options.anticipative << ", " << bpm << " bpm");
            Project p;
            barClips(p);
            AppLive live(p, options, kBlock, 48000 * 12);
            REQUIRE(p.app->transport().play());
            live.until(100080);                           // beat 4.17
            p.run("launch.clip", R"({"clip": "cl_1"})");  // on beat 5
            p.run("launch.clip", R"({"clip": "cl_2"})");
            live.until(7 * kBeat + 4800);
            const Now before = now(p, 120);
            CHECK(before.midi == doctest::Approx(before.beat - 5).epsilon(1e-6));
            CHECK(before.audio == doctest::Approx(before.beat - 5).epsilon(1e-6));
            tempo(p, bpm);
            // The song and what is launched stay where they were, now and as they go on.
            for (const std::int64_t later : {0, 480, 96000}) {
                CAPTURE(later);
                live.until(7 * kBeat + 4800 + later);
                const Now after = now(p, bpm);
                CHECK(after.midi == doctest::Approx(std::fmod(after.beat - 5, 4)).epsilon(1e-6));
                CHECK(after.audio == doctest::Approx(std::fmod(after.beat - 5, 4)).epsilon(1e-3));
            }
            live.until(48000 * 10);
            const auto out = live.stop();
            // The clip's note comes again each bar of the new tempo, from beat 9 on.
            std::vector<std::int64_t> onsets;
            std::int64_t quiet = 0;
            for (std::size_t i = 7 * kBeat + 4800; i < std::size_t{48000} * 10; ++i) {
                if (std::fabs(out[i]) < 1e-5f) {
                    ++quiet;
                    continue;
                }
                if (quiet > 2000) onsets.push_back(static_cast<std::int64_t>(i));
                quiet = 0;
            }
            const double beat = 60 / bpm * 48000;
            REQUIRE(onsets.size() >= 2);
            const double first = 7 * kBeat + 4800 + (9 - before.beat) * beat;
            CHECK(std::fabs(static_cast<double>(onsets[0]) - first) <
                  9600 * std::fabs(beat / kBeat - 1) + 480);
            for (std::size_t i = 1; i < onsets.size(); ++i)
                CHECK(std::fabs(static_cast<double>(onsets[i] - onsets[i - 1]) - 4 * beat) <= 1);
        }
}

TEST_CASE("a tempo change does not end a capture of launches, and moves the loop after it" *
          doctest::description("rt")) {
    Project p;
    barClips(p);
    AppLive live(p, kInCallback, kBlock, 48000 * 8);
    p.run("transport.loop", R"({"start_bar": 9, "end_bar": 11})");
    REQUIRE(p.app->transport().play());
    p.run("launch.capture", R"({"on": true})");
    live.until(9600);
    p.run("launch.clip", R"({"clip": "cl_1"})");
    live.until(48000);
    tempo(p, 100);
    live.until(96000);
    CHECK(p.run("launch.state", "{}")["capturing"].asBool());
    // What is captured lies in the seconds of the tempo it began with.
    CHECK(p.app->transport().loop().start == 16);
    CHECK(p.run("transport.get", "{}")["seconds"].asDouble() == doctest::Approx(2));
    p.run("launch.capture", R"({"on": false})");
    live.until(97200);
    CHECK(p.app->transport().loop().start == doctest::Approx(32 * .6));
    CHECK(p.app->engine()->loop().start == std::llround(32 * .6 * 48000));
    p.run("launch.commit", "{}");
    (void)live.stop();
}

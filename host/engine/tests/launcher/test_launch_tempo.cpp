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

void tempo(Project& p, const std::string& points, const char* audio = "stretch") {
    p.run("tempo.set", R"({"audio": ")" + std::string(audio) + R"(", "points": [)" + points + "]}");
    // The song goes on in the old tempo until its audio is there in the new one.
    while (p.app->preparingAudio()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        p.app->tick();
    }
}
std::string point(double bpm, double beat = 0) {
    return R"({"beat": )" + std::to_string(beat) + R"(, "bpm": )" + std::to_string(bpm) + "}";
}
void tempo(Project& p, double bpm) { tempo(p, point(bpm)); }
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
// tr_1 plays a note on the first beat of a clip of a bar, tr_2 a bar of `audio`, which is not heard
// unless it is the one to listen to.
void barClips(Project& p, const fs::path& audio, bool hearAudio = false) {
    p.run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.sine"})");
    p.run("clip.add", R"({"track": "tr_1", "scene": "sc_1",
                          "notation": "voice bass; 1: C4:s r:s r:e r:q r:h"})");
    p.run("track.add", R"({"name": "Loop"})");
    auto args = j(R"({"track": "tr_2", "scene": "sc_1"})");
    args["audio_file"] = audio.string();
    p.runArgs("clip.add", args);
    p.run("track.set",
          std::string(R"({"mute": true, "track": ")") + (hearAudio ? "tr_1" : "tr_2") + "\"}");
    p.run("clip.set", R"({"clip": "cl_1", "quantize": "beat"})");
    p.run("clip.set", R"({"clip": "cl_2", "quantize": "beat"})");
}
void barClips(Project& p) { barClips(p, p.ramp("bar.wav", 4 * kBeat)); }
// A bar whose first tenth of a second sounds.
fs::path burst(Project& p) {
    audio::AudioData a;
    a.sampleRate = 48000;
    a.channels.assign(1, std::vector<float>(4 * kBeat));
    for (std::size_t k = 0; k < 4800; ++k)
        a.channels[0][k] = static_cast<float>(.5 * std::sin(double(k) * 2 * 3.14159265 / 200));
    const auto path = p.root / "burst.wav";
    REQUIRE(audio::writeWav(path, a));
    return path;
}
void launchBoth(Project& p) {
    p.run("launch.clip", R"({"clip": "cl_1"})");
    p.run("launch.clip", R"({"clip": "cl_2"})");
}
// Where the output comes up from a silence of 2000 frames.
std::vector<std::int64_t> onsets(const std::vector<float>& out, std::int64_t from,
                                 std::int64_t to) {
    std::vector<std::int64_t> all;
    std::int64_t quiet = 0;
    for (auto i = static_cast<std::size_t>(from); i < static_cast<std::size_t>(to); ++i) {
        if (std::fabs(out[i]) < 1e-3f) {
            ++quiet;
            continue;
        }
        if (quiet > 2000) all.push_back(static_cast<std::int64_t>(i));
        quiet = 0;
    }
    return all;
}
const EngineOptions kExecutors[] = {kInCallback, EngineOptions{.workers = 0}};
}  // namespace

TEST_CASE("launched clips begin a song in another tempo on the beats they had" *
          doctest::description("rt")) {
    for (const EngineOptions& options : kExecutors)
        for (const bool hearAudio : {false, true}) {
            INFO("anticipative " << options.anticipative << ", audio " << hearAudio);
            Project p;
            barClips(p, burst(p), hearAudio);
            AppLive live(p, options, kBlock, 48000 * 14);
            REQUIRE(p.app->transport().play());
            live.until(7 * kBeat + 12000);
            launchBoth(p);  // on beat 8
            live.until(10 * kBeat);
            REQUIRE(p.app->transport().stop());
            live.until(10 * kBeat + 4800);
            tempo(p, 100);
            REQUIRE(p.app->transport().play());
            const std::int64_t start = live.cycles * kBlock;
            for (const std::int64_t later : {0, 4800, 96000}) {
                live.until(start + later);
                const Now at = now(p, 100);
                CAPTURE(at.beat);
                CHECK(at.midi == doctest::Approx(std::fmod(at.beat, 4)).epsilon(1e-6));
                CHECK(at.audio == doctest::Approx(std::fmod(at.beat, 4)).epsilon(1e-3));
            }
            live.until(start + 48000 * 6);
            // Each bar of 2.4 seconds begins with what the clip begins with. (It was silent
            // before.)
            const auto heard = onsets(live.stop(), start - 4000, start + 48000 * 6);
            REQUIRE(heard.size() == 3);
            for (std::size_t bar = 0; bar < heard.size(); ++bar)
                CHECK(std::abs(heard[bar] - start - std::int64_t(bar) * 115200) < 2400);
        }
}

TEST_CASE("a launch that waits keeps its beat when the tempo before it changes" *
          doctest::description("rt")) {
    for (const EngineOptions& options : kExecutors)
        for (const bool hearAudio : {false, true}) {
            INFO("anticipative " << options.anticipative << ", audio " << hearAudio);
            Project p;
            barClips(p, burst(p), hearAudio);
            p.run("clip.set", R"({"clip": "cl_1", "quantize": "bar"})");
            p.run("clip.set", R"({"clip": "cl_2", "quantize": "bar"})");
            AppLive live(p, options, kBlock, 48000 * 8);
            REQUIRE(p.app->transport().play());
            live.until(5 * kBeat);
            launchBoth(p);  // on beat 8
            tempo(p, point(120) + "," + point(60, 6));
            live.until(48000 * 6);
            const Now at = now(p, 120);
            CHECK(at.midi == doctest::Approx(at.beat - 8).epsilon(1e-6));
            // Beat 8 is two seconds behind the sixth, which is in the third.
            const auto heard = onsets(live.stop(), 5 * kBeat, 48000 * 6);
            REQUIRE(heard.size() >= 1);
            CHECK(std::abs(heard[0] - 48000 * 5) < 4800);
        }
}

TEST_CASE("another tempo further on in the song leaves what is launched as it sounds" *
          doctest::description("rt")) {
    for (const EngineOptions& options : kExecutors) {
        INFO("anticipative " << options.anticipative);
        std::vector<float> heard[2];
        for (const bool edited : {false, true}) {
            Project p;
            barClips(p);
            p.run("track.set", R"({"track": "tr_2", "mute": false})");
            AppLive live(p, options, kBlock, 48000 * 8);
            REQUIRE(p.app->transport().play());
            live.until(7 * kBeat + 12000);
            launchBoth(p);  // on beat 8
            live.until(9 * kBeat);
            REQUIRE(p.app->transport().seek(.25));  // in front of it
            live.until(10 * kBeat);                 // beat 1.5
            const auto epoch = epochForTests(*p.app->engine());
            if (edited) tempo(p, point(120) + "," + point(60, 6));
            CHECK(epochForTests(*p.app->engine()) == epoch);  // the song wasn't moved for it
            live.until(14 * kBeat);                           // beat 5.5
            const Now at = now(p, 120);
            CHECK(at.audio == doctest::Approx(std::fmod(at.beat, 4)).epsilon(1e-3));
            CHECK(at.midi == doctest::Approx(std::fmod(at.beat, 4)).epsilon(1e-6));
            heard[edited] = live.stop();
        }
        CHECK(differences(heard[0], 0, heard[1], 14 * kBeat) == "no frame differs");
    }
}

TEST_CASE("a clip that the tempo does not stretch plays on where it is" *
          doctest::description("rt")) {
    for (const EngineOptions& options : kExecutors)
        for (const char* playrate : {"", R"({"rate": 1.25, "preserve_pitch": false})",
                                     R"({"rate": 1.25, "preserve_pitch": true})"})
            for (const double bpm : {60., 200.}) {
                INFO("anticipative " << options.anticipative << ", " << bpm << " bpm " << playrate);
                Project p;
                barClips(p);
                p.run("track.set", R"({"track": "tr_1", "mute": true})");
                p.run("track.set", R"({"track": "tr_2", "mute": false})");
                const double rate = *playrate ? 1.25 : 1;
                if (*playrate) p.run("transport.playrate.set", playrate);
                AppLive live(p, options, kBlock, 48000 * 12);
                REQUIRE(p.app->transport().play());
                live.until(std::llround(4.1 * kBeat / rate));
                launchBoth(p);  // on beat 5
                live.until(std::llround(8 * kBeat / rate));
                const Now before = now(p, 120);
                CHECK(before.audio == doctest::Approx(before.beat - 5).epsilon(1e-3));
                tempo(p, point(bpm), "keep");
                const Now after = now(p, 120);  // the audio's place in beats that it lasts
                CHECK(std::fabs(after.beat - before.beat) < .05);
                CHECK(std::fabs(after.audio - before.audio) < .05);
                CHECK(after.midi == doctest::Approx(after.beat - 5).epsilon(1e-6));
                live.until(std::llround(9 * kBeat / rate));
                const Now later = now(p, 120);
                // Audio goes on in seconds, notes in beats; both go round in four.
                const double seconds = (later.beat - after.beat) * 60 / bpm;
                CHECK(std::fabs(std::remainder(later.audio - after.audio - seconds * 2, 4)) < 5e-3);
                CHECK(later.midi == doctest::Approx(std::fmod(later.beat - 5, 4)).epsilon(1e-6));
                // And so does a tempo that comes back, or a third.
                tempo(p, point(97), "keep");
                const Now third = now(p, 120);
                CHECK(std::fabs(third.audio - later.audio) < .05);
                (void)live.stop();
            }
}

TEST_CASE("launched clips stay on their beats when the tempo changes" *
          doctest::description("rt")) {
    for (const EngineOptions& options : kExecutors)
        for (const double bpm : {80., 150.}) {
            INFO("anticipative " << options.anticipative << ", " << bpm << " bpm");
            Project p;
            barClips(p);
            AppLive live(p, options, kBlock, 48000 * 12);
            REQUIRE(p.app->transport().play());
            live.until(100080);  // beat 4.17
            launchBoth(p);       // on beat 5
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
            const auto notes = onsets(out, 7 * kBeat + 4800, 48000 * 10);
            const double beat = 60 / bpm * 48000;
            REQUIRE(notes.size() >= 2);
            const double first = 7 * kBeat + 4800 + (9 - before.beat) * beat;
            CHECK(std::fabs(static_cast<double>(notes[0]) - first) <
                  9600 * std::fabs(beat / kBeat - 1) + 480);
            for (std::size_t i = 1; i < notes.size(); ++i)
                CHECK(std::fabs(static_cast<double>(notes[i] - notes[i - 1]) - 4 * beat) <= 1);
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

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Launched clips, and a capture of them, when the tempo changes while they play.
#include <supple/test/result.h>

#include <algorithm>
#include <compare>
#include <functional>
#include <set>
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

TEST_CASE("a tempo that leaves the song at its seconds leaves what is launched where it is" *
          doctest::description("rt")) {
    for (const EngineOptions& options : kExecutors)
        for (const bool record : {false, true})
            for (const double bpm : {90., 150.}) {
                INFO("anticipative " << options.anticipative << ", recording " << record << ", "
                                     << bpm << " bpm");
                Project p;
                barClips(p);
                if (record) {
                    p.run("track.add", R"({"name": "Take"})");
                    p.run("track.set", R"({"track": "tr_3", "armed": true, "record_midi": "*"})");
                } else {
                    p.run("project.set", R"({"timebase": "time"})");
                }
                AppLive live(p, options, kBlock, 48000 * 20);
                p.run(record ? "transport.record" : "transport.play", "{}");
                live.until(9 * kBeat + 4800);
                launchBoth(p);  // on beat 10
                live.until(13 * kBeat);
                const std::int64_t from = live.cycles * kBlock;
                const Now before = now(p, 120);
                CHECK(before.midi == doctest::Approx(before.beat - 10).epsilon(1e-6));
                tempo(p, bpm);
                // The song is at the same second, which is another beat.
                CHECK(now(p, bpm).beat == doctest::Approx(before.beat * bpm / 120).epsilon(1e-3));
                live.until(from + 96000);
                const Now after = now(p, bpm);
                // They go on from there in the new tempo, once what was rendered ahead has played.
                const double beats = 96000 * bpm / 60 / 48000;
                const double late = options.anticipative ? .5 * std::fabs(bpm / 120 - 1) : .01;
                const double gone = std::remainder(after.midi - before.midi - beats, 4);
                CHECK(std::fabs(gone) < late);
                CHECK(std::fabs(std::remainder(after.audio - after.midi, 4)) < 2e-3);
                // A clip launched now joins them.
                p.run("launch.clip", R"({"clip": "cl_1"})");
                live.until(from + 144000);
                const Now joined = now(p, bpm);
                CHECK(std::fabs(std::remainder(joined.audio - joined.midi, 1)) < 2e-3);
                // Where the song begins again, all are on its beats.
                p.run("transport.stop", "{}");
                live.until(from + 144000 + 4800);
                p.run("transport.seek", R"({"beat": 0})");
                p.run("transport.play", "{}");
                live.until(from + 192000);
                const Now again = now(p, bpm);
                CHECK(std::fabs(std::remainder(again.midi - again.beat, 1)) < 1e-6);
                CHECK(std::fabs(std::remainder(again.audio - again.beat, 1)) < 2e-3);
                const auto out = live.stop();
                // The clip's note comes on every fourth beat: the first two from beat 10 on, and
                // the third as far on as was left of the bar.
                const auto notes = onsets(out, 9 * kBeat, from + 96000);
                REQUIRE(notes.size() >= 2);
                CHECK(std::abs(notes[0] - 10 * kBeat) < 480);
                const double left = 4 - before.midi;
                CHECK(std::fabs(double(notes[1] - from) - left * 60 / bpm * 48000) <
                      (options.anticipative ? 16384 * std::fabs(120 / bpm - 1) : 0) + 480);
            }
}

TEST_CASE("a clip launched while a tempo waits for its frame starts at its beginning" *
          doctest::description("rt")) {
    // Under a playrate a plan takes over on a frame a little ahead. A launch at once comes before
    // it, in the tempo that still plays.
    for (const EngineOptions& options : kExecutors) {
        INFO("anticipative " << options.anticipative);
        Project p;
        barClips(p);
        p.run("project.set", R"({"timebase": "time"})");
        p.run("transport.playrate.set", R"({"rate": 0.75, "preserve_pitch": false})");
        AppLive live(p, options, kBlock, 48000 * 16);
        constexpr std::int64_t beat = kBeat * 4 / 3;  // of the output
        REQUIRE(p.app->transport().play());
        live.until(5 * beat + 4800);
        launchBoth(p);  // on beat 6
        live.until(7 * beat + 9600);
        p.run("clip.set", R"({"clip": "cl_1", "quantize": "none"})");
        tempo(p, 90);
        const std::int64_t from = live.cycles * kBlock;
        p.run("launch.clip", R"({"clip": "cl_1"})");
        live.until(from + 6 * beat);
        CHECK(p.app->engine()->processErrors() == 0);
        // Its note, and again a bar of 90 bpm later.
        const auto notes = onsets(live.stop(), from - 4000, from + 6 * beat);
        REQUIRE(notes.size() == 2);
        CHECK(notes[0] - from < 24000);
        CHECK(std::fabs(double(notes[1] - notes[0]) - 4 * beat * 120. / 90) < 4800);
    }
}

TEST_CASE("a tempo change leaves a capture of launches running, on the beat where it is" *
          doctest::description("rt")) {
    for (const EngineOptions& options : kExecutors)
        for (const bool onBar : {false, true}) {
            INFO("anticipative " << options.anticipative << ", ended on a bar " << onBar);
            Project p;
            barClips(p);
            AppLive live(p, options, kBlock, 48000 * 8);
            p.run("transport.loop", R"({"start_bar": 9, "end_bar": 11})");
            p.run("launch.capture", R"({"on": true})");
            REQUIRE(p.app->transport().play());
            live.until(9600);
            p.run("launch.clip", R"({"clip": "cl_1"})");
            live.until(48000);
            tempo(p, 100);
            const auto beat = [&] { return p.run("transport.get", "{}")["beat"].asDouble(); };
            CHECK(beat() == doctest::Approx(2).epsilon(1e-2));
            // (A boundary further on than what is rendered ahead.)
            const std::int64_t further = onBar ? 24000 : 48000;
            live.until(48000 + further);
            CHECK(p.run("launch.state", "{}")["capturing"].asBool());
            CHECK(beat() == doctest::Approx(2 + double(further) / 28800).epsilon(1e-2));
            CHECK(p.app->transport().loop().start == doctest::Approx(32 * .6));
            CHECK(p.app->engine()->loop().start == std::llround(32 * .6 * 48000));
            double end = beat();
            if (onBar) {  // which comes in yet another tempo
                p.run("launch.capture", R"({"on": false, "quantize": "bar"})");
                tempo(p, 60);
                CHECK(p.run("launch.state", "{}")["capturing"].asBool());
                live.until(48000 + further + 72000);
                end = 4;
            } else {
                p.run("launch.capture", R"({"on": false})");
            }
            CHECK_FALSE(p.run("launch.state", "{}")["capturing"].asBool());
            const auto view = p.app->captures().current();
            REQUIRE(view);
            CHECK(view->startBeat == doctest::Approx(0));
            CHECK(view->endBeat == doctest::Approx(end).epsilon(onBar ? 1e-6 : 1e-3));
            (void)live.stop();
        }
}

namespace {
// An item of a track, with where in what it plays it begins: in beats, or for audio in seconds
// as it is played.
struct Laid {
    std::string track;
    double from = 0, length = 0, into = 0;
    auto operator<=>(const Laid&) const = default;
};
std::vector<Laid> laid(Project& p) {
    std::vector<Laid> out;
    const model::Session s = p.app->head();
    for (const auto& e : s.items) {
        const model::Take& take = *s.takes.find(*e.value->activeTake);
        out.push_back({e.value->track.str(), e.value->position, e.value->length,
                       take.startOffset / take.playrate});
    }
    std::ranges::sort(out);
    return out;
}
// Both clips launched on beat 4 and on beat 12 the second one stopped, captured from beat
// `from` to beat 19.3, with a loop of beats 3 to 11 or without one. `then` comes while the engine
// still runs.
void captured(Project& p, const EngineOptions& options, double from, bool loop,
              const std::function<void()>& then = {}) {
    AppLive live(p, options, kBlock, 48000 * 11);
    if (loop) p.run("transport.loop", R"({"start_beat": 3, "end_beat": 11})");
    if (from == 0) p.run("launch.capture", R"({"on": true})");
    REQUIRE(p.app->transport().play());
    live.until(std::llround(3.5 * kBeat));
    launchBoth(p);
    if (from > 0) {
        live.until(std::llround(from * kBeat));
        p.run("launch.capture", R"({"on": true})");
    }
    live.until(std::llround(8.5 * kBeat));
    p.run("launch.stop", R"({"track": "tr_2"})");
    live.until(std::llround(19.3 * kBeat));
    p.run("launch.capture", R"({"on": false})");
    REQUIRE(p.app->transport().stop());
    if (then) then();
    (void)live.stop();
}
}  // namespace

TEST_CASE("a capture is laid on the beats it was played on, whatever the tempo is by then" *
          doctest::description("rt")) {
    for (const EngineOptions& options : kExecutors)
        for (const bool loop : {false, true})
            for (const double from : {0., 6.25})
                for (const double bpm : {60., 97.3, 200.}) {
                    INFO("anticipative " << options.anticipative << ", loop " << loop << ", from "
                                         << from << ", " << bpm << " bpm");
                    std::vector<Laid> items[2];
                    double starts[2], ends[2];
                    for (const bool tempoFirst : {false, true}) {
                        Project p;
                        barClips(p);
                        p.run("clip.set", R"({"clip": "cl_1", "quantize": "bar"})");
                        captured(p, options, from, loop);
                        if (tempoFirst) tempo(p, bpm);
                        const auto view = p.app->captures().current();
                        REQUIRE(view);
                        auto done = p.run("launch.commit", "{}");
                        CHECK(view->startBeat == doctest::Approx(done["from"].asDouble()));
                        CHECK(view->endBeat == doctest::Approx(done["to"].asDouble()));
                        starts[tempoFirst] = done["from"].asDouble();
                        ends[tempoFirst] = done["to"].asDouble();
                        if (!tempoFirst) tempo(p, bpm);
                        items[tempoFirst] = laid(p);
                    }
                    CHECK(std::fabs(starts[0] - starts[1]) < 1e-3);
                    CHECK(std::fabs(ends[0] - ends[1]) < 1e-3);
                    REQUIRE(items[0].size() == items[1].size());
                    CHECK(items[0].size() >= 2);
                    // A clip that was stopped fades for 5 ms, which are a hundredth of a beat at
                    // 120.
                    const double fade = .01 * std::fabs(bpm / 120 - 1);
                    for (std::size_t i = 0; i < items[0].size(); ++i) {
                        const Laid &a = items[0][i], &b = items[1][i];
                        CAPTURE(i);
                        CHECK(a.track == b.track);
                        CHECK(std::fabs(a.from - b.from) < 1e-3);
                        CHECK(std::fabs(a.length - b.length) < 1e-3 + fade);
                        CHECK(std::fabs(a.into - b.into) < 1e-3);
                    }
                }
}

TEST_CASE(
    "a capture begun while a tempo waits for its audio is laid on the beats it was played on" *
    doctest::description("rt")) {
    for (const EngineOptions& options : kExecutors)
        for (const bool arrives : {false, true}) {
            INFO("anticipative " << options.anticipative << ", the tempo arrives " << arrives);
            Project p;
            barClips(p);
            AppLive live(p, options, kBlock, 48000 * 8);
            REQUIRE(p.app->transport().play());
            live.until(std::llround(3.5 * kBeat));
            launchBoth(p);  // on beat 4
            live.until(5 * kBeat);
            // Only a tick brings the new tempo in.
            p.run("tempo.set", R"({"audio": "stretch", "points": [)" + point(60) + "]}");
            REQUIRE(p.app->preparingAudio());
            p.run("launch.capture", R"({"on": true})");
            live.advance(6 * kBeat);
            double end = 8;
            if (arrives) {
                while (p.app->preparingAudio()) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    p.app->tick();
                }
                live.until(8 * kBeat);  // a second, and so a beat
                end = 7;
            } else {
                live.advance(8 * kBeat);
                REQUIRE(p.app->preparingAudio());
            }
            p.run("launch.capture", R"({"on": false})");
            const auto view = p.app->captures().current();
            REQUIRE(view);
            CHECK(view->startBeat == doctest::Approx(5).epsilon(1e-3));
            CHECK(view->endBeat == doctest::Approx(end).epsilon(1e-3));
            p.run("transport.stop", "{}");
            p.run("launch.commit", "{}");
            const auto items = laid(p);
            REQUIRE(items.size() == 2);
            for (const Laid& item : items) {
                CAPTURE(item.track);
                CHECK(item.from == doctest::Approx(5).epsilon(1e-3));
                CHECK(item.length == doctest::Approx(end - 5).epsilon(1e-2));
            }
            (void)live.stop();
        }
}

TEST_CASE("a capture ends at its bar though nobody draws a window, and holds no later edit" *
          doctest::description("rt")) {
    for (const EngineOptions& options : kExecutors) {
        INFO("anticipative " << options.anticipative);
        Project p;
        barClips(p);
        AppLive live(p, options, kBlock, 48000 * 6);
        std::uint64_t now = 10'000;
        p.app->setFixedClock(now);
        p.run("launch.capture", R"({"on": true})");
        REQUIRE(p.app->transport().play());
        live.until(9600);
        launchBoth(p);
        live.until(5 * kBeat);
        p.run("launch.capture", R"({"on": false, "quantize": "bar"})");
        CHECK(p.run("launch.state", "{}")["capturing"].asBool());
        // The app ticks when it says that something is due.
        while (live.cycles * kBlock < 9 * kBeat) {
            live.advance((live.cycles + 1) * kBlock);
            p.app->setFixedClock(now += kBlock / 48);
            if (p.app->nextServiceDelayMs() == 0) p.app->tick();
        }
        p.run("track.set", R"({"track": "tr_1", "name": "Bass"})");
        const auto view = p.app->captures().current();
        REQUIRE(view);
        CHECK(view->endBeat == doctest::Approx(8));
        CHECK_FALSE(view->capture.facts.edited);
        (void)live.stop();
    }
}

TEST_CASE("a captured clip at its own speed begins as it was heard to in another tempo" *
          doctest::description("rt")) {
    for (const double from : {0., 6.25})
        for (const double bpm : {60., 200.}) {
            INFO("from " << from << ", " << bpm << " bpm");
            Project p;
            barClips(p);
            p.run("clip.set", R"({"clip": "cl_1", "quantize": "bar"})");
            captured(p, kInCallback, from, false, [&] { tempo(p, point(bpm), "keep"); });
            p.run("launch.commit", "{}");
            const auto items = laid(p);
            const auto audio = std::ranges::find(items, "tr_2", &Laid::track);
            REQUIRE(audio != items.end());
            // Launched on beat 4, or 2.25 beats into it at 120.
            CHECK(std::fabs(audio->from - std::max(from, 4.)) < 1e-2);
            CHECK(std::fabs(audio->into - std::max(from - 4, 0.) / 2) < 1e-2);
        }
}

namespace {
// As captured(), but with the clips launched on beat 4, the first one again on beat 10, the second
// one stopped on beat 16 and the tempo at `bpm` from beat 7.3 and again from beat 12.6 on. What was
// heard, and the frame of it that the capture ended at.
struct Through {
    std::vector<float> heard;
    std::int64_t end = 0;
    std::vector<float> right;
};
Through through(Project& p, const EngineOptions& options, double from, bool loop,
                std::pair<double, double> bpm, const char* audio) {
    AppLive live(p, options, kBlock, 48000 * 14);
    double now = 120, beat = 0;
    const auto until = [&](double to) {
        live.until(live.cycles * kBlock + std::llround((to - beat) * 60 / now * 48000));
        beat = to;
    };
    const auto turn = [&](double to) {
        if (to != now) tempo(p, point(to), audio);
        now = to;
    };
    if (loop) p.run("transport.loop", R"({"start_beat": 3, "end_beat": 11})");
    if (from == 0) p.run("launch.capture", R"({"on": true})");
    REQUIRE(p.app->transport().play());
    until(3.5);
    p.run("launch.scene", R"({"scene": "sc_1"})");
    if (from > 0) {
        until(from);
        p.run("launch.capture", R"({"on": true})");
    }
    until(7.3);
    turn(bpm.first);
    until(9.3);
    p.run("launch.clip", R"({"clip": "cl_1"})");
    until(12.6);
    turn(bpm.second);
    until(14.5);
    p.run("launch.stop", R"({"track": "tr_2"})");
    until(19.3);
    p.run("launch.capture", R"({"on": false})");
    const std::int64_t end = live.cycles * kBlock;
    REQUIRE(p.app->transport().stop());
    auto heard = live.stop();
    return {std::move(heard), end, live.backend.capture().channels[1]};
}
}  // namespace

TEST_CASE("a capture through new tempos is laid as if it had been played in the last one" *
          doctest::description("rt")) {
    for (const EngineOptions& options : kExecutors)
        for (const bool loop : {false, true})
            for (const double from : {0., 6.25}) {
                INFO("anticipative " << options.anticipative << ", loop " << loop << ", from "
                                     << from);
                std::vector<Laid> items[2];
                double ends[2];
                for (const bool turned : {false, true}) {
                    Project p;
                    barClips(p);
                    const std::pair<double, double> bpm{turned ? 100 : 120, turned ? 80 : 120};
                    (void)through(p, options, from, loop, bpm, "stretch");
                    if (!turned) tempo(p, 80);
                    auto done = p.run("launch.commit", "{}");
                    ends[turned] = done["to"].asDouble();
                    items[turned] = laid(p);
                }
                CHECK(std::fabs(ends[0] - ends[1]) < .05);  // (each tempo comes at a block)
                REQUIRE(items[0].size() == items[1].size());
                CHECK(items[0].size() >= 2);
                for (std::size_t i = 0; i < items[0].size(); ++i) {
                    const Laid &a = items[0][i], &b = items[1][i];
                    CAPTURE(i);
                    CHECK(a.track == b.track);
                    CHECK(std::fabs(a.from - b.from) < .02);
                    CHECK(std::fabs(a.length - b.length) < .06);
                    CHECK(std::fabs(a.into - b.into) < .02);
                }
            }
}

TEST_CASE("what a capture through new tempos lays plays what was heard" *
          doctest::description("rt")) {
    // From the last tempo on: before it other beats lasted as long as these.
    for (const EngineOptions& options : kExecutors)
        for (const bool loop : {false, true})
            for (const bool hearAudio : {false, true}) {
                INFO("anticipative " << options.anticipative << ", loop " << loop << ", audio "
                                     << hearAudio);
                Project p;
                barClips(p, p.ramp("bar.wav", 4 * kBeat), hearAudio);
                const Through live = through(p, options, 0, loop, {100, 80}, "keep");
                const auto view = p.app->captures().current();
                REQUIRE(view);
                CHECK(view->endBeat == doctest::Approx(19.3).epsilon(1e-2));
                const auto done = p.run("launch.commit", "{}");
                // The tempo changes nothing of the scene, though its audio went on elsewhere.
                const json::Value* const sections = done.find("sections");
                REQUIRE(sections);
                REQUIRE(sections->asArray().size() == 1);
                CHECK(sections->at(0).find("start")->asDouble() == doctest::Approx(4));
                CHECK(sections->at(0).find("end")->asDouble() == doctest::Approx(10));
                const auto laidOut = arrangement(p, 19.3 * .75);
                const std::int64_t end = std::llround(view->endBeat * .75 * 48000);
                const double beat = 36000;
                double most = 0, loudest = 0;
                std::int64_t at = 0;
                for (std::int64_t k = std::llround(13.2 * beat); k < end - 300; ++k) {
                    // Beat 16 crossfades into silence, and a loop turns on beat 19.
                    if (std::abs(k - std::int64_t(16 * beat)) < 500 ||
                        std::abs(k - std::int64_t(19 * beat)) < 500)
                        continue;
                    const double heard = double(live.heard[std::size_t(live.end - end + k)]);
                    const double off = std::fabs(heard - double(laidOut[std::size_t(k)]));
                    loudest = std::max(loudest, std::fabs(heard));
                    if (off > most) most = off, at = k;
                }
                INFO("most at beat " << double(at) / beat);
                CHECK(loudest > .01);
                CHECK(most < 1e-5);
            }
}

TEST_CASE("what a capture lays plays what was heard where tempos left the song at its seconds" *
          doctest::description("rt")) {
    for (const EngineOptions& options : kExecutors)
        for (const bool loop : {false, true})
            for (const char* audio : {"keep", "stretch"})
                for (const bool hearAudio : {false, true}) {
                    INFO("anticipative " << options.anticipative << ", loop " << loop << ", "
                                         << std::string(audio) << ", audio " << hearAudio);
                    Project p;
                    barClips(p, p.ramp("bar.wav", 4 * kBeat), hearAudio);
                    p.run("project.set", R"({"timebase": "time"})");
                    const Through live = through(p, options, 0, loop, {100, 80}, audio);
                    const auto view = p.app->captures().current();
                    REQUIRE(view);
                    // 7.3 beats at 120, 5.3 at 100 and 6.7 at 80.
                    const double length = 7.3 * .5 + 5.3 * .6 + 6.7 * .75;
                    CHECK(view->endBeat == doctest::Approx(length / .75).epsilon(1e-2));
                    p.run("launch.commit", "{}");
                    const auto laidOut = arrangement(p, length);
                    const std::int64_t end = std::llround(view->endBeat * .75 * 48000);
                    // From the last tempo on: before it a beat lasted another time.
                    std::int64_t differ = 0;
                    double loudest = 0;
                    const auto from = std::llround((length - 6.7 * .75 + .4) * 48000);
                    for (std::int64_t k = from; k < end - 300; ++k) {
                        const double heard = double(live.heard[std::size_t(live.end - end + k)]);
                        loudest = std::max(loudest, std::fabs(heard));
                        if (std::fabs(heard - double(laidOut[std::size_t(k)])) > 1e-5) ++differ;
                    }
                    CHECK(loudest > .01);
                    CHECK(differ < 1000);  // where a clip fades into silence, and at a loop's turn
                    if (hearAudio) continue;
                    // Before it what is launched begins where it did, with its note.
                    const auto notes = onsets(laidOut, 0, from);
                    const auto heard = onsets(live.heard, live.end - end, live.end - end + from);
                    for (const double after : {0., 7.3 * .5 + 2 * .6}) {  // the launches of cl_1
                        const auto note = std::ranges::upper_bound(
                            heard, live.end - end + std::llround(after * 48000));
                        REQUIRE(note != heard.end());
                        CAPTURE(*note - (live.end - end));
                        CHECK(std::ranges::any_of(notes, [&](std::int64_t k) {
                            return std::abs(*note - (live.end - end) - k) < 300;
                        }));
                    }
                }
}

TEST_CASE("a capture through new tempos keeps a clip's controllers" * doctest::description("rt")) {
    // A pedal that is down from beat 2.5 into the next pass, a wheel and a bend. All are set again
    // before the tempos come: those start the instrument anew with what its clip has set there. It
    // sounds the notes it holds on the left and the controllers on the right.
    midi::Sequence notes;
    notes.ppq = 960;
    notes.length = 4 * 960;
    notes.notes = {{0, 900, 0, 60, 100, 0}, {960, 2400, 0, 64, 90, 0}};
    notes.controls = {
        {960, midi::ControlKind::CC, 0, 64, 0},  {960, midi::ControlKind::PitchBend, 0, 0, 0},
        {1200, midi::ControlKind::CC, 0, 1, 40}, {2400, midi::ControlKind::CC, 0, 64, 127},
        {3000, midi::ControlKind::CC, 0, 1, 99}, {3300, midi::ControlKind::PitchBend, 0, 0, 2000}};
    for (const EngineOptions& options : kExecutors)
        for (const bool loop : {false, true})
            for (const char* timebase : {"beats", "time"}) {
                INFO("anticipative " << options.anticipative << ", loop " << loop << ", "
                                     << std::string(timebase));
                Project p;
                barClips(p);
                p.run("fx.remove", R"({"fx": "fx_1"})");
                p.run("fx.add",
                      R"({"track": "tr_1", "plugin": "com.suppleaudio.test.midi-state"})");
                auto txn = requireValue(p.app->beginTransaction(kOrigin, "Setup"));
                const model::Session& s = p.app->txn().preview();
                const auto clip = s.clips.find(id("cl_1"));
                p.app->txn().modify<model::MidiSource>(
                    *s.takes.find(*clip->activeTake)->source,
                    [&](model::MidiSource& x) { x.sequence = notes; });
                REQUIRE(p.app->commitTransaction(txn));
                p.run("project.set", R"({"timebase": ")" + std::string(timebase) + "\"}");
                const Through live = through(p, options, 0, loop, {100, 80}, "keep");
                const auto view = p.app->captures().current();
                REQUIRE(view);
                p.run("launch.commit", "{}");
                InstancePool pool = makePool();
                OfflineSettings settings;
                settings.endSeconds = view->endBeat * .75;
                settings.projectDir = p.app->projectDir();
                const auto laidOut =
                    requireValue(renderOffline(p.app->head(), pool, settings)).audio;
                const std::int64_t end = std::llround(view->endBeat * .75 * 48000);
                // From the last tempo on: before it a beat lasted another time.
                const std::int64_t from = end - std::llround(6.1 * 36000);
                for (const std::size_t side : {0u, 1u}) {
                    CAPTURE(side);
                    const std::vector<float>& heard = side ? live.right : live.heard;
                    std::int64_t differ = 0, first = -1;
                    std::set<float> values;
                    for (std::int64_t k = from; k < end - 300; ++k) {
                        const float x = heard[std::size_t(live.end - end + k)];
                        values.insert(x);
                        if (x == laidOut.channels[side][std::size_t(k)]) continue;
                        ++differ;
                        if (first < 0) first = k;
                    }
                    INFO("first at beat " << double(first) / 36000);
                    CHECK(values.size() >= 3);
                    // (Each event is within a tick of where it was heard.)
                    CHECK(differ < 1000);
                }
            }
}

TEST_CASE("a new tempo finds a clip with the controllers it is laid with" *
          doctest::description("rt")) {
    // The clip before it left a pedal down and a bend up. The tempo starts the instrument anew with
    // what the clip that plays has set.
    const auto notes = [](std::vector<midi::Control> controls) {
        midi::Sequence seq;
        seq.ppq = 960;
        seq.length = 4 * 960;
        seq.notes = {{0, 900, 0, 60, 100, 0}};
        seq.controls = std::move(controls);
        return seq;
    };
    using Kind = midi::ControlKind;
    for (const EngineOptions& options : kExecutors) {
        INFO("anticipative " << options.anticipative);
        Project p;
        p.run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.midi-state"})");
        auto txn = requireValue(p.app->beginTransaction(kOrigin, "Setup"));
        model::EditTxn& t = p.app->txn();
        for (const auto& controls : {std::vector<midi::Control>{{100, Kind::CC, 0, 64, 127},
                                                                {200, Kind::PitchBend, 0, 0, 2000}},
                                     std::vector<midi::Control>{{100, Kind::CC, 0, 11, 30}}}) {
            model::Take take;
            take.source = t.create(model::MidiSource{notes(controls), false});
            model::Clip clip;
            clip.track = id("tr_1");
            clip.scene = id(t.preview().clips.size() == 0 ? "sc_1" : "sc_2");
            clip.length = 4;
            clip.takes = {t.create(take)};
            clip.activeTake = clip.takes.front();
            t.create(clip);
        }
        REQUIRE(p.app->commitTransaction(txn));
        for (const char* clip : {"cl_1", "cl_2"})
            p.run("clip.set", std::string(R"({"quantize": "bar", "clip": ")") + clip + "\"}");
        AppLive live(p, options, kBlock, 48000 * 9);
        p.run("launch.capture", R"({"on": true})");
        REQUIRE(p.app->transport().play());
        live.until(9600);
        p.run("launch.clip", R"({"clip": "cl_1"})");
        live.until(5 * kBeat);
        p.run("launch.clip", R"({"clip": "cl_2"})");
        live.until(10 * kBeat);
        tempo(p, 100);
        live.until(10 * kBeat + 48000);
        p.run("launch.capture", R"({"on": false})");
        REQUIRE(p.app->transport().stop());
        (void)live.stop();
        const std::vector<float> heard = live.backend.capture().channels[1];
        const float first = heard[7 * kBeat], before = heard[10 * kBeat - 100],
                    after = heard[10 * kBeat + 47000];
        CHECK(first != before);
        CHECK(before != 0.f);
        CHECK(before == after);
        p.run("launch.commit", "{}");
        InstancePool pool = makePool();
        OfflineSettings settings;
        settings.endSeconds = 11 * .6;
        settings.projectDir = p.app->projectDir();
        const auto laidOut = requireValue(renderOffline(p.app->head(), pool, settings)).audio;
        const auto at = [&](double beat) {
            return laidOut.channels[1][std::size_t(std::llround(beat * 28800))];
        };
        CHECK(at(7) == first);
        CHECK(at(9.5) == before);
        CHECK(at(10.5) == before);
    }
}

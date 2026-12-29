// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Audio that goes on from another place of its file, at another speed than its own: a loop that
// goes back to its beginning, a clip's next period, an item that was split.
#include <supple/test/result.h>

#include <numbers>

#include "disk/slow_disk.h"
#include "launcher/clip_player_support.h"

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;

namespace {
constexpr double kPi = std::numbers::pi;
constexpr double kSeconds = .5;  // of the file, that go round

struct Way {
    std::string name;
    double fileRate = 48000, take = 1, master = 1;
    bool keep = false;    // the pitch
    bool moving = false;  // the master playrate, up to 1.2 times that
};
const std::vector<Way> kWays = {
    {.name = "as it is"},
    {.name = "take 1.5", .take = 1.5},
    {.name = "take 1.37", .take = 1.37},
    {.name = "take .7", .take = .7},
    {.name = "take 1.5 stretched", .take = 1.5, .keep = true},
    {.name = "take .7 stretched", .take = .7, .keep = true},
    {.name = "44100 stretched", .fileRate = 44100, .take = .9, .keep = true},
    {.name = "44100", .fileRate = 44100},
    {.name = "96000", .fileRate = 96000},
    {.name = "master 1.5", .master = 1.5},
    {.name = "master .7", .master = .7},
    {.name = "master 1.5 stretched", .master = 1.5, .keep = true},
    {.name = "master .7 stretched", .master = .7, .keep = true},
    {.name = "take 1.5, master .8", .take = 1.5, .master = .8},
};

enum class Kind {
    Item,      // one that loops
    Clip,      // its period is the audio
    ClipLoop,  // the audio goes round in it, and it doesn't hold it a number of times
    Window,    // the middle of a longer file goes round in a clip
    Row,       // of items, edge to edge
    Written,   // an item whose file says it all
};
const std::string kNames[] = {"item", "clip", "clip loop", "clip window", "row", "written out"};
constexpr int kPasses = 8;

audio::AudioData sine(std::size_t frames, double cycles, double rate) {
    audio::AudioData a;
    a.sampleRate = rate;
    a.channels.assign(1, std::vector<float>(frames));
    for (std::size_t k = 0; k < frames; ++k)
        a.channels[0][k] =
            static_cast<float>(.5 * std::sin(2 * kPi * cycles * double(k) / double(frames) + 1));
    return a;
}

// `once` as `kind` plays it, from the start of the song. What is to be launched for it.
std::vector<LaunchLogEntry> lay(Project& p, const audio::AudioData& once, const Way& way,
                                Kind kind) {
    const double pass = double(once.frames()) / once.sampleRate / way.take;
    audio::AudioData file = once;
    const int copies = kind == Kind::Window ? 3 : kind == Kind::Written ? kPasses : 1;
    for (int i = 1; i < copies; ++i)
        file.channels[0].insert(file.channels[0].end(), once.channels[0].begin(),
                                once.channels[0].end());
    const auto path = p.root / "audio.wav";
    REQUIRE(audio::writeWav(path, file, {.format = audio::SampleFormat::Float32}));
    const auto speed = [&](const std::string& take) {
        p.runArgs("take.set",
                  json::Value::object(
                      {{"take", take}, {"playrate", way.take}, {"preserve_pitch", way.keep}}));
    };
    std::vector<LaunchLogEntry> log;
    if (kind == Kind::Item || kind == Kind::Row || kind == Kind::Written) {
        const int items = kind == Kind::Row ? kPasses : 1;
        for (int i = 0; i < items; ++i) {
            const std::string n = std::to_string(i + 1);
            p.runArgs("item.add", json::Value::object({{"track", "tr_1"},
                                                       {"audio_file", path.string()},
                                                       {"position", i * pass * 2}}));
            speed("tk_" + n);
            p.runArgs("item.set", json::Value::object({{"item", "it_" + n},
                                                       {"loop", kind == Kind::Item},
                                                       {"length", kPasses / items * pass * 2}}));
        }
    } else {
        p.runArgs("clip.add",
                  json::Value::object(
                      {{"track", "tr_1"}, {"scene", "sc_1"}, {"audio_file", path.string()}}));
        speed(takeOf(p, "cl_1"));
        auto set = json::Value::object(
            {{"clip", "cl_1"}, {"length", kind == Kind::Clip ? pass : 2.5 * pass}});
        if (kind != Kind::Clip)
            set["loop"] = json::Value::object(
                {{"on", true}, {"start", kind == Kind::Window ? pass : 0.}, {"length", pass}});
        p.runArgs("clip.set", set);
        log.push_back(launch(0, "cl_1"));
    }
    if (way.master != 1)
        p.runArgs("transport.playrate.set",
                  json::Value::object({{"rate", way.master}, {"preserve_pitch", way.keep}}));
    if (way.moving) {
        auto points = json::Value::array();
        for (int i = 0; i < 5; ++i)
            points.push_back(json::Value::object(
                {{"beat", i * 1.5}, {"value", way.master * (i % 2 ? 1.2 : 1)}}));
        p.runArgs("env.add", json::Value::object(
                                 {{"track", "tr_0"}, {"param", "playrate"}, {"points", points}}));
    }
    return log;
}

std::vector<float> played(const audio::AudioData& once, const Way& way, Kind kind, double seconds) {
    Project p;
    auto log = lay(p, once, way, kind);
    return p.render(seconds, std::move(log));
}

// How far each frame is from where a sine of `step` radians a frame goes from the two around it.
double rough(const std::vector<float>& y, double step, double from, double to) {
    double most = 0;
    for (auto n = static_cast<std::size_t>(std::max(from, 1.));
         n + 1 < std::min(static_cast<std::size_t>(to), y.size()); ++n)
        most = std::max(most, std::abs(double(y[n - 1]) + double(y[n + 1]) -
                                       2 * std::cos(step) * double(y[n])));
    return most / (step * step);
}

double furthest(const std::vector<float>& a, const std::vector<float>& b, std::size_t from = 0) {
    REQUIRE(a.size() == b.size());
    double most = 0;
    for (std::size_t i = from; i < a.size(); ++i)
        most = std::max(most, std::abs(double(a[i]) - double(b[i])));
    return most;
}
double loudest(const std::vector<float>& a, std::size_t from = 0) {
    double most = 0;
    for (std::size_t i = from; i < a.size(); ++i) most = std::max(most, std::abs(double(a[i])));
    return most;
}
// The frames in which what is launched fades in, at the slowest master playrate here too.
constexpr std::size_t kFadeIn = 400;
}  // namespace

TEST_CASE("a sine that goes round comes through the seam as smooth as it is between two") {
    for (const Way& way : kWays) {
        const auto once = sine(static_cast<std::size_t>(kSeconds * way.fileRate), 150,
                               way.fileRate);  // 300 Hz
        const double pass = kSeconds / way.take;
        for (const Kind kind : {Kind::Item, Kind::Clip, Kind::ClipLoop, Kind::Window, Kind::Row}) {
            CAPTURE(way.name);
            CAPTURE(kNames[int(kind)]);
            const auto y = played(once, way, kind, 6 * pass);
            const double step = 2 * kPi * 300 / 48000 * (way.keep ? 1 : way.take * way.master);
            const double one = pass / way.master * 48000;
            REQUIRE(double(y.size()) > 5.4 * one);
            CHECK(loudest(y) > .49);
            CHECK(loudest(y, std::size_t(one / 2)) < .53);  // (a stretcher starts a bit unevenly)
            // (After the first half pass, which begins from silence. A clip of two passes and a
            // half goes back where the sine is as at its start.)
            double seams = 0, between = 0;
            for (int n = 1; n < 6; ++n) {
                const double at = n * one;
                seams = std::max(seams, rough(y, step, at - 1000, at + 1000));
                between =
                    std::max(between, rough(y, step, at - one / 2 - 1000, at - one / 2 + 1000));
            }
            // What a stretcher does to a sine is never quite even, wherever it is. A break is fifty
            // times that and more.
            CHECK(between < (way.keep ? 1 : .03));
            CHECK(seams <= (way.keep ? 1 : 1.3 * between + .0002));
        }
    }
}

TEST_CASE("audio that goes round, or on from item to item, plays as the audio written out") {
    // Their passes are whole frames here, whatever the speed.
    audio::AudioData once = disk_audio::noise(kSeconds, 1, 3);
    for (const bool moving : {false, true})
        for (Way way : kWays) {
            if (way.take == 1.37 || way.take == .7) continue;
            // (A stretcher that goes round has other passes before it than one that starts.)
            if (way.keep && way.take != 1) continue;
            if (moving && way.master == 1 && way.take == 1) continue;
            way.moving = moving;
            once.sampleRate = way.fileRate;
            once.channels[0].resize(static_cast<std::size_t>(kSeconds * way.fileRate), .25f);
            CAPTURE(way.name);
            CAPTURE(moving);
            // Half a pass more than it lasts, and an end that is heard.
            const double seconds = (kPasses + .5) * kSeconds / way.take / way.master;
            const auto written = played(once, way, Kind::Written, seconds);
            // Where the frames of the file and the song meet again and again, a frame lies right
            // between two phases of the resampler's table and rounding takes the one or the other.
            const double most = way.fileRate == 44100 ? .01 : 0;
            for (const Kind kind : {Kind::Item, Kind::Row, Kind::Clip}) {
                CAPTURE(kNames[int(kind)]);
                auto y = played(once, way, kind, seconds);
                auto expected = written;
                if (kind == Kind::Clip) {  // it goes on, which a stretcher hears ahead of it
                    const double end = (kPasses - .25) * kSeconds / way.take / way.master /
                                       (moving ? 1.2 : 1) * 48000;
                    y.resize(static_cast<std::size_t>(end));
                    expected.resize(y.size());
                }
                CHECK(furthest(y, expected, kind == Kind::Clip ? kFadeIn : 0) <= most);
            }
        }
}

TEST_CASE("an item sounds as before once it is split, whatever its speed") {
    const auto once = disk_audio::noise(kSeconds, 1, 4);
    for (const bool moving : {false, true})
        for (Way way : kWays)
            for (const Kind kind : {Kind::Item, Kind::Written}) {
                way.moving = moving;
                auto audio = once;
                audio.sampleRate = way.fileRate;
                CAPTURE(way.name);
                CAPTURE(moving);
                CAPTURE(kNames[int(kind)]);
                Project p;
                lay(p, audio, way, kind);
                const double seconds = double(audio.frames()) / way.fileRate / way.take * kPasses;
                const auto before = p.render(seconds / way.master, {});
                // In the middle of passes, a few frames beside a seam, and between two samples.
                std::string item = "it_1";
                for (const double at : {.7, 1.0001, 1.9999, 2., 5.31234567, 5.3130001}) {
                    auto split = json::Value::object({{"item", item}});
                    split["at"] = at * seconds / kPasses * 2;
                    item = p.runArgs("item.split", split)["right"].asString();
                }
                CHECK(p.app->head().items.size() == 7);
                const auto after = p.render(seconds / way.master, {});
                CHECK(loudest(before) > .3);
                CHECK(furthest(after, before) == 0);
            }
}

TEST_CASE("a loop shorter than what a resampler hears goes round smoothly as well") {
    // One wave each, down to a loop that is hardly longer than a frame of the output.
    for (const std::size_t frames : {300u, 40u, 7u, 3u})
        for (const double take : {1.37, .7, 2.}) {
            CAPTURE(frames);
            CAPTURE(take);
            const Way way{.name = "", .take = take};
            const auto once = sine(frames, 1, 48000);
            const auto pass = static_cast<double>(std::llround(double(frames) / take));
            if (pass < 3) continue;  // no wave is left of it
            for (const Kind kind : {Kind::Item, Kind::Clip}) {
                CAPTURE(kNames[int(kind)]);
                Project p;
                auto log = lay(p, once, way, kind);
                if (kind == Kind::Item) p.run("item.set", R"({"item":"it_1","length":0.5})");
                const auto y = p.render(.25, log);
                const double step = 2 * kPi / pass;
                CHECK(loudest(y) > (pass > 4 ? .45 : .2));
                CHECK(loudest(y) < .55);
                CHECK(rough(y, step, 2 * pass + 200, 11000) < .06);
            }
        }
}

TEST_CASE("a loop at the speed of its file plays the file's own frames") {
    const auto once = disk_audio::noise(kSeconds, 1, 5);
    for (const Kind kind : {Kind::Item, Kind::Clip, Kind::ClipLoop, Kind::Row}) {
        CAPTURE(kNames[int(kind)]);
        const auto y = played(once, {.name = ""}, kind, kPasses * kSeconds);
        std::size_t wrong = 0;
        const bool clip = kind == Kind::Clip || kind == Kind::ClipLoop;
        for (std::size_t k = clip ? kFadeIn : 0; k < y.size(); ++k) {
            const std::size_t period = kind == Kind::ClipLoop ? 60000 : y.size();
            wrong += y[k] != once.channels[0][k % period % once.frames()];
        }
        CHECK(wrong == 0);
    }
}

TEST_CASE("where audio goes round is heard live as it is rendered, from memory and from the disk" *
          doctest::description("rt")) {
    const disk_audio::SlowDisk disk("supple-loop-seam-");
    const auto once = disk_audio::noise(kSeconds, 1, 6);
    std::size_t n = 0;
    for (const bool moving : {false, true})
        for (Way way : kWays)
            for (const Kind kind : {Kind::Item, Kind::ClipLoop, Kind::Row}) {
                if (moving && way.master == 1) continue;
                const EngineOptions& options = ++n % 2 ? kInCallback : kAnticipative;
                way.moving = moving;
                auto audio = once;
                audio.sampleRate = way.fileRate;
                CAPTURE(way.name);
                CAPTURE(moving);
                CAPTURE(kNames[int(kind)]);
                CAPTURE(options.anticipative);
                Project p;
                std::vector<Step> steps;
                if (!lay(p, audio, way, kind).empty())
                    steps.push_back({20, {request("tr_1", "cl_1")}, model::LaunchQuantize::Beat});
                constexpr std::int64_t kFrames = 110000;
                const Live live = playLive(p.app->head(), p.app->projectDir(), options, 128,
                                           kFrames + 4096, steps);
                REQUIRE(live.log.size() == steps.size());
                for (const bool streamed : {false, true}) {
                    CAPTURE(streamed);
                    MediaCache cache(streamed ? disk.streamed() : disk_audio::SlowDisk::held());
                    InstancePool pool = makePool();
                    OfflineSettings settings;
                    settings.endSeconds = 6;
                    settings.projectDir = p.app->projectDir();
                    settings.launches = live.log;
                    settings.media = &cache;
                    const auto offline = requireValue(renderOffline(p.app->head(), pool, settings));
                    const auto& y = offline.audio.channels[0];
                    REQUIRE(y.size() >= std::size_t{kFrames});
                    CHECK(loudest(y) > .2);
                    CHECK(maxDiff(live.left, live.latency, y, kFrames) == 0);
                }
            }
}

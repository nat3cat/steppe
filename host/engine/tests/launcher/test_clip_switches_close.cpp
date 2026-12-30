// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Launches, stops and returns that come closer together than what they leave takes to go out:
// nothing is cut off or jumps, however they fall, and live they sound as offline.
#include <supple/test/result.h>

#include <random>

#include "launcher/clip_player_support.h"

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;

namespace {

// Slow sines, whole waves long, so that all that changes quickly in them is a switch's doing.
constexpr double kWaves = 40;  // a second
constexpr double kLevel = .5;

struct Kind {
    std::string name;
    double fileRate = 48000, take = 1;
    double master = 1;
    bool keep = false;  // its pitch
    bool fx = false;    // of the takes, 64 samples late
    double fadeIn = 0, fadeOut = 0;
};
const std::vector<Kind> kKinds = {
    {.name = "as it is"},
    {.name = "resampled", .fileRate = 44100, .take = .8},
    {.name = "with effects", .fx = true},
    {.name = "with fades", .fadeIn = .03, .fadeOut = .03},
    {.name = "with effects and fades", .fx = true, .fadeIn = .03, .fadeOut = .03},
    {.name = "at .75", .master = .75},
    {.name = "at 1.3, resampled", .fileRate = 44100, .take = 1.25, .master = 1.3},
    {.name = "at .75 with effects", .master = .75, .fx = true},
    {.name = "at 1.3 in pitch", .master = 1.3, .keep = true},
    {.name = "at .75 in pitch, with effects", .master = .75, .keep = true, .fx = true},
};

fs::path sine(Project& p, const std::string& name, double seconds, double rate, double level) {
    audio::AudioData a;
    a.sampleRate = rate;
    a.channels.assign(1, std::vector<float>(std::size_t(std::llround(seconds * rate))));
    for (std::size_t k = 0; k < a.channels[0].size(); ++k)
        a.channels[0][k] =
            float(level * std::sin(2 * 3.14159265358979323846 * kWaves * double(k) / rate));
    const auto path = p.root / name;
    REQUIRE(audio::writeWav(path, a, {.format = audio::SampleFormat::Float32}));
    return path;
}

void withGain(Project& p, const std::string& take) {
    auto fx = j(R"({"plugin": "com.suppleaudio.test.gain"})");
    fx["take"] = take;
    auto patch = j(R"({"patch": {"params": {"latency": "short", "gain": -6}}})");
    patch["fx"] = p.runArgs("fx.add", fx)["fx"].asString();
    p.runArgs("fx.patch.merge", patch);
}

// tr_1 with an item of 4 s, and two clips of .25 s.
void lay(Project& p, const Kind& k) {
    auto args = j(R"({"track": "tr_1", "bar": 1})");
    args["audio_file"] = sine(p, "item.wav", 4, k.fileRate, kLevel).string();
    p.runArgs("item.add", args);
    for (const char* scene : {"sc_1", "sc_2"}) {
        args = j(R"({"track": "tr_1"})");
        args["scene"] = scene;
        args["audio_file"] = sine(p, std::string(scene) + ".wav", .25 * k.take, k.fileRate,
                                  scene == std::string("sc_1") ? kLevel : -kLevel)
                                 .string();
        const std::string clip = p.runArgs("clip.add", args)["clip"].asString();
        const std::string take = takeOf(p, clip.c_str());
        p.runArgs(
            "take.set",
            json::Value::object({{"take", take}, {"playrate", k.take}, {"preserve_pitch", false}}));
        p.runArgs(
            "clip.set",
            json::Value::object(
                {{"clip", clip}, {"length", .25}, {"fade_in", k.fadeIn}, {"fade_out", k.fadeOut}}));
        if (k.fx) withGain(p, take);
    }
    if (k.master != 1)
        p.runArgs("transport.playrate.set",
                  json::Value::object({{"rate", k.master}, {"preserve_pitch", k.keep}}));
}

// The furthest one frame is from the next.
struct Jump {
    double most = 0;
    std::int64_t at = 0;
};
Jump steepest(const std::vector<float>& x, std::int64_t from, std::int64_t to) {
    Jump s;
    for (std::int64_t k = from + 1; k < to; ++k)
        if (const double d = std::abs(double(x[std::size_t(k)]) - double(x[std::size_t(k - 1)]));
            d > s.most)
            s = {d, k};
    return s;
}
// What four of them that go out and one that comes in over 5 ms can make at once. (A stretched clip
// that is launched after a stop begins with what its converter makes of its start, close to zero.)
double smooth(const Kind& k) { return k.keep ? .045 : .03; }

struct Dice {
    std::mt19937_64 engine;
    std::int64_t below(std::int64_t n) { return std::int64_t(engine() % std::uint64_t(n)); }
};
LaunchLogEntry::Action actionOf(std::int64_t what) {
    return what < 2    ? LaunchLogEntry::Action::Clip
           : what == 2 ? LaunchLogEntry::Action::Stop
                       : LaunchLogEntry::Action::Arrangement;
}
const char* clipOf(std::int64_t what) { return what == 0 ? "cl_1" : "cl_2"; }

}  // namespace

TEST_CASE("nothing clicks however close together the switches of a track are") {
    for (const Kind& k : kKinds) {
        CAPTURE(k.name);
        Project p;
        lay(p, k);
        for (int seed = 0; seed < (fullSet() ? 60 : 8); ++seed) {
            CAPTURE(seed);
            Dice d{std::mt19937_64(std::uint64_t(seed))};
            std::vector<LaunchLogEntry> log;
            std::int64_t song = 20000 + d.below(3000);
            for (int i = 0; i < 12; ++i) {
                const std::int64_t what = d.below(4);
                LaunchLogEntry e =
                    what < 2 ? launch(song, clipOf(what)) : back(song, actionOf(what));
                e.runningFrame = std::int64_t(std::ceil(double(song) / k.master));
                log.push_back(e);
                song += 1 + d.below(i % 4 == 3 ? 4000 : 400);
            }
            CAPTURE(describe(log));
            const auto heard = p.render(double(log.back().runningFrame + 3000) / 48000, log);
            const Jump s = steepest(heard, 0, std::ssize(heard));
            CHECK_MESSAGE(s.most < smooth(k), "a step of " << s.most << " at " << s.at);
        }
    }
}

TEST_CASE("switches close together play live as offline, over the song's loop too" *
          doctest::description("rt")) {
    for (const Kind& k : kKinds) {
        if (k.master != 1 && !fullSet()) continue;
        CAPTURE(k.name);
        Project p;
        lay(p, k);
        for (const bool loops : {false, true})
            for (int seed = 0; seed < (fullSet() ? 12 : 3); ++seed) {
                CAPTURE(loops);
                CAPTURE(seed);
                constexpr std::uint32_t kBlock = 64;
                Dice d{std::mt19937_64(std::uint64_t(seed) + 100)};
                std::vector<clip_player_test::Step> steps;
                // (The loop ends at one second.)
                std::int64_t at = loops ? 47000 - d.below(500) : 20000;
                for (int i = 0; i < 10; ++i) {
                    const std::int64_t what = d.below(4);
                    LaunchRequest r;
                    r.track = id("tr_1");
                    r.action = actionOf(what);
                    if (what < 2) r.clip = id(clipOf(what));
                    steps.push_back({at / kBlock, {r}, model::LaunchQuantize::None});
                    at += 64 + d.below(i % 4 == 3 ? 4000 : 300);
                }
                const std::int64_t frames = 80000;
                const Live live =
                    playLive(p.app->head(), p.app->projectDir(), engine::test::patient(kInCallback),
                             kBlock, frames, serviced(steps, 0, frames, kBlock),
                             loops ? Loop(std::pair{0., 1.}) : Loop());
                CAPTURE(describe(live.log));
                const Jump s = steepest(live.left, live.latency + 200, frames);
                CHECK_MESSAGE(s.most < smooth(k),
                              "a step of " << s.most << " at " << s.at - live.latency);
                if (loops) continue;
                const auto offline = replay(p, double(frames) / 48000 * k.master + .1, live.log);
                CHECK(compare(live.left, live.latency, offline, 0, frames - live.latency).first ==
                      0);
            }
    }
}

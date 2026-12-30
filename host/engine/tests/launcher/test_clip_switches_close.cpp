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

TEST_CASE("a switch just as the one before it is over takes nothing off") {
    for (const double rate : {1., .75, 1.25}) {
        CAPTURE(rate);
        Project p;
        lay(p, {.name = "", .master = rate});
        const auto at = std::int64_t(20040 / rate), over = std::int64_t(20280 / rate);
        std::vector<LaunchLogEntry> log = {launch(20040, "cl_1")};
        log[0].runningFrame = at;
        const auto alone = p.render(1, log);
        log.push_back(back(20280, LaunchLogEntry::Action::Stop));
        log[1].runningFrame = over;
        const auto [worst, first] = compare(alone, 0, p.render(1, log), at, over + 1, 1e-6);
        CHECK_MESSAGE(first < 0, "from frame " << first << ", at most " << worst);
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

TEST_CASE("an edit as a clip with effects is launched again doesn't click" *
          doctest::description("rt")) {
    Project p;
    lay(p, {.name = "", .fx = true});
    const model::Session before = p.app->head();
    p.run("track.add", R"({"name": "Other"})");
    const model::Session after = p.app->head();
    constexpr std::uint32_t kBlock = 64;
    const std::int64_t again = 24000 / kBlock;
    const std::vector<LaunchRequest> clip{request("tr_1", "cl_1")};
    for (const std::int64_t edited : {again - 2, again, again + 1}) {
        CAPTURE(edited - again);
        const Live live =
            playLive(before, p.app->projectDir(), engine::test::patient(kInCallback), kBlock, 40000,
                     {{9000 / kBlock, clip, model::LaunchQuantize::None},
                      {again - 4, clip, model::LaunchQuantize::Beat},
                      {edited, {}, model::LaunchQuantize::None, &after}});
        REQUIRE(live.log.size() == 2);
        REQUIRE(live.log[1].runningFrame == 24000);
        const auto offline = replay(p, 1, live.log);
        CHECK(compare(live.left, live.latency, offline, 0, 38000).first == 0);
    }
}

namespace {

json::Value commit(Project& p, const std::vector<LaunchLogEntry>& log) {
    json::Value perf = j(R"({"sample_rate": 48000, "start": 0, "frames": 120000,
        "launches": [{"track": "tr_1", "action": "clip", "clip": "cl_1"},
                     {"track": "tr_1", "action": "arrangement"}]})");
    for (std::size_t k = 0; k < 2; ++k) {
        auto& l = perf["launches"].asArray()[k];
        l["frame"] = l["anchor"] = log[k].runningFrame;
        l["anchor_beat"] = log[k].anchorBeat;
    }
    return p.runArgs("launch.commit", json::Value::object({{"performance", perf}}));
}

}  // namespace

TEST_CASE("a commit keeps an item's own fades beside those of the switches") {
    // (Frames.) Where the item begins and ends, how it fades, and where a clip plays instead.
    struct Case {
        std::int64_t from, to, in, out, launched, returned;
    };
    const std::vector<Case> cases{
        {0, 96000, 4800, 0, 3000, 20000},      // left while it fades in
        {0, 96000, 0, 9600, 20000, 90000},     // given back while it fades out
        {0, 20120, 0, 4800, 20000, 40000},     // it ends in the crossfade
        {40100, 96000, 480, 0, 20000, 40000},  // begins in one: nothing is under way
        {0, 96000, 9600, 60000, 5000, 50000},  // both
        {0, 96000, 9600, 60000, 5000, 5100},   // given back before it is gone
    };
    for (const bool envelope : {false, true})
        for (const Case& c : cases) {
            CAPTURE(envelope);
            CAPTURE(c.from);
            CAPTURE(c.launched);
            CAPTURE(c.returned);
            Project p;
            lay(p, kKinds[0]);
            const auto seconds = [](std::int64_t k) { return double(k) / 48000; };
            p.runArgs("item.set", json::Value::object({{"item", "it_1"},
                                                       {"position", double(c.from) / kBeat},
                                                       {"length", double(c.to - c.from) / kBeat},
                                                       {"fade_in", seconds(c.in)},
                                                       {"fade_out", seconds(c.out)}}));
            if (envelope)
                p.run("env.add", R"({"take": "tk_1", "param": "volume",
                                     "points": [{"beat": 0, "value": -3}, {"beat": 1.1, "value": 0},
                                                {"beat": 4, "value": -9}]})");
            const std::vector<LaunchLogEntry> log{
                launch(c.launched, "cl_1"), back(c.returned, LaunchLogEntry::Action::Arrangement)};
            const auto heard = p.render(2.5, log);
            const auto done = commit(p, log);
            CHECK_FALSE(done.find("warnings"));
            const auto laid = p.render(2.5, {});
            // (Where a switch cuts another one off the launcher takes a step off, and items fade.)
            const std::int64_t cut = c.returned < c.launched + kFade ? c.returned : 120000;
            for (const auto& [a, b] : {std::pair<std::int64_t, std::int64_t>{0, cut},
                                       {std::min<std::int64_t>(cut + kFade, 120000), 120000}}) {
                const auto [worst, first] = compare(heard, 0, laid, a, b, 3e-4);
                CHECK_MESSAGE(first < 0, "from frame " << first << ", at most " << worst);
            }
        }
}

TEST_CASE("a commit names the item of which one of two fades is missing") {
    // Its volume is an envelope that is turned off, which can't take the fade.
    Project p;
    lay(p, kKinds[0]);
    p.run("item.set", R"({"item": "it_1", "fade_in": 0.2})");
    p.run("env.add",
          R"({"take": "tk_1", "param": "volume", "points": [{"beat": 0, "value": -3}]})");
    p.run("env.set", R"({"env": "en_1", "active": false})");
    const auto done =
        commit(p, {launch(3000, "cl_1"), back(5000, LaunchLogEntry::Action::Arrangement)});
    REQUIRE(done.find("warnings"));
    const json::Value& warning = done.find("warnings")->at(0);
    CHECK(warning.find("code")->asString() == "launch.commit.fade");
    const std::string message = warning.find("message")->asString();
    const std::string item = message.substr(0, message.find(" on tr_1"));
    const auto named = model::Id::parse(item);
    REQUIRE_MESSAGE(named, message);
    REQUIRE(p.app->head().items.find(*named));
    CHECK(model::itemSpan(p.app->head(), *p.app->head().items.find(*named)).startSec ==
          doctest::Approx(5000. / 48000));
}

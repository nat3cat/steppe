// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A clip that is switched off near the end of its period, where what it plays already hears the
// next one: it goes out without a step, and a commit of it sounds the same.
#include <supple/test/result.h>

#include "disk/slow_disk.h"
#include "launcher/clip_player_support.h"

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;

namespace {

constexpr std::int64_t kStart = 24000;  // where the clip is launched: beat 1
constexpr double kSeconds = .25;        // of its file

struct Clip {
    std::string name;
    double fileRate = 48000, take = 1, master = 1;
    double seconds = .125;  // its period
    bool loop = false;      // of its whole content, over the period
    double fadeIn = 0, fadeOut = 0;
    bool once = false;
    double offset = 0;  // the take's
};

void addClip(Project& p, const Clip& c) {
    const auto path = p.root / "noise.wav";
    REQUIRE(audio::writeWav(path, disk_audio::noise(kSeconds, 1, 7, c.fileRate),
                            {.format = audio::SampleFormat::Float32}));
    p.runArgs(
        "clip.add",
        json::Value::object({{"track", "tr_1"}, {"scene", "sc_1"}, {"audio_file", path.string()}}));
    p.runArgs("take.set",
              json::Value::object(
                  {{"take", takeOf(p, "cl_1")}, {"playrate", c.take}, {"preserve_pitch", false}}));
    auto set = json::Value::object({{"clip", "cl_1"},
                                    {"length", c.seconds},
                                    {"fade_in", c.fadeIn},
                                    {"fade_out", c.fadeOut},
                                    {"mode", c.once ? "once" : "loop"}});
    if (c.loop)
        set["loop"] =
            json::Value::object({{"on", true}, {"start", 0}, {"length", kSeconds / c.take}});
    p.runArgs("clip.set", set);
    if (c.offset != 0) {
        auto txn = requireValue(p.app->beginTransaction(kOrigin, "Offset"));
        p.app->txn().modify<model::Take>(id(takeOf(p, "cl_1").c_str()),
                                         [&](model::Take& x) { x.startOffset = c.offset; });
        REQUIRE(p.app->commitTransaction(txn));
    }
    if (c.master != 1)
        p.runArgs("transport.playrate.set",
                  json::Value::object({{"rate", c.master}, {"preserve_pitch", false}}));
}

// Launched on kStart, and stopped `played` samples of the song later.
std::vector<LaunchLogEntry> stoppedAfter(const Clip& c, std::int64_t played) {
    std::vector<LaunchLogEntry> log{launch(kStart, "cl_1"),
                                    back(kStart + played, LaunchLogEntry::Action::Stop)};
    for (LaunchLogEntry& e : log)  // (its running frames are the device's)
        e.runningFrame = static_cast<std::int64_t>(std::ceil(double(e.runningFrame) / c.master));
    return log;
}

void commit(Project& p, std::int64_t played, std::int64_t frames) {
    json::Value perf = j(R"({"sample_rate": 48000, "start": 0, "launches": [
        {"frame": 24000, "track": "tr_1", "action": "clip", "clip": "cl_1",
         "anchor": 24000, "anchor_beat": 1},
        {"track": "tr_1", "action": "stop"}]})");
    perf["frames"] = frames;
    json::Value& stop = perf["launches"].asArray()[1];
    stop["frame"] = stop["anchor"] = kStart + played;
    stop["anchor_beat"] = double(kStart + played) / double(kBeat);
    p.runArgs("launch.commit", json::Value::object({{"performance", perf}}));
}

double furthest(const std::vector<float>& a, const std::vector<float>& b, std::int64_t from,
                std::int64_t to) {
    double most = 0;
    for (std::int64_t k = from; k < to; ++k)
        most =
            std::max(most, std::abs(double(a.at(std::size_t(k))) - double(b.at(std::size_t(k)))));
    return most;
}

// Around the end of the third period, in its samples from there: where the first of them begins to
// hear the next one, and where the crossfade would.
const std::vector<std::int64_t> kSwitches =
    fullSet() ? std::vector<std::int64_t>{-1500, -789, -788, -787, -600, -300, -240, -239, -37, -5,
                                          -1,    0,    1,    5,    36,   37,   300,  600,  1500}
              : std::vector<std::int64_t>{-789, -788, -300, -240, -37, -1, 0, 1, 37, 600};

const std::vector<Clip> kClips = {
    {.name = "44100", .fileRate = 44100},
    {.name = "44100, not in whole frames", .fileRate = 44100, .seconds = .1080425},
    {.name = "take .8", .take = .8},
    {.name = "take 1.7, from inside", .take = 1.7, .seconds = .075, .offset = .05},
    {.name = "96000", .fileRate = 96000},
    {.name = "44100, all of it", .fileRate = 44100, .seconds = .25},
    {.name = "take 1.37, all of it", .take = 1.37, .seconds = kSeconds / 1.37},
    {.name = "44100, all of it twice", .fileRate = 44100, .seconds = .5, .loop = true},
    {.name = "take 1.6, all of it and a half", .take = 1.6, .seconds = .234375, .loop = true},
    {.name = "44100, fades", .fileRate = 44100, .fadeIn = .02, .fadeOut = .03},
    {.name = "44100, short fades", .fileRate = 44100, .fadeIn = .001, .fadeOut = .001},
    {.name = "44100, a fade-in", .fileRate = 44100, .fadeIn = .02},
    {.name = "take 1.6 looped, a fade-in",
     .take = 1.6,
     .seconds = .3125,
     .loop = true,
     .fadeIn = .02},
    {.name = "take 1.6 looped, fades",
     .take = 1.6,
     .seconds = .234375,
     .loop = true,
     .fadeIn = .02,
     .fadeOut = .01},
    {.name = "as it is"},
    {.name = "as it is, a fade-in", .fadeIn = .02},
    {.name = "as it is, looped", .seconds = .375, .loop = true},
    {.name = "44100, short", .fileRate = 44100, .seconds = .02},
    {.name = "44100, a short rest", .fileRate = 44100, .seconds = .2525, .loop = true},
    {.name = "as it is, once", .once = true},
    {.name = "44100, once", .fileRate = 44100, .once = true},
    {.name = "44100, looped once", .fileRate = 44100, .seconds = .375, .loop = true, .once = true},
    {.name = "44100, once with fades",
     .fileRate = 44100,
     .fadeIn = .01,
     .fadeOut = .01,
     .once = true},
    {.name = "master .75", .master = .75},
    {.name = "master 1.3, 44100", .fileRate = 44100, .master = 1.3},
    {.name = "master 1.3, 44100, looped",
     .fileRate = 44100,
     .master = 1.3,
     .seconds = .375,
     .loop = true},
    {.name = "master .75, looped twice", .master = .75, .seconds = .5, .loop = true},
    {.name = "master .75, a fade-in", .master = .75, .fadeIn = .02},
    {.name = "master .75, 44100, fades",
     .fileRate = 44100,
     .master = .75,
     .fadeIn = .02,
     .fadeOut = .03},
    {.name = "master 1.3, once", .master = 1.3, .once = true},
};
}  // namespace

TEST_CASE("a clip switched off near the end of a period is committed as it was heard") {
    for (const Clip& c : kClips) {
        CAPTURE(c.name);
        const std::int64_t period = std::llround(c.seconds * 48000);
        Project p;
        addClip(p, c);
        for (const std::int64_t periods : {1, 3})
            for (const std::int64_t at : kSwitches) {
                const std::int64_t played = periods * period + at;
                if (played < kFade) continue;  // while it still fades in
                if (periods == 1 && !fullSet() && at != 0 && at != -1) continue;
                CAPTURE(periods);
                CAPTURE(at);
                const std::int64_t end = kStart + played + 4000;
                const auto log = stoppedAfter(c, played);
                const auto heard = p.render(double(end) / 48000, log);
                commit(p, played, end);
                const auto laid = p.render(double(end) / 48000, {});
                p.run("history.undo", "{}");
                const auto on = log[0].runningFrame, off = log[1].runningFrame;
                CHECK(furthest(heard, laid, on, off + 2000) <=
                      (c.master != 1 && c.fadeOut > 0 ? 5e-5 : 1e-6));
                const auto in = std::llround(double(kFade) / c.master) + 1;
                // (A converter hears the next period under the end of a fade-out, which nobody
                // else can, before the switch says that there is none.)
                const double most = c.master != 1 && c.fadeOut > 0 ? 5e-5 : 0;
                CHECK(furthest(heard, laid, on + in, off) <= most);
            }
    }
}

TEST_CASE("a clip that goes out isn't cut off by another stop") {
    for (const Clip& c : kClips) {
        CAPTURE(c.name);
        const std::int64_t period = std::llround(c.seconds * 48000);
        if (period < 2 * kFade) continue;
        Project p;
        addClip(p, c);
        for (const std::int64_t at : {period / 2, period - 100}) {
            auto log = stoppedAfter(c, period + at);
            const double end = double(log[1].runningFrame + 4000) / 48000;
            const auto once = p.render(end, log);
            log.push_back(log[1]);
            log[2].runningFrame += 60;
            log[2].anchorSample += static_cast<std::int64_t>(60 * c.master);
            CHECK((p.render(end, log) == once));
        }
    }
}

TEST_CASE("a clip switched off near the end of a period goes out without a step") {
    // It sounds as if it had played on, but for the 5 ms over which it goes out. What is played at
    // the file's own speed may go on behind the period's end.
    for (const Clip& c : kClips) {
        if (c.fadeOut > 0 || c.name.starts_with("as it is")) continue;
        CAPTURE(c.name);
        const std::int64_t period = std::llround(c.seconds * 48000);
        Project p;
        addClip(p, c);
        const auto on =
            p.render(double(kStart + 3 * period + 4000) / 48000, {stoppedAfter(c, 0).front()});
        for (const std::int64_t at : kSwitches) {
            const std::int64_t played = 2 * period + at;
            if (c.once || played < kFade) continue;
            CAPTURE(at);
            const auto log = stoppedAfter(c, played);
            const auto y = p.render(double(kStart + played + 4000) / 48000, log);
            const auto off = static_cast<std::size_t>(log[1].runningFrame);
            const double fade = double(kFade) / c.master;
            // Where it began to, told by how much of it is left.
            std::size_t from = off;
            while (from < off + 1600 && y.at(from) == on.at(from)) ++from;
            CHECK(from < off + 1600);
            const double left = double(period - played % period) / c.master;
            CHECK((from - off <= 2 || std::abs(double(from - off) - left) <= 2));
            double most = 0;
            for (std::size_t k = off; k < off + 2000; ++k) {
                const double weight = std::clamp(1 - (double(k) + 1 - double(from)) / fade, 0., 1.);
                most = std::max(most, std::abs(double(y.at(k)) - weight * double(on.at(k))));
            }
            CHECK(most < .01);
        }
    }
}

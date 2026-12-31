// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Recordings of several microphones that follow on each other and are stretched: each track has a
// join of two files at the same place. The microphones stay in phase over it, as they are in a
// recording that was never cut, and no track clicks there.
#include <supple/test/result.h>

#include <numbers>
#include <random>
#include <thread>

#include "launcher/clip_player_support.h"
#include "playback/join_sounds.h"

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;
using namespace join_sounds;

namespace {
struct Mic {
    double level = 1, late = 0;  // seconds
    double own = 0;              // of a noise that no other one hears
    std::size_t channels = 1;
    double rate = kRate;
    double longer = 0;  // seconds that its files go on for behind the others
};

// Each microphone's track, and on it what was recorded between each two of `cuts`.
struct Band : Project {
    std::vector<Mic> mics;
    std::vector<double> cuts;
    double speed = 1;

    Band(std::vector<Mic> m, std::vector<double> at, double by, const Sound& sound,
         bool together = true)
        : mics(std::move(m)), cuts(std::move(at)), speed(by) {
        for (std::size_t m2 = 1; m2 < mics.size(); ++m2) run("track.add", R"({"name": "More"})");
        for (std::size_t part = 0; part + 1 < cuts.size(); ++part) {
            json::Value items = json::Value::array();
            for (std::size_t mic = 0; mic < mics.size(); ++mic) {
                const Mic& x = mics[mic];
                std::minstd_rand random(unsigned(mic * 7 + 1));
                std::uniform_real_distribution<double> any(-1, 1);
                audio::AudioData a;
                a.sampleRate = x.rate;
                a.channels.assign(x.channels, {});
                const auto from = std::llround(cuts[part] * x.rate),
                           to = std::llround((cuts[part + 1] + x.longer) * x.rate);
                for (std::int64_t k = 0; k < to; ++k) {
                    const double noise = x.own * any(random);
                    if (k < from) continue;
                    const double y = x.level * sound(1 + double(k) / x.rate - x.late) + noise;
                    for (std::size_t c = 0; c < x.channels; ++c)
                        a.channels[c].push_back(float(y * (1 - .3 * double(c))));
                }
                const std::string name = std::to_string(part) + "-" + std::to_string(mic) + ".wav";
                REQUIRE(audio::writeWav(root / name, a, {.format = audio::SampleFormat::Float32}));
                runArgs("item.add", json::Value::object({{"track", "tr_" + std::to_string(mic + 1)},
                                                         {"audio_file", (root / name).string()},
                                                         {"position", cuts[part] / speed * 2}}));
                ++count;
                if (speed != 1)
                    runArgs("take.set",
                            json::Value::object(
                                {{"take", "tk_" + std::to_string(count)}, {"playrate", speed}}));
                runArgs("item.set", json::Value::object(
                                        {{"item", "it_" + std::to_string(count)},
                                         {"length", (cuts[part + 1] - cuts[part]) / speed * 2}}));
                items.push_back("it_" + std::to_string(count));
            }
            if (together && mics.size() > 1)
                runArgs("audio.recording.join", json::Value::object({{"items", items}}));
        }
    }
    int count = 0;
    std::vector<Samples> tracks() {
        std::vector<Samples> out;
        for (std::size_t mic = 0; mic < mics.size(); ++mic) out.push_back(track(mic));
        return out;
    }
    std::int64_t frameOf(double cut) const { return std::llround(cut / speed * kRate); }
    void finish(const std::string& job) {
        for (;;) {
            bus->flushJobEvents();
            const auto status = requireValue(bus->jobs().status(job));
            const std::string now = status.find("status")->asString();
            if (now == "done") return;
            REQUIRE((now == "queued" || now == "running"));
            std::this_thread::yield();
        }
    }
    double ends() const { return cuts.back() / speed; }
    Samples track(std::size_t mic) {
        InstancePool pool = makePool();
        OfflineSettings settings;
        settings.endSeconds = ends() + .1;
        settings.projectDir = app->projectDir();
        settings.track = id(("tr_" + std::to_string(mic + 1)).c_str());
        settings.tap = model::Tap::PreFader;
        return requireValue(renderOffline(app->head(), pool, settings)).audio.channels[0];
    }
};

// How far two microphones that hear the same are apart, at most in 10 ms of [from, to): `late`
// frames and `level` times, to the level there.
double apart(const Samples& a, const Samples& b, std::int64_t late, double level, std::int64_t from,
             std::int64_t to) {
    double worst = 0;
    for (std::int64_t k = from; k < to; k += 240) {
        double sum = 0, all = 0;
        for (std::int64_t n = k; n < k + 480; ++n) {
            const double x = level * double(a[std::size_t(n - late)]),
                         y = double(b[std::size_t(n)]);
            sum += (x - y) * (x - y);
            all += x * x;
        }
        worst = std::max(worst, std::sqrt(sum / std::max(all, 1e-6)));
    }
    return dB(worst);
}
}  // namespace

TEST_CASE("microphones that are recorded again right behind a take play on as one recording") {
    const std::vector<std::pair<const char*, Sound>> sounds = {
        {"sine", sine}, {"chord", chord}, {"bass", bass}, {"voice", voice}, {"drums", drums}};
    const std::vector<Mic> mics{{.own = .0005},
                                {.level = .7, .late = 48 / kRate, .own = .0005},
                                {.level = -.5, .late = 7 / kRate, .own = .0005}};
    for (const double speed : {.8, 1.25})
        for (const auto& [name, sound] : sounds) {
            CAPTURE(name);
            CAPTURE(speed);
            Band cut(mics, {0, 1.31, 2.77}, speed, sound), whole(mics, {0, 2.77}, speed, sound);
            const auto join = cut.frameOf(1.31), near = frames(.45);
            const auto c = cut.tracks(), w = whole.tracks();
            for (std::size_t m = 0; m < mics.size(); ++m) {
                CAPTURE(m);
                CHECK(click(c[m], join) < click(w[m], join) + 4);
                if (m == 0) continue;
                const auto in = [&](const auto& y) {
                    return apart(y[0], y[m], frames(mics[m].late), mics[m].level, join - near,
                                 join + near);
                };
                CHECK(in(c) < std::max(-33., in(w) + 3));
            }
        }
}

TEST_CASE("several recordings in a row stay in phase, whatever their files are") {
    const std::vector<Mic> mics{{},
                                {.level = .7, .rate = 44100},
                                {.level = -.5, .channels = 2},
                                {.level = .9, .rate = 96000}};
    const std::vector<double> cuts{0, 1.2, 2.5, 3.6};
    for (const Sound& sound : {Sound(sine), Sound(bass)}) {
        Band cut(mics, cuts, .8, sound), whole(mics, {0, 3.6}, .8, sound);
        const auto c = cut.tracks(), w = whole.tracks();
        for (const double at : {1.2, 2.5})
            for (std::size_t m = 0; m < mics.size(); ++m) {
                CAPTURE(at);
                CAPTURE(m);
                const auto join = cut.frameOf(at), near = frames(.45);
                // (Nothing else is heard above such a sound, and so little of it isn't either.)
                CHECK(click(c[m], join) < std::max(click(w[m], join) + 4, -55.));
                if (m) CHECK(apart(c[0], c[m], 0, mics[m].level, join - near, join + near) < -30);
            }
    }
}

TEST_CASE("microphones that are warped stay in phase where the next recording begins") {
    const std::vector<Mic> mics{{}, {.level = .7, .late = 48 / kRate}, {.level = -.5}};
    const std::vector<double> cuts{0, 1.3, 2.7};
    for (const Sound& sound : {Sound(sine), Sound(chord), Sound(bass)}) {
        Band p(mics, cuts, 1, sound);
        auto txn = requireValue(p.app->beginTransaction(kOrigin, "Warp"));
        for (std::size_t part = 0; part < 2; ++part)
            for (std::size_t m = 0; m < mics.size(); ++m) {
                const auto take = id(("tk_" + std::to_string(part * mics.size() + m + 1)).c_str());
                p.app->txn().modify<model::Take>(take, [&](model::Take& t) {
                    const double all = cuts[part + 1] - cuts[part];
                    t.preservePitch = true;
                    t.stretchMarkers = {{0, 0, 0}, {.5, .6, 0}, {all, all, 0}};
                });
            }
        REQUIRE(p.app->commitTransaction(txn));
        const auto y = p.tracks();
        const auto join = p.frameOf(1.3), near = frames(.45);
        for (std::size_t m = 0; m < mics.size(); ++m) {
            CAPTURE(m);
            CHECK(click(y[m], join) < -34);
            if (m)
                CHECK(apart(y[0], y[m], frames(mics[m].late), mics[m].level, join - near,
                            join + near) < -30);
        }
    }
}

TEST_CASE("a microphone that goes on into nothing stays in phase with the others up to there") {
    const std::vector<Mic> mics{{}, {.level = .7}, {.level = -.5}};
    const auto band = [&] { return Band(mics, {0, 1.31, 2.77}, .8, chord); };
    Band all = band();
    const auto want = all.tracks();
    struct Case {
        const char* command;
        const char* args;
    };
    // The second one, where the second recording begins.
    for (const auto& [command, args] : {Case{"item.remove", R"({"item": "it_5"})"},
                                        Case{"item.set", R"({"item": "it_5", "mute": true})"},
                                        Case{"item.set", R"({"item": "it_5", "fade_in": 0.2})"},
                                        Case{"item.set", R"({"item": "it_5", "gain_db": -12})"}}) {
        CAPTURE(args);
        Band p = band();
        p.run(command, args);
        const auto y = p.tracks();
        const auto join = p.frameOf(1.31), near = frames(.45);
        // It breaks off there, and what a stretcher hears of that is short.
        CHECK(apart(y[0], y[1], 0, .7, join - near, join - frames(.1)) < -40);
        CHECK(apart(y[0], y[2], 0, -.5, join - near, join + near) < -33);
        CHECK(click(y[0], join) < click(want[0], join) + 4);
        CHECK(click(y[2], join) < click(want[2], join) + 4);
        // And that changes nothing of the others, as it changes nothing of its own further away.
        for (std::size_t m = 0; m < mics.size(); ++m) {
            CAPTURE(m);
            const auto end = m == 1 ? join - frames(.5) : std::ssize(want[m]);
            CHECK(std::equal(want[m].begin(), want[m].begin() + end, y[m].begin()));
        }
    }
}

TEST_CASE("one of the microphones that is printed or frozen changes none of the others") {
    const std::vector<Mic> mics{{}, {.level = .7}, {.level = -.5}};
    const auto band = [&] { return Band(mics, {0, 1.31, 2.77}, .8, voice); };
    Band p = band();
    const auto want = p.tracks();
    const auto same = [&](std::size_t mic, double most) {
        const Samples y = p.track(mic);
        double worst = 0;
        for (std::size_t k = 0; k < y.size(); ++k)
            worst = std::max(worst, std::abs(double(y[k]) - double(want[mic][k])));
        return worst <= most;
    };
    p.run("item.apply-fx", R"({"item": "it_2"})");
    CHECK(same(0, 0));
    CHECK(same(1, 1e-6));
    CHECK(same(2, 0));
    // And so once nothing plays the second recording as it is any more.
    for (const char* item : {"it_4", "it_5", "it_6"})
        p.runArgs("item.apply-fx", json::Value::object({{"item", item}}));
    for (std::size_t m = 0; m < mics.size(); ++m) CHECK(same(m, 1e-6));
    for (int i = 0; i < 4; ++i) p.run("history.undo", "{}");
    for (std::size_t m = 0; m < mics.size(); ++m) CHECK(same(m, 0));
    const auto done = p.run("track.freeze", R"({"track": "tr_2"})");
    if (done.find("job")) p.finish(done.find("job")->asString());
    CHECK(same(0, 0));
    CHECK(same(2, 0));
}

TEST_CASE("many microphones turn as one, and only what changed is made again") {
    const std::vector<Mic> mics(32, Mic{.level = .1, .own = .001});
    Band p(mics, {0, 1.1, 2.2}, .8, bass);
    const auto prepare = [&] {
        return requireValue(
            p.app->media().prepareSources(p.app->head(), p.app->projectDir(), kRate));
    };
    const auto before = prepare();
    CHECK(before->joins.size() == 1);
    REQUIRE(before->takes.size() == 64);
    for (const auto& [take, source] : before->takes) {
        REQUIRE(source.seams);
        CHECK((take.n <= 32 ? source.seams->end : source.seams->start) != nullptr);
    }
    // A fader changes nothing, and one that goes leaves what is stretched as it is.
    p.run("item.set", R"({"item": "it_40", "gain_db": -1})");
    CHECK(prepare()->joins == before->joins);
    p.run("item.remove", R"({"item": "it_40"})");
    const auto after = prepare();
    for (const auto& [take, source] : after->takes)
        CHECK(source.data == before->takes.at(take).data);
}

TEST_CASE("more channels than one stretcher takes are joined all the same") {
    const std::vector<Mic> mics(3, Mic{.level = .2, .own = .001, .channels = 60});
    Band p(mics, {0, 1.1, 2.2}, .8, sine);
    const auto prepared =
        requireValue(p.app->media().prepareSources(p.app->head(), p.app->projectDir(), kRate));
    for (const auto& [take, source] : prepared->takes) {
        REQUIRE(source.seams);
        CHECK((take.n <= 3 ? source.seams->end : source.seams->start) != nullptr);
    }
}

TEST_CASE("microphones whose files aren't equally long are read from the same place in time") {
    // The second one was stopped .1 s later, which is heard only where its item is that long.
    const std::vector<Mic> mics{{}, {.level = .7, .longer = .1}};
    Band cut(mics, {0, 1.31, 2.77}, .8, bass);
    const auto y = cut.tracks();
    const auto join = cut.frameOf(1.31), near = frames(.45);
    CHECK(apart(y[0], y[1], 0, .7, join - near, join + near) < -33);
    // From another cache, and once the first one is gone, whose place was asked for.
    CHECK(cut.tracks() == y);
    cut.run("item.set", R"({"item": "it_3", "mute": true})");
    cut.run("item.set", R"({"item": "it_3", "mute": false})");
    CHECK(cut.tracks() == y);
    // Its parts are the item that was split.
    cut.run("item.split", R"({"item": "it_2", "at": 2.9})");
    CHECK(cut.tracks() == y);
}

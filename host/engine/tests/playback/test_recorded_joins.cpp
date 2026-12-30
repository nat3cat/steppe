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

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;

namespace {
constexpr double kRate = 48000;
using Samples = std::vector<float>;
using Sound = std::function<double(double)>;  // at a time in seconds

double sine(double t) { return .4 * std::sin(2 * std::numbers::pi * 220.3 * t + .7); }
double chord(double t) {
    double y = 0;
    for (const double hz : {196., 246.94, 293.66, 392.1, 587.3, 1174.7})
        y += .1 * std::sin(2 * std::numbers::pi * hz * t + hz);
    return y;
}
double bass(double t) {
    double y = 0;
    for (int k = 1; k < 14; ++k)
        y += .3 / k * std::sin(2 * std::numbers::pi * 55.7 * k * t + k * k);
    return y;
}
// Pulses of a voice whose pitch sways, through three formants.
double voice(double t) {
    const double turns = 130 * t + 130 * .02 / 5 * std::sin(5 * t);
    double y = 0;
    for (int k = 1; k < 40; ++k) {
        double level = 0;
        for (const auto& [hz, wide] :
             {std::pair(600., 110.), std::pair(1100., 140.), std::pair(2600., 200.)})
            level += 1 / (1 + std::pow((k * 130 - hz) / wide, 2));
        y += .12 * level * std::sin(2 * std::numbers::pi * k * turns + .3 * k);
    }
    return y;
}
// Hits every .37 s that ring on, and a cymbal.
double drums(double t) {
    double y = 0;
    const auto hit = static_cast<int>(std::floor(t / .37));
    for (int h = std::max(0, hit - 4); h <= hit; ++h) {
        const double in = t - h * .37;
        y += .4 * std::exp(-in * 7) *
             std::sin(2 * std::numbers::pi * (90 + 60 * std::exp(-in * 30)) * in);
        for (int k = 0; k < 12; ++k)
            y += .012 * std::exp(-in * 3) *
                 std::sin(2 * std::numbers::pi * (3100. + 613.7 * k + 37 * (h % 5)) * in + k * k);
    }
    return y;
}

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

double rms(const Samples& y, std::int64_t from, std::int64_t to) {
    double sum = 0;
    for (std::int64_t k = from; k < to; ++k)
        sum += double(y[std::size_t(k)]) * double(y[std::size_t(k)]);
    return std::sqrt(sum / double(to - from));
}
std::int64_t frames(double seconds) { return std::llround(seconds * kRate); }
double dB(double x) { return 20 * std::log10(std::max(x, 1e-9)); }

// The peak of what is above 5 kHz within 5 ms of `at`, to the level around it.
double click(const Samples& y, std::int64_t at) {
    constexpr int kSide = 200;
    static const std::vector<double> taps = [] {
        std::vector<double> h(2 * kSide + 1);
        for (int k = -kSide; k <= kSide; ++k) {
            const double x = std::numbers::pi * k, c = 5000 / (kRate / 2);
            const double window = .5 + .5 * std::cos(std::numbers::pi * k / (kSide + 1));
            h[std::size_t(k + kSide)] =
                ((k == 0 ? 1 : 0) - (k == 0 ? c : std::sin(c * x) / x)) * window;
        }
        return h;
    }();
    double most = 0;
    for (std::int64_t k = at - 240; k < at + 240; ++k) {
        double sum = 0;
        for (int i = -kSide; i <= kSide; ++i)
            sum += taps[std::size_t(i + kSide)] * double(y[std::size_t(k + i)]);
        most = std::max(most, std::abs(sum));
    }
    return dB(most / rms(y, at - 4800, at + 4800));
}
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

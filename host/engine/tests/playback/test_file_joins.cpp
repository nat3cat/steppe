// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Items of different files that lie edge to edge, played at a rate that isn't the files' own: what
// was cut into files sounds as it did before, and a file that nothing follows ends as it would
// alone. (test_random_rows.cpp lays such items as well, and compares how they come to be heard.)
#include <supple/test/result.h>

#include <numbers>

#include "launcher/clip_player_support.h"

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;

namespace {
constexpr double kBegins = .1;  // seconds

struct Part {
    double rate = 48000, seconds = .25;
    double speed = 1;
    int passes = 1;  // more: a loop
    double gap = 0;  // seconds before it
    double fadeIn = 0, fadeOut = 0;
    bool keep = false;
    double level = .5;
    std::size_t channels = 1;
    double gain = 0;    // dB of its item, for which the file is quieter
    double longer = 0;  // frames of its file that its item is longer
};

struct Song : Project {
    int items = 0;
    double ends = kBegins;       // the last item
    std::vector<double> begins;  // each

    // Files that together are a constant, or a sine of `hz`, each played by an item. Each file is
    // also `trim` seconds longer than what is heard of it, at its end.
    explicit Song(const std::vector<Part>& parts, double hz = 0, double trim = 0) {
        for (const Part& part : parts) add(part, hz, trim);
    }
    void add(const Part& part, double hz = 0, double trim = 0) {
        const std::string number = std::to_string(++items);
        ends += part.gap;
        const auto heard = std::size_t(std::llround(part.seconds * part.rate));
        audio::AudioData a;
        a.sampleRate = part.rate;
        a.channels.assign(part.channels,
                          std::vector<float>(heard + std::size_t(std::llround(trim * part.rate))));
        for (std::size_t k = 0; k < heard; ++k)
            a.channels[0][k] =
                float(part.level * std::pow(10, -part.gain / 20) *
                      (hz > 0 ? wave(hz, ends + double(k) / part.rate / part.speed) : 1));
        for (auto& channel : a.channels) channel = a.channels[0];
        const auto path = root / (number + ".wav");
        REQUIRE(audio::writeWav(path, a, {.format = audio::SampleFormat::Float32}));
        runArgs("item.add",
                json::Value::object(
                    {{"track", "tr_1"}, {"audio_file", path.string()}, {"position", ends * 2}}));
        if (part.speed != 1)
            runArgs("take.set", json::Value::object({{"take", "tk_" + number},
                                                     {"playrate", part.speed},
                                                     {"preserve_pitch", part.keep}}));
        const double lasts = (double(heard) + part.longer) / part.rate / part.speed * part.passes;
        runArgs("item.set", json::Value::object({{"item", "it_" + number},
                                                 {"loop", part.passes > 1},
                                                 {"length", lasts * 2},
                                                 {"gain_db", part.gain},
                                                 {"fade_in", part.fadeIn},
                                                 {"fade_out", part.fadeOut}}));
        // (Two files with the same in them are one.)
        REQUIRE(app->head().media.size() == std::size_t(items));
        begins.push_back(ends);
        ends += lasts;
    }
    static double wave(double hz, double at) {
        return std::sin(2 * std::numbers::pi * hz * (at - kBegins) + .7);
    }
    // The project's and the device's.
    void setRate(double hz) {
        rate = hz;
        auto txn = requireValue(app->beginTransaction(kOrigin, "Rate"));
        model::Project project = app->txn().project();
        project.sampleRate = hz;
        app->txn().setProject(std::move(project));
        REQUIRE(app->commitTransaction(txn));
    }
    void playrate(double by, bool keep) {
        runArgs("transport.playrate.set",
                json::Value::object({{"rate", by}, {"preserve_pitch", keep}}));
    }
    std::int64_t frameAt(double seconds) const { return time::samplesAt(seconds, rate); }
    double rate = 48000;
};

// How far `is` is at most from what `want` says of its frames, from `from` up to `to`.
template <typename Want>
double furthest(const std::vector<float>& is, std::int64_t from, std::int64_t to, Want&& want) {
    REQUIRE(from >= 0);
    REQUIRE(to <= std::ssize(is));
    double worst = 0;
    for (std::int64_t k = from; k < to; ++k)
        worst = std::max(worst, std::abs(double(is[std::size_t(k)]) - want(k)));
    return worst;
}
}  // namespace

TEST_CASE("items of different files that lie edge to edge sound as one at another rate") {
    struct Case {
        std::string name;
        std::vector<Part> parts;
        bool sine = true;
    };
    const std::vector<Case> cases = {
        {"of the same rate", {{}, {.seconds = .26}}},
        {"of 44.1 kHz", {{.rate = 44100}, {.rate = 44100, .seconds = .26}}},
        {"of 44.1 and 48 kHz", {{.rate = 44100}, {}}},
        {"of 48 and 44.1 kHz", {{}, {.rate = 44100}}},
        {"of 96 kHz and one at another speed", {{.rate = 96000}, {.speed = 1.25}}},
        // Its frames aren't the song's, so a sine goes on by up to half of one later.
        {"that ends between two frames", {{.rate = 44100, .seconds = .2501}, {}}, false},
        {"behind a loop", {{.passes = 3}, {.seconds = .26}}, false},
        {"before a loop", {{}, {.seconds = .26, .passes = 3}}, false},
        {"three, one of which is shorter than what is heard at once",
         {{}, {.seconds = .0002}, {.seconds = .26}},
         false},
    };
    for (const auto& [name, parts, sine] : cases)
        for (const double hz : {0., 993.})
            for (const double rate : {44100., 48000., 96000.}) {
                if (hz > 0 && !sine) continue;
                CAPTURE(name);
                CAPTURE(hz);
                CAPTURE(rate);
                Song p(parts, hz);
                p.setRate(rate);
                const auto y = p.render(p.ends + .1, {});
                // (What begins and ends alone rings on there, as everywhere.)
                CHECK(furthest(y, p.frameAt(kBegins) + 100, p.frameAt(p.ends) - 100, [&](auto k) {
                          return .5 * (hz > 0 ? Song::wave(hz, double(k) / rate) : 1);
                      }) < 2e-3);
            }
}

TEST_CASE("a file doesn't end low where another one is stretched beside it") {
    for (const bool first : {true, false})
        for (const double rate : {44100., 96000.}) {
            CAPTURE(first);
            CAPTURE(rate);
            const Part stretched{.seconds = .26, .speed = .8, .keep = true};
            Song p(first ? std::vector<Part>{{}, stretched} : std::vector<Part>{stretched, {}});
            p.setRate(rate);
            const auto y = p.render(p.ends + .1, {});
            const std::int64_t join = p.frameAt(p.begins[1]);
            CHECK(furthest(y, first ? join - 500 : join, first ? join : join + 500,
                           [](auto) { return .5; }) < 1e-4);
        }
}

TEST_CASE("a quiet file that is turned up doesn't play the start of a loud one beside it") {
    for (const auto& [first, second] :
         std::vector<std::pair<double, double>>{{24, 0}, {0, 24}, {24, -20}, {-20, 24}})
        for (const double by : {1., 1.25}) {  // resampled, and through a converter
            CAPTURE(first);
            CAPTURE(second);
            CAPTURE(by);
            Song p({{.gain = first}, {.seconds = .26, .gain = second}});
            if (by == 1)
                p.setRate(44100);
            else
                p.playrate(by, false);
            const auto y = p.render(p.ends + .1, {});
            // As they begin and end alone, which rings a little.
            CHECK(furthest(y, 0, std::ssize(y), [](auto) { return 0.; }) < .56);
        }
}

TEST_CASE("items go on into each other though the file before them is missing") {
    Song p({{.seconds = .2}, {}, {.seconds = .26}});
    p.setRate(44100);
    REQUIRE(std::filesystem::remove(p.root / "1.wav"));
    const auto y = p.render(p.ends + .1, {});
    CHECK(furthest(y, 0, p.frameAt(p.begins[1]) - 100, [](auto) { return 0.; }) < 1e-3);
    CHECK(furthest(y, p.frameAt(p.begins[1]) + 100, p.frameAt(p.ends) - 100,
                   [](auto) { return .5; }) < 2e-3);
}

// A beat at 130 bpm in a file: as long as the beat, but for less than a frame.
const Part kGridBeat{.seconds = 22153 / 48000., .longer = 11. / 13};

TEST_CASE("an item that is longer than its file by less than a frame doesn't end in silence") {
    // Laid again and again, two of three beats last one frame more than the file does.
    for (const auto& [name, last] : std::vector<std::pair<std::string, std::optional<Part>>>{
             {"beats alone", {}},
             {"before a file of another rate", Part{.rate = 44100}},
             {"before one that is stretched", Part{.seconds = .26, .speed = .8, .keep = true}}})
        for (const double playrate : {1., .75, 1.25})
            for (const double rate : {48000., 44100., 96000.}) {
                CAPTURE(name);
                CAPTURE(playrate);
                CAPTURE(rate);
                if (last && last->keep && playrate != 1) continue;  // (that begins as it does)
                std::vector<Part> parts;
                for (int i = 0; i < 6; ++i) {
                    parts.push_back(kGridBeat);
                    parts.back().level += i * 1e-6;  // (No two are the same.)
                }
                if (last) parts.push_back(*last);
                Song p(parts);
                p.setRate(rate);
                if (playrate != 1) p.playrate(playrate, false);
                const auto y = p.render(p.ends + .1, {});
                const bool plain = rate == 48000 && playrate == 1;
                CHECK(furthest(y, p.frameAt(kBegins / playrate) + 100,
                               p.frameAt(p.begins.back() / playrate) + (plain && !last ? 22153 : 0),
                               [](auto) { return .5; }) < (plain ? 1e-5 : 2e-3));
                if (plain && !last) CHECK(y[std::size_t(p.frameAt(p.ends))] == 0);
            }
}

TEST_CASE("what a file lacks lies between its last frame and the next one") {
    const auto of = [](Part next) {
        Part first = kGridBeat;
        first.seconds += 1. / 48000;  // (This one begins on a frame.)
        first.longer = -2. / 13;
        Song p({first, kGridBeat, next}, 220);
        const auto y = p.render(p.ends + .1, {});
        const auto end = std::size_t(p.frameAt(p.begins[2]));
        return std::vector<float>(y.begin() + std::ptrdiff_t(end) - 3,
                                  y.begin() + std::ptrdiff_t(end) + 1);
    };
    // One that goes on with it, or fades in, or begins later.
    const auto on = of({.level = .25});
    CHECK(on[2] == doctest::Approx((9 * (on[1] + on[3]) - on[0] - on[3]) / 16).epsilon(.05));
    CHECK(of({.fadeIn = .01})[2] == 0);
    CHECK(of({.gap = .001})[2] == 0);
    // Another whole frame is silence that someone wanted.
    Part longer = kGridBeat;
    longer.longer = 1;
    Song p({longer, {}});
    CHECK(p.render(p.ends, {})[std::size_t(p.frameAt(p.begins[1])) - 1] == 0);
}

TEST_CASE("a beat that is printed and repeated on the grid has no silent frame") {
    Song p({{.seconds = 1.9}});
    p.run("tempo.set", R"({"points": [{"beat": 0, "bpm": 130}]})");
    p.run("item.set", R"({"item": "it_1", "position": 3, "length": 1})");
    const auto print = [&](const std::string& item) {
        const auto job = p.run("item.consolidate", R"({"items": [")" + item + R"("]})");
        for (;;) {
            p.bus->flushJobEvents();
            const auto status = requireValue(p.bus->jobs().status(job.find("job")->asString()));
            const std::string now = status.find("status")->asString();
            if (now == "done") return;
            REQUIRE((now == "queued" || now == "running"));
            std::this_thread::yield();
        }
    };
    print("it_1");
    for (int i = 1; i < 8; ++i)
        p.runArgs("item.duplicate", json::Value::object({{"item", "it_1"}, {"to", 3 + i}}));
    const auto now = p.app->head();
    REQUIRE(now.items.size() == 8);
    REQUIRE(
        now.media.find(*now.takes.find(*now.items.begin()->value->activeTake)->source)->frames ==
        22153);
    const auto y = p.render(6, {});
    const std::int64_t from = p.frameAt(3 * 60 / 130.), to = p.frameAt(11 * 60 / 130.);
    CHECK(furthest(y, from, to - 1, [](auto) { return .5; }) < 1e-5);
    // And neither has a print of one of these, or what is beside it.
    std::vector<std::string> items;
    for (const auto& e : now.items) items.push_back(e.id.str());
    for (const std::string& item : items) {
        print(item);
        CHECK(furthest(p.render(6, {}), 0, std::ssize(y),
                       [&](auto k) { return double(y[std::size_t(k)]); }) == 0);
    }
}

TEST_CASE("a clip that is longer than its file by less than a frame repeats without a silent one") {
    for (const auto& [loop, rate] : std::vector<std::pair<bool, double>>{
             {false, 48000}, {true, 48000}, {false, 44100}, {true, 44100}, {true, 96000}}) {
        CAPTURE(loop);
        CAPTURE(rate);
        Song p({kGridBeat});
        p.setRate(rate);
        p.run("item.remove", R"({"item": "it_1"})");
        p.runArgs("clip.add", json::Value::object({{"track", "tr_1"},
                                                   {"scene", "sc_1"},
                                                   {"audio_file", (p.root / "1.wav").string()}}));
        const double beat = 60 / 130.;
        json::Value set =
            json::Value::object({{"clip", "cl_1"}, {"length", loop ? 2.5 * beat : beat}});
        if (loop) set["loop"] = json::Value::object({{"on", true}, {"start", 0}, {"length", beat}});
        p.runArgs("clip.set", set);
        const auto y = p.render(4, {launch(12000, "cl_1")});
        CHECK(furthest(y, 12000 + 480, p.frameAt(4), [](auto) { return .5; }) <
              (rate == 48000 ? 1e-5 : 2e-3));
        if (rate != 48000) continue;
        for (const bool ahead : {false, true}) {
            const Live live = playLive(
                p.app->head(), p.app->projectDir(),
                engine::test::patient(
                    withoutDeviceFades(ahead ? EngineOptions{.workers = 0} : kInCallback)),
                256, 256 * 700, {{0, {request("tr_1", "cl_1")}, model::LaunchQuantize::None}});
            const auto want = p.render(4, live.log);
            CHECK(differences(live.left, live.latency, want, 256 * 700 - live.latency) ==
                  "no frame differs");
        }
    }
}

TEST_CASE("a file ends as it would alone unless another one lies against it") {
    struct Case {
        std::string name;
        Part first, second;
        double trim = 0;
    };
    for (const auto& [name, first, second, trim] : std::vector<Case>{
             {"a millisecond later", {}, {.seconds = .26, .gap = .001}},
             {"one fades out", {.fadeOut = .01}, {.seconds = .26}},
             {"one fades in", {}, {.seconds = .26, .fadeIn = .01}},
             {"it ends before its file does", {}, {.seconds = .26}, .01},
         })
        for (const double rate : {44100., 96000.}) {
            CAPTURE(name);
            CAPTURE(rate);
            Song alone({first}, 0, trim), both({first, second}, 0, trim);
            alone.setRate(rate);
            both.setRate(rate);
            const double until = both.ends + .1;
            const auto want = alone.render(until, {}), is = both.render(until, {});
            const std::int64_t join = both.frameAt(both.begins[1]);
            CHECK(furthest(is, 0, join, [&](auto k) { return double(want[std::size_t(k)]); }) == 0);
            // Nothing is heard behind it.
            CHECK(furthest(want, both.frameAt(alone.ends), std::ssize(want),
                           [](auto) { return 0.; }) == 0);
        }
}

TEST_CASE("a recording that is cut and printed part by part plays as before at another rate") {
    for (const double rate : {44100., 96000.}) {
        CAPTURE(rate);
        Song whole({{.seconds = .5}}, 993), parts({{.seconds = .5}}, 993);
        parts.run("item.split", R"({"item": "it_1", "at": 0.7})");
        for (const char* item : {"it_1", "it_2"}) {
            const auto job =
                parts.run("item.consolidate", R"({"items": [")" + std::string(item) + R"("]})");
            for (;;) {
                parts.bus->flushJobEvents();
                const auto status =
                    requireValue(parts.bus->jobs().status(job.find("job")->asString()));
                const std::string now = status.find("status")->asString();
                if (now == "done") break;
                REQUIRE((now == "queued" || now == "running"));
                std::this_thread::yield();
            }
        }
        std::set<model::Id> files;
        const auto now = parts.app->head();
        for (const auto& e : now.items) files.insert(*now.takes.find(*e.value->activeTake)->source);
        REQUIRE(files.size() == 2);
        whole.setRate(rate);
        parts.setRate(rate);
        const auto want = whole.render(.7, {}), is = parts.render(.7, {});
        CHECK(furthest(is, 0, std::ssize(is),
                       [&](auto k) { return double(want[std::size_t(k)]); }) < 2e-3);
    }
}

TEST_CASE("items of different files that lie edge to edge sound as one under a playrate") {
    // (One of two channels has a converter of its own.)
    for (const auto& [keep, channels] :
         std::vector<std::pair<bool, std::size_t>>{{false, 1}, {false, 2}, {true, 1}})
        for (const double hz : {0., 993.}) {
            CAPTURE(keep);
            CAPTURE(channels);
            CAPTURE(hz);
            Song whole({{.seconds = .51}}, hz),
                parts({{.channels = channels}, {.seconds = .26}}, hz);
            for (Song* p : {&whole, &parts}) p->playrate(1.25, keep);
            const auto want = whole.render(.6, {}), is = parts.render(.6, {});
            CHECK(furthest(want, 9600, 14400, [](auto) { return 0.; }) > .4);
            CHECK(furthest(is, 0, std::ssize(is),
                           [&](auto k) { return double(want[std::size_t(k)]); }) < 1e-6);
        }
}

TEST_CASE("a stretched hit isn't heard before its item, in one that ends within its file") {
    // The first is silent and cut off where the second begins.
    Song p({{.level = 0}}, 0, .1);
    p.add({.seconds = .26});
    p.playrate(1.25, true);
    const auto y = p.render(.6, {});
    const std::int64_t join = p.frameAt(p.begins[1] / 1.25);
    CHECK(furthest(y, 0, join, [](auto) { return 0.; }) == 0);
    CHECK(furthest(y, join, join + 4800, [](auto) { return 0.; }) > .3);
}

TEST_CASE("takes that are given back as they were recorded have no silent frame between them") {
    for (const bool keep : {false, true})
        for (const double speed : {.5, .8, 1.25, 2.})
            for (const double longer : {0., .3, .8}) {
                CAPTURE(keep);
                CAPTURE(speed);
                CAPTURE(longer);
                // (A level of its own makes each a file of its own.)
                std::vector<Part> parts;
                for (int i = 0; i < 8; ++i)
                    parts.push_back({.seconds = (22153. + i) / 48000,
                                     .speed = speed,
                                     .keep = keep,
                                     .level = .5 + i * 1e-6,
                                     .longer = longer});
                Song p(parts);
                p.playrate(1 / speed, keep);
                const auto y = p.render(p.ends + .1, {});
                CHECK(furthest(y, p.frameAt(kBegins * speed) + 100,
                               p.frameAt(p.begins.back() * speed) + 4800,
                               [](auto) { return .5; }) < 1e-3);
            }
}

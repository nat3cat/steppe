// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A take that plays through late effects of its own goes on as it was whatever an edit does to one
// of them or to its item: no gap, no jump in time and no step.
#include <clap/clap.h>
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "playback/playing_rig.h"
#include "supple/host/instance.h"
#include "supple/test/result.h"

using namespace playing_rig;
using model::Id;

namespace {

// Effects of the take, each by a letter: A, B and C are delays, which is their latency, G
// halves what it hears, and O turns its level by a clock of its own, a cycle in 9600 frames, which
// a frame heard twice puts forward.
constexpr int kA = 1000, kB = 300, kC = 500;

struct TakeRig : Playing {
    std::map<char, Id> effects;

    static model::FxInstance made(model::EditTxn& t, char letter) {
        model::FxInstance fx;
        if (letter == 'G') {
            fx.plugin.id = "com.suppleaudio.test.gain";
            fx.patch = j(R"({"schema": "supple.test-gain-patch/1.0", "params": {"gain": -6}})");
            return fx;
        }
        const int late = letter == 'A' ? kA : letter == 'B' ? kB : kC;
        const std::vector<std::uint8_t> state =
            letter == 'O' ? std::vector<std::uint8_t>{26, CLAP_PROCESS_CONTINUE, 0, 0}
                          : std::vector<std::uint8_t>{49, std::uint8_t(late & 0xff),
                                                      std::uint8_t(late >> 8), 0};
        fx.plugin.id = "com.suppleaudio.test.edge";
        fx.state = "sha256:" + sha256Hex(state);
        t.putBlob(*fx.state, std::make_shared<const model::Blob>(model::Blob{state}));
        return fx;
    }
    template <class Change>
    void edit(Change&& change) {
        const auto step = app->beginTransaction(kTest, "Take");
        REQUIRE(step);
        change(app->txn());
        REQUIRE(app->commitTransaction(*step));
    }
    // The take's effects are these from now on, those it had going on.
    void chain(const std::string& letters) {
        edit([&](model::EditTxn& t) {
            std::vector<Id> ids;
            for (const char c : letters) {
                if (!effects.contains(c)) effects[c] = t.create(made(t, c));
                ids.push_back(effects[c]);
            }
            t.modify<model::Take>({model::Kind::Take, 1}, [&](auto& take) { take.chain = ids; });
            for (auto it = effects.begin(); it != effects.end();) {
                const bool gone = letters.find(it->first) == std::string::npos;
                if (gone) t.remove<model::FxInstance>(it->second);
                it = gone ? effects.erase(it) : std::next(it);
            }
        });
    }
    // Until both executors play what the edit made of it, a restart's second plan too.
    void take() {
        for (int i = 0; i < 4; ++i) {
            app->tick();
            settle();
            to((backend.cycles() + 4) * kBlock);
        }
    }
};

struct Heard {
    float step = 0;     // the largest between two frames
    double beside = 0;  // the furthest from what is to be heard
};
Heard heard(const std::vector<float>& out, std::int64_t from, std::int64_t to,
            const std::function<double(std::int64_t)>& low,
            const std::function<double(std::int64_t)>& high) {
    Heard all;
    REQUIRE(out.size() >= std::size_t(to));
    for (std::int64_t i = from; i < to; ++i) {
        const double x = double(out[std::size_t(i)]), a = low(i), b = high(i);
        all.step = std::max(all.step, std::fabs(out[std::size_t(i)] - out[std::size_t(i - 1)]));
        all.beside = std::max({all.beside, std::min(a, b) - x, x - std::max(a, b)});
    }
    return all;
}

// Where the wave is steepest, so that what comes late or early is far from it.
constexpr std::int64_t kEdit = kSecond * 7 / 5, kEnd = kSecond * 21 / 10;

}  // namespace

TEST_CASE("a take goes on through its late effects as one of them comes, goes or starts again" *
          doctest::description("rt")) {
    using Steps = std::vector<std::function<void(TakeRig&)>>;
    const auto now = [](const char* letters) {
        return [letters](TakeRig& f) { f.chain(letters); };
    };
    const auto again = [](char letter) {
        return [letter](TakeRig& f) {
            f.run("fx.restart", json::Value::object({{"fx", f.effects.at(letter).str()}}));
        };
    };
    const auto offline = [](char letter, bool off) {
        return [letter, off](TakeRig& f) {
            f.edit([&](model::EditTxn& t) {
                t.modify<model::FxInstance>(f.effects.at(letter),
                                            [&](auto& fx) { fx.offline = off; });
            });
        };
    };
    // Another latency, for which it starts again.
    const auto later = [](char letter, int frames) {
        return [letter, frames](TakeRig& f) {
            f.edit([&](model::EditTxn& t) {
                const std::vector<std::uint8_t> state{49, std::uint8_t(frames & 0xff),
                                                      std::uint8_t(frames >> 8), 0};
                const auto hash = "sha256:" + sha256Hex(state);
                t.putBlob(hash, std::make_shared<const model::Blob>(model::Blob{state}));
                t.modify<model::FxInstance>(f.effects.at(letter),
                                            [&](auto& fx) { fx.state = hash; });
            });
        };
    };
    struct Edit {
        const char* name;
        const char* before;
        Steps edit;
        double from = 1, to = 1;  // times the wave
        double within = 1e-3;     // of what is to be heard
    };
    const Edit edits[] = {
        {"one in front", "A", {now("BA")}},
        {"one behind", "A", {now("AB")}},
        {"one between two", "AC", {now("ABC")}},
        {"the first removed", "BA", {now("A")}},
        {"the last removed", "AB", {now("A")}},
        {"the middle one removed", "ABC", {now("AC")}},
        {"two that change places", "AB", {now("BA")}},
        {"three that turn", "ABC", {now("CAB")}},
        {"one for another at the end", "AB", {now("AC")}},
        {"one for another at the start", "BA", {now("CA")}},
        {"the first again", "BA", {again('B')}},
        {"the last again", "AB", {again('B')}},
        {"the middle one again", "ABC", {again('B')}},
        {"the first later", "BA", {later('B', 700)}},
        {"the last later", "AB", {later('B', 700)}},
        {"the first sooner", "BA", {later('B', 40)}},
        {"the last sooner", "AB", {later('B', 40)}},
        {"the first off", "BA", {offline('B', true)}},
        {"the last off", "AB", {offline('B', true)}},
        {"two edits at once", "A", {now("AB"), now("CAB")}},
        // (At another playrate each has a plan, the second amid the 3 ms in which the first one's
        // step fades.)
        {"there and back at once", "AB", {now("A"), now("AB")}, 1, 1, 5e-3},
        {"a gain in front", "AB", {now("GAB")}, 1, .5},
        {"a gain between", "AB", {now("AGB")}, 1, .5},
        {"a gain behind", "AB", {now("ABG")}, 1, .5},
        {"a gain in front removed", "GAB", {now("AB")}, .5, 1},
        {"a gain between removed", "AGB", {now("AB")}, .5, 1},
        {"a gain that goes to the end", "GAB", {now("ABG")}, .5, .5},
        {"a gain that goes to the start", "ABG", {now("GAB")}, .5, .5},
        {"a gain and a late one in front", "A", {now("GBA")}, 1, .5},
        {"a gain and a late one behind", "A", {now("AGB")}, 1, .5},
    };
    double rate = 1;
    SUBCASE("at the project's tempo") {}
    SUBCASE("at another playrate") { rate = .8; }
    const double half = std::pow(10, -6 / 20.);
    for (const EngineOptions& options : kExecutors)
        for (const Edit& edit : edits) {
            INFO(std::string(edit.name)
                 << ", anticipative " << options.anticipative << ", workers " << options.workers);
            TakeRig f;
            f.run("track.add", "{}");
            f.add("tr_1", 0);
            f.chain(edit.before);
            if (rate != 1)
                f.run("transport.playrate.set", R"({"rate": 0.8, "preserve_pitch": false})");
            f.play(options);
            f.to(kEdit);
            for (const auto& step : edit.edit) step(f);
            f.take();
            f.to(kEnd);
            const auto out = f.stop();
            const auto times = [&](double level) {
                const double by = level == 1 ? 1 : half;
                return [&, by](std::int64_t i) { return by * wave(double(i) / kSecond * rate); };
            };
            const Heard way = heard(out, kSecond, kEnd, times(edit.from), times(edit.to));
            CHECK(way.step < 0.5 * 1.6 / 144);  // 3 ms
            CHECK(way.beside < edit.within);
            const Heard then = heard(out, kEnd - 100, kEnd, times(edit.to), times(edit.to));
            CHECK(then.beside < 1e-3);
        }
}

TEST_CASE("an effect of a take hears each frame once where one in front of it comes or goes" *
          doctest::description("rt")) {
    // What it has going on, a tail or a cycle, stays as it is.
    const std::pair<const char*, const char*> edits[] = {
        {"AO", "BAO"}, {"BAO", "AO"}, {"O", "BO"}, {"BO", "O"}, {"O", "OB"}, {"AO", "AOB"}};
    for (const EngineOptions& options : kExecutors)
        for (const auto& [before, after] : edits) {
            INFO(std::string(before) << " to " << std::string(after) << ", anticipative "
                                     << options.anticipative << ", workers " << options.workers);
            std::vector<float> plays[2];
            for (const bool edited : {false, true}) {
                TakeRig f;
                f.run("track.add", "{}");
                f.add("tr_1", 0);
                f.chain(before);
                f.play(options);
                f.to(kEdit);
                if (edited) f.chain(after);
                f.take();
                f.to(kEnd);
                plays[edited] = f.stop();
            }
            double off = 0;
            for (std::size_t i = kSecond; i < std::size_t(kEnd); ++i)
                off = std::max(off, std::fabs(double(plays[0].at(i)) - double(plays[1].at(i))));
            CHECK(off < 1e-4);
        }
}

TEST_CASE("an item that an edit puts behind the playhead begins with its envelopes' values" *
          doctest::description("rt")) {
    // Also where that is between two points of the grid at which curves are read: what its effect
    // was told before the edit is no longer the curve's.
    constexpr std::int64_t kBegins = kSecond * 7 / 5 + 17;
    for (const EngineOptions& options : kExecutors) {
        INFO("anticipative " << options.anticipative << ", workers " << options.workers);
        TakeRig f;
        f.run("track.add", "{}");
        auto args = json::Value::object({{"track", "tr_1"}, {"position", 0}, {"length", 15}});
        args["audio_file"] = f.file("constant.wav", [](double) { return 0.25; });
        f.run("item.add", args);
        f.run("fx.add", R"({"take": "tk_1", "plugin": "Test Gain"})");
        f.run("env.add", R"({"fx": "fx_1", "param": "gain",
                             "points": [{"beat": 0, "value": 0}, {"beat": 4, "value": -40}]})");
        f.play(options);
        f.to(kSecond / 2);
        f.edit([&](model::EditTxn& t) {
            t.modify<model::Item>({model::Kind::Item, 1},
                                  [&](auto& item) { item.position = double(kBegins) / 24000; });
        });
        f.settle();
        f.to(kSecond * 2);
        const auto out = f.stop();
        const auto offline =
            requireValue(f.app->renderSession(f.app->head(), {.endSeconds = 2})).audio.channels[0];
        REQUIRE(offline.at(std::size_t(kBegins - 1)) == 0);
        REQUIRE(offline.at(std::size_t(kBegins)) != 0);
        double off = 0;
        for (std::size_t i = std::size_t(kBegins); i < std::size_t(kBegins + kSecond / 4); ++i)
            off = std::max(off, std::fabs(double(out.at(i)) - double(offline.at(i))));
        CHECK(off < 1e-5);
    }
}

TEST_CASE("what is set in the window of a take's plug-in while the song stands is an edit") {
    // The plug-in says so in its next calls, which it gets as the song starts amid the item: with a
    // late effect behind it, to catch up.
    for (const EngineOptions& options : kExecutors) {
        INFO("anticipative " << options.anticipative << ", workers " << options.workers);
        TakeRig f;
        f.run("track.add", "{}");
        f.add("tr_1", 0);
        f.run("fx.add", R"({"take": "tk_1", "plugin": "com.suppleaudio.test.edge"})");
        const Id fx{model::Kind::Fx, 1};
        setEdgeMode(*f.app, fx, 54);  // only process() takes over what its editor sets
        f.edit([&](model::EditTxn& t) {
            const Id late = t.create(TakeRig::made(t, 'A'));
            t.modify<model::Take>({model::Kind::Take, 1},
                                  [&](auto& take) { take.chain.push_back(late); });
        });
        f.play(options);
        f.to(kSecond / 10);
        f.run("transport.stop");
        const auto turn = [&](int times) {
            for (int i = 0; i < times; ++i) {
                f.app->tick();
                f.settle();
                f.to((f.backend.cycles() + 1) * kBlock);
            }
        };
        turn(4);
        host::Instance* instance = f.app->instanceOf(fx);
        REQUIRE(instance);
        const auto version = f.app->head().version;
        REQUIRE(instance->openEditor({nativeWindowKind(), 0x123456789abULL}, 1));
        turn(4);
        REQUIRE(f.app->head().version == version);
        f.run("transport.seek", R"({"beat": 2})");
        f.run("transport.play");
        turn(8);
        const auto& params = f.app->head().fx.find(fx)->params;
        REQUIRE(params.contains(7));
        CHECK(params.at(7) == 10);
        CHECK(f.app->head().version == version + 1);
        CHECK(f.app->versions().history(1).front()->txn.label == "Plug-in parameter edit");
        instance->closeEditor();
        f.stop();
    }
}

TEST_CASE("a take's instrument behind a late effect plays its notes in time" *
          doctest::description("rt")) {
    double rate = 1;
    SUBCASE("at the project's tempo") {}
    SUBCASE("at another playrate") { rate = .8; }
    const auto onset = [&](bool clip, bool late, const EngineOptions& options) {
        Playing f;
        f.run("track.add", "{}");
        if (clip) {
            f.run("scene.add", "{}");
            f.run("clip.add", R"({"track": "tr_1", "scene": "sc_1",
                                  "notation": "1: r:q C4:q r:h"})");
            f.run("clip.set", R"({"clip": "cl_1", "quantize": "beat"})");
        } else {
            f.run("item.add", R"({"track": "tr_1", "position": 0, "length": 4,
                                  "notation": "1: r:q C4:q r:h"})");
        }
        if (late)
            f.run("fx.add", R"({"take": "tk_1", "plugin": "Test Gain",
                                "patch": {"params": {"latency": "short"}}})");
        f.run("fx.add", R"({"take": "tk_1", "plugin": "Test MIDI State"})");
        if (rate != 1) f.run("transport.playrate.set", R"({"rate": 0.8, "preserve_pitch": false})");
        f.play(options);
        if (clip) f.to(kSecond / 5);
        if (clip) f.run("launch.clip", R"({"clip": "cl_1"})");
        f.to(kSecond * 3 / 2);
        const auto out = f.stop();
        const auto first = std::ranges::find_if(out, [](float x) { return x != 0; });
        return first - out.begin();
    };
    const auto at = std::llround(double(kSecond) / 2 / rate);
    for (const EngineOptions& options : kExecutors) {
        INFO("anticipative " << options.anticipative << ", workers " << options.workers);
        CHECK(std::llabs(onset(false, true, options) - at) <= 1);
    }
    // Launched before the second beat, where it begins. (A launch comes behind what is rendered.)
    CHECK(std::llabs(onset(true, true, kExecutors[0]) - 2 * at) <= 1);
}

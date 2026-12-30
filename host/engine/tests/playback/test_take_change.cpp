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

#include "playback/playback_fixture.h"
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

TEST_CASE("an edit elsewhere while a take's effect starts again changes nothing of the take" *
          doctest::description("rt")) {
    // The next plan can come before the effect that starts again has played its first block. A gain
    // behind it and one in front go on.
    for (const char* letters : {"B", "GB", "BG", "GBA"})
        for (const EngineOptions& options : kExecutors) {
            INFO(std::string(letters)
                 << ", anticipative " << options.anticipative << ", workers " << options.workers);
            const auto played = [&](int edits) {
                TakeRig f;
                f.run("track.add", "{}");
                f.add("tr_1", 0);
                f.chain(letters);
                f.play(options);
                f.to(kEdit);
                // (The renderer is as far ahead whenever it is given a plan.)
                const auto wait = [&] {
                    f.settle();
                    engine_fixture::settle(*f.app->engine());
                };
                wait();
                f.run("fx.restart", json::Value::object({{"fx", f.effects.at('B').str()}}));
                for (int i = 0; i < 6; ++i) {
                    wait();
                    f.app->tick();
                    wait();
                    if (i < edits) {
                        f.run("track.add", "{}");
                        wait();
                    }
                    f.to((f.backend.cycles() + 1) * kBlock);
                }
                f.to(kEdit + kSecond / 4);
                return f.stop();
            };
            const auto alone = played(0);
            for (const int edits : {1, 6}) {
                const auto beside = played(edits);
                REQUIRE(beside.size() == alone.size());
                CHECK(std::mismatch(beside.begin(), beside.end(), alone.begin()).first -
                          beside.begin() ==
                      std::ptrdiff_t(alone.size()));
            }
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
        if (clip) f.launch("cl_1");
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

TEST_CASE("an item with late effects sounds as it does without them however it is entered" *
          doctest::description("rt")) {
    using Step = std::function<void(TakeRig&)>;
    const auto does = [](const char* command, const char* args) {
        return [=](TakeRig& f) { f.run(command, args); };
    };
    struct Kind {
        const char* name;
        Step make;
        bool notes = false;
    };
    const Step wave1 = [](TakeRig& f) { f.add("tr_1", 1); };
    const Kind kinds[] = {
        {"audio", wave1},
        {"split",
         [&](TakeRig& f) { wave1(f), f.run("item.split", R"({"item": "it_1", "at": 2.3})"); }},
        {"faster",
         [&](TakeRig& f) {
             wave1(f),
                 f.run("take.set", R"({"take": "tk_1", "playrate": 1.5, "preserve_pitch": false})");
         }},
        {"stretched",
         [&](TakeRig& f) { wave1(f), f.run("take.set", R"({"take": "tk_1", "playrate": 0.75})"); }},
        {"short, looped",
         [&](TakeRig& f) {
             wave1(f), f.run("item.set", R"({"item": "it_1", "length": 2.5})");
             f.edit([](model::EditTxn& t) {
                 t.modify<model::Item>({model::Kind::Item, 1},
                                       [](auto& item) { item.loop = true; });
                 t.modify<model::Take>({model::Kind::Take, 1},
                                       [](auto& take) { take.startOffset = 7; });
             });
         }},
        {"notes",
         [](TakeRig& f) {
             f.run("item.add", R"({"track": "tr_1", "position": 1, "length": 6,
                                   "notation": "1: C4:q E4:h G4:q | C5:h+q E3:q"})");
         },
         true},
    };
    const Step play = does("transport.play", "{}"), stop = does("transport.stop", "{}");
    const auto to = [](double seconds) {
        return [=](TakeRig& f) {
            f.settle(), f.to(std::int64_t(seconds * kSecond));
            // As far as it goes, so that an edit comes in at the same frame each time.
            if (f.ahead) REQUIRE(f.app->engine()->awaitRendered(1 << 20));
        };
    };
    const Step heal = [](TakeRig& f) {
        if (f.app->head().media.empty()) return;  // notes stay split
        json::Value items = json::Value::array();
        for (const auto& item : f.app->head().items) items.push_back(item.id.str());
        f.run("item.heal", json::Value::object({{"items", items}}));
    };
    struct Way {
        const char* name;
        std::vector<Step> steps;
        // Whether each frame is the same. (A change of the playrate comes in where each has it
        // ready, and an instrument plays a held note on through a move, wherever it is in it.)
        bool audio = true, notes = true;
    };
    const Way ways[] = {
        {"from the start", {}},
        {"from amid it", {stop, does("transport.seek", R"({"beat": 2.7})"), play}},
        {"a seek", {to(.8), does("transport.seek", R"({"beat": 3.1})")}},
        {"a loop in it",
         {does("transport.loop",
               R"({"start_seconds": 0.8, "end_seconds": 1.3, "enabled": true})")}},
        {"a loop around its start",
         {does("transport.loop",
               R"({"start_seconds": 0.3, "end_seconds": 0.9, "enabled": true})")}},
        {"a loop left",
         {does("transport.loop", R"({"start_seconds": 0.8, "end_seconds": 1.1, "enabled": true})"),
          to(1.5), does("transport.loop", R"({"enabled": false})")}},
        {"louder amid it", {to(1.1), does("item.set", R"({"item": "it_1", "gain_db": -6})")}},
        {"moved amid it",
         {to(1.1), does("item.move", R"({"item": "it_1", "position": 0.5})")},
         true,
         false},
        {"shorter amid it", {to(1.1), does("item.set", R"({"item": "it_1", "length": 1.6})")}},
        {"at another playrate",
         {stop, does("transport.playrate.set", R"({"rate": 0.8, "preserve_pitch": false})"), play}},
        {"at another playrate from amid it",
         {stop, does("transport.playrate.set", R"({"rate": 1.3, "preserve_pitch": false})"),
          does("transport.seek", R"({"beat": 2.7})"), play}},
        {"another playrate amid it",
         {to(1.1), does("transport.playrate.set", R"({"rate": 0.8, "preserve_pitch": false})")},
         false,
         false},
        {"in a loop at another playrate",
         {stop, does("transport.playrate.set", R"({"rate": 0.8, "preserve_pitch": false})"),
          does("transport.loop", R"({"start_seconds": 0.8, "end_seconds": 1.3, "enabled": true})"),
          play}},
        {"healed amid it", {does("item.split", R"({"item": "it_1", "at": 1.6})"), to(1.1), heal}},
        {"split amid it", {to(1.1), does("item.split", R"({"item": "it_1", "at": 1.6})")}},
    };
    for (const EngineOptions& options : {kExecutors[0], kExecutors[2]})
        for (const Kind& kind : kinds)
            for (const Way& way : ways) {
                INFO(std::string(kind.name)
                     << ", " << std::string(way.name) << ", anticipative " << options.anticipative
                     << ", workers " << options.workers);
                std::vector<float> plays[3], part[3];
                for (const int late : {0, 1, 2}) {
                    if (late == 2 && !kind.notes) continue;
                    TakeRig f;
                    f.run("track.add", "{}");
                    kind.make(f);
                    f.edit([&](model::EditTxn& t) {
                        for (const auto& entry : f.app->head().takes) {
                            std::vector<Id> chain;
                            if (late == 2) {
                                model::FxInstance gain;
                                gain.plugin.id = "com.suppleaudio.test.gain";
                                gain.patch = j(R"({"schema": "supple.test-gain-patch/1.0",
                                                   "params": {"latency": "short"}})");
                                chain.push_back(t.create(gain));
                            }
                            if (kind.notes) {
                                model::FxInstance sine;
                                sine.plugin.id = "com.suppleaudio.test.sine";
                                chain.push_back(t.create(sine));
                            }
                            if (late == 1) chain.push_back(t.create(TakeRig::made(t, 'A')));
                            if (late) chain.push_back(t.create(TakeRig::made(t, 'B')));
                            t.modify<model::Take>(entry.id,
                                                  [&](auto& take) { take.chain = chain; });
                        }
                    });
                    if (&way == &ways[0]) {
                        OfflineSettings amid;
                        amid.startSeconds = 1.13, amid.endSeconds = 2;
                        part[late] = requireValue(f.app->renderSession(f.app->head(), amid))
                                         .audio.channels[0];
                    }
                    f.play(options);
                    for (const Step& step : way.steps) step(f);
                    f.take();
                    f.to(kSecond * 5 / 2);
                    plays[late] = f.stop();
                }
                for (const int late : {1, 2}) {
                    if (plays[late].empty()) continue;
                    double off = 0, loud = 0, steps[2] = {0, 0};
                    std::int64_t first = -1, last = -1;
                    for (std::size_t i = 0; i < std::size_t(kSecond * 5 / 2); ++i) {
                        const double d =
                            std::fabs(double(plays[0].at(i)) - double(plays[late].at(i)));
                        loud = std::max(loud, std::fabs(double(plays[0].at(i))));
                        off = std::max(off, d);
                        for (const int k : {0, late})
                            if (i)
                                steps[k != 0] = std::max(
                                    steps[k != 0],
                                    std::fabs(double(plays[k].at(i)) - double(plays[k].at(i - 1))));
                        if (d > 1e-4) last = std::int64_t(i), first = first < 0 ? last : first;
                    }
                    REQUIRE(part[late].size() == part[0].size());
                    double apart = 0;
                    for (std::size_t i = 0; i < part[0].size(); ++i)
                        apart =
                            std::max(apart, std::fabs(double(part[0][i]) - double(part[late][i])));
                    CHECK(apart < 1e-3);
                    CHECK(loud > .05);
                    INFO("late " << late << " from " << first << " to " << last);
                    if (kind.notes ? way.notes : way.audio) CHECK(off < 1e-3);
                    CHECK(steps[1] < steps[0] + .5 * 1.6 / 144);
                }
            }
}

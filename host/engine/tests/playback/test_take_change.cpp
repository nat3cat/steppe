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

}  // namespace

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

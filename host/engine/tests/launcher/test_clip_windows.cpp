// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Clips whose loop repeats a part of their content, on the timeline: an item for each pass, with
// which they sound as they did when they were launched.
#include <supple/host/app_paths.h>
#include <supple/test/result.h>

#include "launcher/clip_player_support.h"

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;

namespace {

// A clip of .35 s that repeats 0.1 s of its file from 0.05 s on: three passes and a half.
struct Windowed {
    Project p;
    std::string clip, take;
    explicit Windowed(double playrate = 1, bool preserve = false, double fade = 0) {
        auto args = j(R"({"track": "tr_1", "scene": "sc_1"})");
        args["audio_file"] = p.ramp("ramp.wav", 48000).string();
        clip = p.runArgs("clip.add", args)["clip"].asString();
        take = takeOf(p, clip.c_str());
        p.runArgs("take.set",
                  json::Value::object(
                      {{"take", take}, {"playrate", playrate}, {"preserve_pitch", preserve}}));
        auto set = j(R"({"length": 0.35, "loop": {"on": true, "start": 0.05, "length": 0.1}})");
        set["clip"] = clip;
        set["fade_in"] = set["fade_out"] = fade;
        p.runArgs("clip.set", set);
    }
    // What it plays, launched at beat 4 and left at the end of its first period.
    std::vector<float> launched() {
        return p.render(
            3, {launch(96000, "cl_1"), back(96000 + 16800, LaunchLogEntry::Action::Arrangement)});
    }
    json::Value atBeat4(json::Value args) {
        args["position"] = 4;
        return args;
    }
};

// The items of an answer that names the first one, and all if there are more.
std::vector<model::Id> itemsOf(const json::Value& done) {
    std::vector<model::Id> out;
    if (const auto* all = done.find("items"))
        for (const auto& item : all->asArray()) out.push_back(id(item.asString().c_str()));
    else
        out.push_back(id(done.find("item")->asString().c_str()));
    return out;
}

// A launched clip fades in over the arrangement for 5 ms, and out where it is left.
constexpr std::int64_t kFrom = 96000 + 240;
constexpr std::int64_t kEnd = 96000 + 16800;

}  // namespace

TEST_CASE("item.add and take.extract make an item for each pass of a clip's loop") {
    for (const bool moves : {false, true})
        for (const double fade : {0., .15}) {
            CAPTURE(moves);
            CAPTURE(fade);
            Windowed w(1, false, fade);
            const auto played = w.launched();
            auto args = json::Value::object({{"position", 4}});
            args[moves ? "take" : "clip"] = moves ? w.take : w.clip;
            if (!moves) args["track"] = "tr_1";
            const auto done = w.p.runArgs(moves ? "take.extract" : "item.add", args);
            const auto items = itemsOf(done);
            REQUIRE(items.size() == 4);
            const model::Session& s = w.p.app->head();
            double end = 2;
            for (const model::Id item : items) {
                const auto span = model::itemSpan(s, *s.items.find(item));
                CHECK(span.startSec == doctest::Approx(end));
                CHECK_FALSE(s.items.find(item)->loop);
                end = span.endSec;
            }
            CHECK(end == doctest::Approx(2.35));
            // A take that is moved stays the one it was.
            CHECK((s.items.find(items.front())->activeTake == id(w.take.c_str())) == moves);
            CHECK((s.clips.find(id("cl_1")) == nullptr) == moves);
            const auto [worst, first] = compare(played, 0, w.p.render(3, {}), kFrom, kEnd, 2e-5);
            CHECK_MESSAGE(first < 0, "from frame " << first << ", at most " << worst);
        }
}

TEST_CASE("each pass of a clip's loop begins where it did, however its audio is pitched") {
    // An octave up by speed alone, so that a loop from .05 s on begins at .1 s of the file.
    for (const std::string command : {"item.add", "take.extract", "scene.insert", "item.export"}) {
        CAPTURE(command);
        Windowed w;
        w.p.runArgs("take.set", json::Value::object(
                                    {{"take", w.take}, {"preserve_pitch", false}, {"pitch", 12}}));
        const auto played = w.launched();
        const auto path = w.p.root / "out.wav";
        json::Value args = json::Value::object();
        if (command == "scene.insert") {
            args = j(R"({"scene": "sc_1", "bar": 2, "bars": 1})");
        } else if (command == "item.export") {
            args["item"] = w.clip;
            args["path"] = path.string();
        } else if (command == "item.add") {
            args["track"] = "tr_1";
            args["clip"] = w.clip;
            args = w.atBeat4(args);
        } else {
            args["take"] = w.take;
            args = w.atBeat4(args);
        }
        w.p.runArgs(command, args);
        if (command == "item.export") {
            CHECK(requireValue(audio::readAudio(path)).channels[0][0] == rampAt(4800));
            continue;
        }
        // (Within two frames of the file: what is resampled is smoothed where its passes meet.)
        const auto [worst, first] =
            compare(played, 0, w.p.render(3, {}), kFrom, kFrom + 4000, 2. / (1 << 20));
        CHECK_MESSAGE(first < 0, "from frame " << first << ", at most " << worst);
    }
}

TEST_CASE("scene.insert repeats the passes of a clip's loop with each of its periods") {
    Windowed w;
    const auto played =
        w.p.render(4, {launch(96000, "cl_1"), back(192000, LaunchLogEntry::Action::Stop)});
    const auto done = w.p.run("scene.insert", R"({"scene": "sc_1", "bar": 2, "bars": 1})");
    // Five periods and the .25 s left.
    CHECK(done.find("items")->size() == 5 * 4 + 3);
    const auto [worst, first] = compare(played, 0, w.p.render(4, {}), kFrom, 192000);
    CHECK_MESSAGE(first < 0, "from frame " << first << ", at most " << worst);
}

TEST_CASE("an item for each pass keeps a clip's envelopes where they were") {
    Windowed w;
    auto env = j(R"({"param": "volume", "points": [{"seconds": 0, "value": 0},
                                                   {"seconds": 0.35, "value": -20}]})");
    env["take"] = w.take;
    w.p.runArgs("env.add", env);
    const auto played = w.launched();
    w.p.runArgs("item.add", w.atBeat4(json::Value::object({{"track", "tr_1"}, {"clip", w.clip}})));
    const auto [worst, first] = compare(played, 0, w.p.render(3, {}), kFrom, kEnd, 1e-6);
    CHECK_MESSAGE(first < 0, "from frame " << first << ", at most " << worst);
}

TEST_CASE("a pass that begins or ends inside a segment of an envelope plays its part of it") {
    // The curve goes on past the clip's end, and a tempo that changes on the way doesn't bend it.
    for (const std::string shape : {"linear", "slow", "fast_start", "fast_end"})
        for (const bool scene : {false, true}) {
            CAPTURE(shape);
            CAPTURE(scene);
            Windowed w;
            auto env = j(R"({"param": "volume", "points": [{"seconds": 0, "value": 0, "shape": ")" +
                         shape + R"("}, {"seconds": 0.5, "value": -20}]})");
            env["take"] = w.take;
            w.p.runArgs("env.add", env);
            w.p.run("tempo.set",
                    R"({"points": [{"beat": 0, "bpm": 120}, {"beat": 4.25, "bpm": 60}]})");
            const std::int64_t end = scene ? 96000 + 48000 : kEnd;
            const auto played = w.p.render(
                4, {launch(96000, "cl_1"), back(end, LaunchLogEntry::Action::Arrangement)});
            if (scene)
                w.p.run("scene.insert", R"({"scene": "sc_1", "bar": 2, "bars": 1})");
            else
                w.p.runArgs("item.add",
                            w.atBeat4(json::Value::object({{"track", "tr_1"}, {"clip", w.clip}})));
            // (A cut S-shape is within a thousandth of its segment.)
            const auto [worst, first] =
                compare(played, 0, w.p.render(4, {}), kFrom, end, shape == "slow" ? 3e-4 : 1e-6);
            CHECK_MESSAGE(first < 0, "from frame " << first << ", at most " << worst);
        }
}

TEST_CASE("a sweep of an effect that is cut keeps its course between an item and a clip") {
    const auto stock = host::stockPluginDir();
    if (!stock || !fs::exists(*stock / "Silt.clap")) {
        MESSAGE("partial build without Silt.clap");
        return;
    }
    // Two decades in four bars, even in octaves as the pivot is.
    const auto sweep = [](double beat) { return 50 * std::pow(100., beat / 16); };
    Project p(std::vector<fs::path>{*stock});
    p.run("item.add", R"({"track": "tr_1", "position": 4,
                          "notation": "voice bass; 1: C3:w | D3:w"})");
    const auto lane = [&](const std::string& take) {
        const model::Session& s = p.app->head();
        const auto& chain = s.takes.find(id(take.c_str()))->chain;
        std::vector<model::EnvPoint> points;
        for (const auto& e : s.envelopes)
            if (!chain.empty() && e.value->target.object == chain.front()) points = e.value->points;
        return points;
    };
    const std::string fx =
        p.run("fx.add", R"({"take": "tk_1", "plugin": "com.suppleaudio.silt"})")["fx"].asString();
    auto env = j(R"({"param": "pivot", "points": [{"beat": 0, "value": 50},
                                                  {"beat": 16, "value": 5000}]})");
    env["fx"] = fx;
    p.runArgs("env.add", env);

    // The item begins a bar into the sweep.
    const auto clip =
        p.run("clip.add", R"({"track": "tr_1", "scene": "sc_1", "item": "it_1"})")["clip"]
            .asString();
    const auto cut = lane(takeOf(p, clip.c_str()));
    REQUIRE(cut.size() == 2);
    CHECK(cut[0].pos == 0);
    CHECK(cut[0].value == doctest::Approx(sweep(4)));
    CHECK(cut[1].pos == doctest::Approx(12));
    CHECK(cut[1].value == doctest::Approx(5000));

    // The clip ends two bars before the sweep does.
    p.runArgs("clip.set", json::Value::object({{"clip", clip}, {"length", 4}}));
    p.runArgs("item.add",
              json::Value::object({{"track", "tr_1"}, {"clip", clip}, {"position", 32}}));
    const model::Session& s = p.app->head();
    const auto last = std::ranges::max_element(
        s.items, {}, [&](const auto& item) { return model::itemSpan(s, *item.value).startSec; });
    const auto laid = lane((*last).value->activeTake->str());
    REQUIRE(laid.size() >= 2);
    CHECK(laid[0].pos == doctest::Approx(32));
    CHECK(laid[0].value == doctest::Approx(sweep(4)));
    CHECK(laid[1].pos == doctest::Approx(36));
    CHECK(laid[1].value == doctest::Approx(sweep(8)));
}

TEST_CASE("a loop that would make more items than there may be is refused") {
    Windowed w;
    w.p.runArgs("clip.set",
                json::Value::object({{"clip", w.clip},
                                     {"length", 60},
                                     {"loop", j(R"({"on": true, "start": 0, "length": 0.001})")}}));
    const auto refused = requireError(w.p.bus->execute(
        {"item.add", w.atBeat4(json::Value::object({{"track", "tr_1"}, {"clip", w.clip}})),
         clip_player_test::kOrigin}));
    CHECK(refused.code == "clip.passes");
    CHECK_FALSE(refused.hint.empty());
}

TEST_CASE("item.export writes a clip's loop as often as it repeats") {
    Windowed w;
    const auto path = w.p.root / "out.wav";
    w.p.runArgs("item.export", json::Value::object({{"item", w.clip}, {"path", path.string()}}));
    const auto made = requireValue(audio::readAudio(path));
    REQUIRE(made.frames() == 16800);
    std::int64_t wrong = 0;
    for (std::int64_t k = 0; k < 16800; ++k)
        wrong += made.channels[0][std::size_t(k)] != rampAt(2400 + k % 4800);
    CHECK(wrong == 0);

    w.p.run("clip.add", R"({"track": "tr_1", "scene": "sc_2",
                            "notation": "voice bass; 1: G3:q A3:q B3:q C4:q"})");
    w.p.run("clip.set", R"({"clip": "cl_2", "length": 5,
                            "loop": {"on": true, "start": 1.5, "length": 2}})");
    const auto done = w.p.runArgs(
        "item.export",
        json::Value::object({{"item", "cl_2"}, {"path", (w.p.root / "out.mid").string()}}));
    // The end of A3, B3 and half of C4, twice, and the end of A3 with half of B3.
    CHECK(done.find("notes")->asInt() == 3 + 3 + 2);
}

TEST_CASE("a commit says which clip's loop it stretches in other phases than were heard") {
    for (const bool stretched : {false, true}) {
        CAPTURE(stretched);
        Windowed w(.8, stretched);
        // One that plays once repeats the part as well.
        w.p.runArgs("clip.set", json::Value::object({{"clip", w.clip}, {"mode", "once"}}));
        const auto done = w.p.run("launch.commit", R"({"performance":
            {"sample_rate": 48000, "start": 0, "frames": 144000,
             "launches": [{"frame": 96000, "track": "tr_1", "action": "clip", "clip": "cl_1",
                           "anchor": 96000, "anchor_beat": 4}]}})");
        CHECK(done.find("items")->size() == 4);
        const auto* tracks = done.find("stretched");
        CHECK((tracks && tracks->size() == 1) == stretched);
    }
}

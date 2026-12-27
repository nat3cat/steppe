// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The automation of a take stays on the sound it was drawn on, whatever moves that sound in its
// item.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "edits/warp_host.h"

using namespace supple;
using namespace supple::engine;
using namespace warp_test;
using model::Id;
using model::Kind;

namespace {
constexpr double kRate = 48000;

// A tone of two seconds on it_1, with a level drawn on its take.
struct Drawn : WarpHost {
    static constexpr Id kItem{Kind::Item, 1}, kTake{Kind::Take, 1};

    void draw(const char* shape = "linear") {
        const std::string s = std::string(R"(,"shape":")") + shape + "\"";
        run("env.add", R"({"take":"tk_1","param":"volume","points":[{"beat":0.5,"value":0)" + s +
                           R"(},{"beat":1.5,"value":-20)" + s + R"(},{"beat":2,"value":-3)" + s +
                           R"(},{"beat":3.5,"value":-30}]})");
    }
    std::vector<model::EnvPoint> points(std::uint32_t lane = 1) const {
        return app->head().envelopes.find({Kind::Envelope, lane})->points;
    }
    std::vector<double> beats() const {
        std::vector<double> out;
        for (const auto& p : points()) out.push_back(p.pos);
        return out;
    }
    double startBeat() const {
        const auto& s = app->head();
        return model::itemSpan(s, *s.items.find(kItem)).startBeat;
    }
    // The item from `beat` of the song on, or from before it, as the arrange view drops an edge.
    void trimStart(double beat) {
        const auto& s = app->head();
        const auto span = model::itemSpan(s, *s.items.find(kItem));
        const auto& take = *s.takes.find(kTake);
        const double end = s.timeMap->beatAt(span.endSec), moved = beat - span.startBeat;
        auto args = json::Value::object({{"take", "tk_1"}});
        if (take.source->kind == Kind::Midi)
            args["start_offset"] = take.startOffset + moved * take.playrate;
        else
            args["rebase_seconds"] = s.timeMap->secondsAt(beat) - span.startSec;
        const auto steps = json::Value::object(
            {{"steps",
              json::Value(json::Array{
                  json::Value::object({{"command", "item.set"},
                                       {"args", json::Value::object({{"item", "it_1"},
                                                                     {"position", beat},
                                                                     {"length", end - beat}})}}),
                  json::Value::object({{"command", "take.set"}, {"args", args}})})}});
        run("batch", json::writeCompact(steps));
    }
    std::vector<float> heard(double endSeconds = 5) {
        return requireValue(
                   app->renderSession(app->head(), {.endSeconds = endSeconds, .threads = 1}))
            .audio.channels[0];
    }
    // The most the two differ between these beats of the song.
    double apart(const std::vector<float>& a, const std::vector<float>& b, double from,
                 double to) const {
        const auto& map = *app->head().timeMap;
        const auto lo = static_cast<std::size_t>(std::llround(map.secondsAt(from) * kRate));
        const auto hi = static_cast<std::size_t>(std::llround(map.secondsAt(to) * kRate));
        REQUIRE(hi <= std::min(a.size(), b.size()));
        double most = 0;
        for (std::size_t i = lo; i < hi; ++i)
            most = std::max(most, std::fabs(double(a[i]) - double(b[i])));
        return most;
    }
};

void atBeats(const std::vector<double>& now, const std::vector<double>& wanted) {
    REQUIRE(now.size() == wanted.size());
    for (std::size_t i = 0; i < now.size(); ++i) {
        CAPTURE(i);
        CHECK(now[i] == doctest::Approx(wanted[i]).epsilon(1e-9));
    }
}
}  // namespace

TEST_CASE_FIXTURE(Drawn,
                  "a take's automation stays on its sound when its item's start is trimmed") {
    run("item.move", R"({"item":"it_1","position":1})");
    double end = 5;
    SUBCASE("at its own speed") {}
    SUBCASE("faster, as a tape is") {
        run("take.set", R"({"take":"tk_1","playrate":1.25,"preserve_pitch":false})");
        end = 1 + 4 / 1.25;
    }
    SUBCASE("with stretch markers") {
        run("take.stretch.add", R"({"take":"tk_1","source_pos":0.7,"item_pos":0.5})");
        run("take.stretch.add", R"({"take":"tk_1","source_pos":1.1,"item_pos":1.2})");
    }
    SUBCASE("looped") {
        run("item.set", R"({"item":"it_1","loop":true,"length":7})");
        end = 8;
    }
    SUBCASE("where the tempo changes") {
        run("tempo.set", R"({"points":[{"beat":0,"bpm":90},{"beat":2.5,"bpm":150,"ramp":true},
                                       {"beat":4,"bpm":120}]})");
        end = app->head().timeMap->beatAt(
            model::itemSpan(app->head(), *app->head().items.find(kItem)).endSec);
    }
    draw();
    const auto before = heard();
    const auto drawn = beats();
    REQUIRE(apart(before, std::vector<float>(before.size()), 1.1, end - .1) > .1);

    trimStart(2.25);
    atBeats(beats(), {drawn[0] - 1.25, drawn[1] - 1.25, drawn[2] - 1.25, drawn[3] - 1.25});
    CHECK(apart(before, heard(), 2.26, end - .01) < 2e-3);
    // The part that was cut comes back with what was drawn on it.
    trimStart(1);
    atBeats(beats(), drawn);
    CHECK(apart(before, heard(), 1.01, end - .01) < 2e-3);
    CHECK(model::checkInvariants(app->head()));
}

TEST_CASE_FIXTURE(Drawn, "a take's automation goes with its sound when that is slipped") {
    draw();
    SUBCASE("at its own speed") {
        run("take.set", R"({"take":"tk_1","start_offset":0.25})");  // half a beat
        atBeats(beats(), {0, 1, 1.5, 3});
        run("take.set", R"({"take":"tk_1","start_offset":-0.5})");
        atBeats(beats(), {1.5, 2.5, 3, 4.5});
    }
    SUBCASE("faster, as a tape is") {
        run("take.set", R"({"take":"tk_1","playrate":2,"preserve_pitch":false})");
        atBeats(beats(), {.25, .75, 1, 1.75});
        run("take.set", R"({"take":"tk_1","start_offset":0.5})");
        atBeats(beats(), {-.25, .25, .5, 1.25});
    }
    SUBCASE("with stretch markers") {
        // The second quarter second lasts half a second. A slip goes by the source.
        run("take.stretch.add", R"({"take":"tk_1","source_pos":0.25,"item_pos":0.25})");
        run("take.stretch.add", R"({"take":"tk_1","source_pos":0.5,"item_pos":0.75})");
        const auto map = app->head().takes.find(kTake)->stretchMarkers;
        const auto sound = beats();
        run("take.set", R"({"take":"tk_1","start_offset":-0.1})");
        const auto after = beats();
        const model::Take now = *app->head().takes.find(kTake);
        model::Take then = now;
        then.stretchMarkers = map;
        then.startOffset = 0;
        for (std::size_t i = 0; i < sound.size(); ++i)
            CHECK(model::audioSourceAt(then, sound[i] / 2) ==
                  doctest::Approx(model::audioSourceAt(now, after[i] / 2)));
    }
}

TEST_CASE_FIXTURE(Drawn, "a take's automation is stretched with its sound") {
    draw();
    SUBCASE("by the speed of the take") {
        run("take.set", R"({"take":"tk_1","playrate":0.5})");
        atBeats(beats(), {1, 3, 4, 7});
    }
    SUBCASE("by the pitch of a tape") {
        run("take.set", R"({"take":"tk_1","preserve_pitch":false,"pitch":12})");
        atBeats(beats(), {.25, .75, 1, 1.75});
    }
    SUBCASE("but not by the pitch of a take that keeps its length") {
        run("take.set", R"({"take":"tk_1","pitch":12})");
        atBeats(beats(), {.5, 1.5, 2, 3.5});
    }
    SUBCASE("by a stretch marker") {
        run("take.stretch.add", R"({"take":"tk_1","item_pos":1})");
        atBeats(beats(), {.5, 1.5, 2, 3.5});
        // Beat 2 goes to 2.5: twice .5 s of the source, over 1.25 s and .75 s.
        run("take.stretch.move", R"({"take":"tk_1","index":1,"item_pos":1.25})");
        atBeats(beats(), {.625, 1.875, 2.5, 3.625});
        run("take.stretch.remove", R"({"take":"tk_1","index":1})");
        atBeats(beats(), {.5, 1.5, 2, 3.5});
    }
    SUBCASE("by quantizing it") {
        run("take.hits.set", R"({"take":"tk_1","positions":[0.9]})");
        run("audio.quantize", R"({"items":["it_1"],"grid":2})");  // to beat 2, a second in
        const auto now = beats();
        CHECK(now[0] == doctest::Approx(.5 / .9));
        CHECK(now[1] == doctest::Approx(1.5 / .9));
    }
}

TEST_CASE_FIXTURE(Drawn, "a MIDI take's automation stays on its notes") {
    run("item.remove", R"({"item":"it_1"})");
    run("item.add", R"({"track":"tr_1","bar":2,"notation":"voice a; 1: C4:q D4:q E4:q F4:q"})");
    const auto item = app->head().items.begin()->id;
    const Id take = *app->head().items.find(item)->activeTake;
    run("fx.add", R"({"take":")" + take.str() + R"(","plugin":"com.suppleaudio.test.sine"})");
    run("env.add",
        R"({"take":")" + take.str() +
            R"(","param":"volume","points":[{"beat":1,"value":0},{"beat":3,"value":-9}]})");
    const auto lane = app->head().envelopes.begin()->id;
    const auto at = [&] {
        std::vector<double> out;
        for (const auto& p : app->head().envelopes.find(lane)->points) out.push_back(p.pos);
        return out;
    };
    run("item.set", R"({"item":")" + item.str() + R"(","position":6,"length":2})");
    run("take.set", R"({"take":")" + take.str() + R"(","start_offset":2})");
    atBeats(at(), {-1, 1});
    run("take.set", R"({"take":")" + take.str() + R"(","playrate":2})");
    atBeats(at(), {-.5, .5});
    run("take.set", R"({"take":")" + take.str() + R"(","start_offset":0})");
    atBeats(at(), {.5, 1.5});
}

TEST_CASE_FIXTURE(Drawn, "a clip's take has its automation on its sound too") {
    draw();
    run("scene.add", "{}");
    run("clip.add", R"({"track":"tr_1","scene":"sc_1","item":"it_1"})");
    const auto& s = app->head();
    REQUIRE(s.clips.size() == 1);
    const Id take = *s.clips.begin()->value->activeTake;
    const auto lane = std::ranges::find_if(
        s.envelopes, [&](const auto& e) { return e.value->target.object == take; });
    REQUIRE(lane != s.envelopes.end());
    const Id id = lane->id;
    const auto before = s.envelopes.find(id)->points;  // seconds
    run("take.set", R"({"take":")" + take.str() + R"(","start_offset":0.25})");
    const auto& after = app->head().envelopes.find(id)->points;
    REQUIRE(after.size() == before.size());
    for (std::size_t i = 0; i < before.size(); ++i)
        CHECK(after[i].pos == doctest::Approx(before[i].pos - .25));
}

TEST_CASE_FIXTURE(Drawn, "a take's automation plays the same where its item is split") {
    bool changes = false;
    SUBCASE("in one tempo") {}
    SUBCASE("where it changes") { changes = true; }
    if (changes)
        run("tempo.set", R"({"points":[{"beat":0,"bpm":60,"ramp":true},{"beat":4,"bpm":150}]})");
    for (const char* shape : {"linear", "slow", "fast_start", "fast_end", "square"}) {
        CAPTURE(shape);
        draw(shape);
        const auto whole = heard(3);
        run("item.split", R"({"item":"it_1","at":0.8})");
        const auto right = std::prev(app->head().items.end())->id;
        run("item.split", R"({"item":")" + right.str() + R"(","at":1.7})");
        CHECK(apart(whole, heard(3), 0, 4) < 1e-4);
        for (int i = 0; i < 3; ++i) run("history.undo");
    }
}

TEST_CASE_FIXTURE(Drawn, "a piece that is drawn out again plays what was drawn there") {
    draw();
    const auto whole = heard();
    run("item.split", R"({"item":"it_1","at":1.75})");
    run("batch", R"({"steps":[
        {"command":"item.set","args":{"item":"it_2","position":0.25,"length":3.75}},
        {"command":"take.set","args":{"take":"tk_2","rebase_seconds":-0.75}},
        {"command":"item.remove","args":{"item":"it_1"}}]})");
    CHECK(apart(whole, heard(), .26, 3.99) < 1e-4);
}

TEST_CASE_FIXTURE(Drawn, "points before a take's start can be written, on nothing else") {
    draw();
    run("env.points.set",
        R"({"env":"en_1","points":[{"beat":-1,"value":-6},{"beat":2,"value":0}]})");
    atBeats(beats(), {-1, 2});
    run("env.add", R"({"track":"tr_1","param":"volume"})");
    const auto refused =
        requireError(call("env.points.set", R"({"env":"en_2","points":[{"beat":-1,"value":-6}]})"));
    CHECK(refused.code == "env.position");
    // A file keeps them.
    run("project.save", R"({"path":"early.json"})");
    run("project.open", R"({"path":"early.json"})");
    atBeats(beats(), {-1, 2});
}

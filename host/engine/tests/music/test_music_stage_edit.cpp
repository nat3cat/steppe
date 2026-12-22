// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/base/sha256.h>
#include "music/music_fixture.h"

namespace {
using namespace supple;
using namespace music_fixture;

const std::string kPipe = R"lua(local air=knob("Air",.05,0,1)
local tone=lowpass(sine(pitch)+air*noise(),1000,1.25)*adsr(.01,0,.8,.02)
local pipe=instrument("Pipe",tone,{words={hush={Air=-.05},rasp={Air=.2}}})
)lua";
const std::string kScore = kPipe + R"lua(local shed=instrument("Shadow",tone*.2)
play(pipe,phrase([[1: C4:q(hush) G4:q(rasp) r:h]]))
play(shed,0,48,1))lua";

struct Studio : Rig {
    Value ask(std::string cmd, Value args) {
        return requireValue(bus->execute({std::move(cmd), std::move(args), origin}));
    }
    Value stage(Value args, std::string_view op) {
        args["detail"] = true;
        auto path = ask("music.trace", args);
        for (auto s : path["stages"].asArray())
            if (s["op"].asString() == op) return s;
        FAIL("no stage " << op);
        return {};
    }
    Value preview(Value args) {
        args["preview"] = false;
        args["include_audio"] = false;
        return ask("music.preview", std::move(args));
    }
};
Value swapTo(Value stage, const char* operation) {
    return Value::object({{"stage", stage["id"]}, {"op", operation}});
}
constexpr auto kItem = R"({"item":"it_1"})";
TEST_CASE("music stage edit: preview the exact filter on a saved strike, write and undo") {
    Studio r;
    r.ask("music.write", Value::object({{"track", "tr_1"},
                                        {"length", 4},
                                        {"source", kScore},
                                        {"controls", Value::object({{"Air", .18}})},
                                        {"seed", 328}}));
    const auto before = r.app->head().version;
    auto saved = r.run("music.get", kItem);
    auto strike = Value::object({{"item", "it_1"}, {"event", 2}});
    auto filter = r.stage(strike, "lowpass");
    CHECK(filter["alternatives"] == json::Array{"bandpass", "highpass"});
    CHECK_FALSE(r.stage(strike, "noise").find("alternatives"));
    auto original = r.preview(strike);
    auto trial = strike;
    trial["swap"] = swapTo(filter, "bandpass");
    trial["job"] = true;
    auto done = r.ask("job.wait", r.preview(trial));
    REQUIRE(done["status"] == "done");
    auto heard = done["result"];
    REQUIRE(heard.find("stage_edit"));
    CHECK(heard["path"] != original["path"]);
    CHECK(heard["solo"] == original["solo"]);
    CHECK(heard["controls"] == original["controls"]);
    auto edit = heard["stage_edit"];
    CHECK(edit["instruments"] == json::Array{"Pipe", "Shadow"});
    CHECK(edit["events"] == 3);
    auto patch = edit["patch"];
    REQUIRE(patch.size() == 1);
    CHECK(patch.at(0) ==
          Value::object({{"line", 2}, {"column", 12}, {"old", "lowpass"}, {"new", "bandpass"}}));
    auto change =
        Value::object({{"item", "it_1"}, {"expect_hash", saved["recipe_hash"]}, {"patch", patch}});
    auto full = r.preview(change);
    CHECK(r.run("music.get", kItem) == saved);
    CHECK(r.app->head().version == before);
    r.ask("music.write", change);
    CHECK(r.app->head().version == before + 1);
    auto fresh = r.run("music.get", kItem);
    CHECK(requireValue(sha256File(full["path"].asString())) == fresh["recipe"]["output_hash"]);
    CHECK(fresh["recipe"]["controls"] == saved["recipe"]["controls"]);
    CHECK(r.preview(strike)["path"] == heard["path"]);
    trial["job"] = false;
    auto stale = requireError(r.bus->execute({"music.preview", trial, origin}));
    CHECK(stale.code == "music.trace.stale");
    CHECK(stale.path == "/args/swap/stage");
    r.run("history.undo");
    CHECK(r.run("music.get", kItem) == saved);
    CHECK(r.preview(strike)["path"] == original["path"]);
}

TEST_CASE("music stage edit: a keyboard or event keeps the sound of a trial word") {
    Studio r;
    const auto before = r.app->head().version;
    auto key = Value::object(
        {{"source", kPipe}, {"key", 53}, {"word", "rasp"}, {"hold", .31}, {"velocity", .52}});
    auto event = Value::object({{"source", kScore}, {"length", 4}, {"event", 1}, {"word", "rasp"}});
    for (auto strike : {key, event}) {
        const bool fromKey = strike.find("key") != nullptr;
        const auto sine = r.stage(strike, "sine");
        auto args = strike;
        args["swap"] = swapTo(sine, "triangle");
        auto trial = r.preview(args);
        REQUIRE(trial.find("stage_edit"));
        CHECK_FALSE(trial.find("word_edit"));
        CHECK(trial["stage_edit"]["events"] == (fromKey ? 0 : 3));
        strike["patch"] = trial["stage_edit"]["patch"];
        auto after = r.preview(strike);
        CHECK(after["path"] == trial["path"]);
        if (fromKey) {
            CHECK(trial["hold"] == .31);
            CHECK(trial["velocity"] == .52);
            CHECK(trial["word"] == "rasp");
            CHECK(trial["turn"] == after["turn"]);
        } else {
            CHECK(trial["solo"] == after["solo"]);
            REQUIRE(after.find("word_edit"));
        }
        strike.asObject().erase("word");
        CHECK(r.preview(strike)["path"] != trial["path"]);
    }
    CHECK(r.app->head().version == before);
}

TEST_CASE("music stage edit: listen with the transport stopped and supersede a pending job") {
    engine::DummyBackend backend(
        {.mode = engine::DummyBackend::Mode::Manual, .captureFrames = 4096});
    Studio r;
    REQUIRE(r.app->startEngine(backend, {.sampleRate = 44100, .blockSize = 256},
                               {.anticipative = false}));
    auto args = Value::object({{"source", kPipe}, {"key", 62}});
    args["swap"] = swapTo(r.stage(args, "sine"), "saw");
    args["play"] = true;
    const auto before = r.app->head().version;
    auto playing = r.ask("music.preview", args);
    CHECK(playing.find("stage_edit"));
    CHECK_FALSE(playing.find("path"));
    backend.run(4);
    CHECK(r.app->audition().status().playing);
    args["job"] = true;
    auto job = r.ask("music.preview", args);
    r.run("audition.stop");
    auto done = r.ask("job.wait", job);
    CHECK(done["status"] == "failed");
    CHECK(done["error"]["code"] == "music.superseded");
    CHECK_FALSE(r.app->audition().status().playing);
    CHECK(r.app->head().version == before);
    r.app->stopEngine();
}

TEST_CASE("music stage edit: reject unrelated sounds, multiple comparisons and writes") {
    Studio r;
    const auto before = r.app->head().version;
    auto strike = Value::object({{"source", kScore}, {"event", 1}, {"length", 4}});
    auto filter = r.stage(strike, "lowpass");
    auto trial = strike;
    trial["swap"] = swapTo(filter, "highpass");
    auto refuses = [&](Value args, std::string_view code, std::string_view path) {
        auto e = requireError(r.bus->execute({"music.preview", args, origin}));
        CHECK(e.code == code);
        CHECK(e.path == path);
        CHECK_FALSE(e.hint.empty());
    };
    for (auto other : {"tap", "without", "mix"}) {
        auto pair = trial;
        pair[other] = std::string_view(other) == "mix" ? Value(true) : filter["id"];
        refuses(pair, "music.trace", "/args/swap");
    }
    auto wrong = trial;
    wrong["swap"]["op"] = "saw";
    refuses(wrong, "music.stage", "/args/swap/op");
    wrong.asObject().erase("event");
    refuses(wrong, "music.trace", "/args/swap");
    auto repeated = Value::object(
        {{"source", "for i=1,3 do emit(sine(220),i,.2) end"}, {"length", 4}, {"event", 1}});
    repeated["swap"] = swapTo(r.stage(repeated, "sine"), "saw");
    refuses(repeated, "music.stage", "/args/swap/stage");
    for (const char* method : {"music.check", "music.write", "music.trace", "music.instrument"})
        (void)requireError(r.bus->execute({method, trial, origin}));
    CHECK(r.app->head().version == before);
}
TEST_CASE(
    "music trace: follow a cutoff to its knobs and follow a shared input in both directions") {
    Studio r;
    auto args = Value::object({{"event", 1}, {"source", R"lua(local edge=knob("Bite",.35,0,1)
local rub=knob("Stroke",.15,-1,1)
local level=knob("Volume",.3,0,1)
local f=300+2000*edge+200*sine(rub)
local body=saw(pitch)
for i=1,80 do body=body*.999 end
local thin=lowpass(body+body,f,.7)
play((thin+body)*level,0,60,.2))lua"}});
    const auto before = r.app->head().version;
    auto ask = [&] { return r.ask("music.trace", args); };
    auto plain = ask();
    CHECK_FALSE(plain["stages"].at(0).find("feeds"));
    args["connections"] = true;
    auto compact = ask();
    CHECK(compact["total"] == plain["total"]);
    auto filter = Value::object();
    for (const auto& s : compact["stages"].asArray()) {
        REQUIRE(s.find("step"));
        REQUIRE(s.find("feeds"));
        CHECK(s.find("feeds")->size() == static_cast<std::size_t>(s.find("uses")->asInt()));
        if (*s.find("op") == "lowpass") filter = s;
    }
    REQUIRE(filter.find("inputs"));
    const auto cutoff = filter["inputs"].at(1);
    const auto& from = *cutoff.find("source");
    CHECK(*from.find("op") == "add");
    CHECK(*from.find("line") == 4);
    CHECK(*from.find("knobs") == Value(json::Array{"Bite", "Stroke"}));
    CHECK(filter["step"].asInt() > 128);
    args["detail"] = true;
    args["limit"] = 1;
    const auto follow = [&](const Value& site) {
        args["first"] = *site.find("step");
        auto page = ask();
        REQUIRE(page["stages"].size() == 1);
        return page["stages"].at(0);
    };
    auto upstream = follow(from);
    CHECK(upstream["id"] == *cutoff.find("id"));
    CHECK(upstream["feeds"].size() == 1);
    const auto& to = upstream["feeds"].at(0);
    REQUIRE(*to.find("input") == "cutoff");
    CHECK(follow(to) == filter);
    auto sum = follow(*filter["inputs"].at(0).find("source"));
    auto common = follow(*sum["inputs"].at(1).find("source"));
    REQUIRE(common["feeds"].size() == 3);
    CHECK(common["uses"] == 3);
    CHECK(*common["feeds"].at(0).find("id") == sum["id"]);
    CHECK(*common["feeds"].at(1).find("id") == sum["id"]);
    CHECK(*common["feeds"].at(0).find("input") == "input");
    CHECK(*common["feeds"].at(1).find("input") == "other");
    CHECK(*common["feeds"].at(2).find("step") == *filter["feeds"].at(0).find("step"));
    CHECK(r.app->head().version == before);
}

TEST_CASE("music trace: separate left and right control of a stereo operation") {
    Studio r;
    auto args = Value::object(
        {{"event", 1}, {"connections", true}, {"source", R"lua(local a=knob("Bright",.6,0,1)
local b=knob("Dull",.3,0,1)
local pair=stereo(a,b)*400+500
play(lowpass(saw(pitch),pair,1),0,60,.2))lua"}});
    auto filter = r.stage(args, "lowpass");
    const auto& cutoff = filter["inputs"].at(1);
    auto left = *cutoff.find("source"), right = *cutoff.find("right_source");
    CHECK(left["step"] == right["step"]);
    CHECK(left["channel"] == "left");
    CHECK(right["channel"] == "right");
    CHECK(left["knobs"] == Value(json::Array{"Bright"}));
    CHECK(right["knobs"] == Value(json::Array{"Dull"}));
    auto add = r.stage(args, "add");
    REQUIRE(add["feeds"].size() == 1);
    CHECK_FALSE(add["feeds"].at(0).find("side"));
    CHECK_FALSE(add["feeds"].at(0).find("channel"));
    auto multiply = r.stage(args, "mul");
    CHECK(*multiply["inputs"].at(0).find("id") != *multiply["inputs"].at(0).find("right_id"));
    auto knob = r.stage(args, "knob");
    CHECK(*knob["feeds"].at(0).find("side") == "left");
    CHECK(*knob["feeds"].at(0).find("step") == multiply["step"]);

    args["source"] = R"lua(local a=knob("Bright",.6,0,1)
local b=knob("Dull",.3,0,1)
local l,r=channels(stereo(a,b)*400+500)
play(lowpass(saw(pitch),r,1)+sine(l),0,60,.2))lua";
    auto split = r.stage(args, "add");
    REQUIRE(split["feeds"].size() == 2);
    CHECK(*split["feeds"].at(0).find("channel") == "right");
    CHECK(*split["feeds"].at(1).find("channel") == "left");
    auto port = r.stage(args, "lowpass")["inputs"].at(1);
    CHECK(*port.find("source") == right);
    CHECK(port.find("value")->asDouble() == 620.);
}

TEST_CASE("music stage edit: draw several harmonics on one strike, save and undo") {
    Studio r;
    const std::string text = R"lua(local h=harmonics(pitch, {
  .25, -0.6, -- leave the phase alone
  {0,.1}, 0})
local v=instrument("Bell", h*adsr(.01,.1,.4,.18))
play(v,0,57,.5) play(v,1,60,1))lua";
    r.ask("music.write", Value::object({{"track", "tr_1"}, {"length", 3}, {"source", text}}));
    auto strike = Value::object({{"item", "it_1"}, {"event", 2}});
    const auto head = r.app->head().version;
    auto original = r.preview(strike);
    auto voice = r.stage(strike, "harmonics");
    REQUIRE(voice.find("harmonics"));
    CHECK(voice["weight_list"].asBool());
    const auto computed = Value::object(
        {{"source", "local t={.1,.2} play(harmonics(pitch,t),0,60,1)"}, {"event", 1}});
    const auto derived = r.stage(computed, "harmonics");
    CHECK(derived.find("harmonics")->size() == 2);
    CHECK_FALSE(derived.find("weight_list")->asBool());
    auto h = voice["harmonics"];
    REQUIRE(h.size() == 4);
    CHECK(h.at(1) == Value::object({{"sine", -.6}, {"cosine", 0.}, {"level", .6}}));
    CHECK(h.at(2) == Value::object({{"sine", 0.}, {"cosine", .1}, {"level", .1}}));
    auto args = strike;
    args["swap"] = swapTo(voice, "harmonics");
    args["swap"]["levels"] =
        requireValue(json::parse(R"([{"harmonic":4,"level":0.1},{"harmonic":2,"level":0.2}])"));
    args["job"] = true;
    auto done = r.ask("job.wait", r.preview(args));
    REQUIRE(done["status"] == "done");
    auto trial = done["result"];
    CHECK(trial["path"] != original["path"]);
    auto edit = trial["stage_edit"];
    CHECK(edit["events"] == 2);
    CHECK(edit["instruments"] == json::Array{"Bell"});
    auto applied = strike;
    applied["patch"] = edit["patch"];
    CHECK(r.preview(applied)["path"] == trial["path"]);
    auto next = r.stage(applied, "harmonics")["harmonics"];
    CHECK(next.at(1) == Value::object({{"sine", -.2}, {"cosine", 0.}, {"level", .2}}));
    CHECK(next.at(2) == h.at(2));
    CHECK(next.at(3) == Value::object({{"sine", .1}, {"cosine", 0.}, {"level", .1}}));
    CHECK(r.app->head().version == head);
    r.ask("music.write", Value::object({{"item", "it_1"}, {"patch", edit["patch"]}}));
    CHECK(r.app->head().version == head + 1);
    CHECK(r.preview(strike)["path"] == trial["path"]);
    CHECK(r.stage(strike, "harmonics")["id"] != voice["id"]);
    r.run("history.undo", "{}");
    CHECK(r.preview(strike)["path"] == original["path"]);
}

TEST_CASE("music stage edit: only a harmonic bank takes levels, with one per chosen number") {
    Studio r;
    auto args = Value::object(
        {{"source", "play(harmonics(pitch,{1,.5})+sine(pitch),0,60,1)"}, {"event", 1}});
    auto stage = r.stage(args, "harmonics");
    auto sine = r.stage(args, "sine");
    CHECK_FALSE(sine.find("harmonics"));
    const auto head = r.app->head().version;
    auto refuses = [&](Value swap, std::string path) {
        auto request = args;
        request["swap"] = swap;
        auto e = requireError(r.bus->execute({"music.preview", request, origin}));
        CHECK(e.path == "/args/swap/" + path);
        CHECK_FALSE(e.hint.empty());
    };
    auto swap = swapTo(stage, "harmonics");
    refuses(swap, "levels");
    swap["levels"] =
        requireValue(json::parse(R"([{"harmonic":1,"level":0.7},{"harmonic":1,"level":0}])"));
    refuses(swap, "levels/1/harmonic");
    swap["levels"] = requireValue(json::parse(R"([{"harmonic":3,"level":0.7}])"));
    refuses(swap, "levels/0/harmonic");
    swap["stage"] = sine["id"];
    refuses(swap, "op");
    swap["op"] = "square";
    refuses(swap, "levels");
    CHECK(r.app->head().version == head);
}
}  // namespace

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/base/sha256.h>
#include "music_fixture.h"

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
    CHECK(r.app->auditionStatus().playing);
    args["job"] = true;
    auto job = r.ask("music.preview", args);
    r.run("audition.stop");
    auto done = r.ask("job.wait", job);
    CHECK(done["status"] == "failed");
    CHECK(done["error"]["code"] == "music.superseded");
    CHECK_FALSE(r.app->auditionStatus().playing);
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
}  // namespace

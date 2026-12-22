// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A word is a playing instruction. The roll keeps ordinary, independent
// knob turns, no guess about how the composer spelled the sound.
#include <supple/test/result.h>
#include <algorithm>
#include <map>
#include "app_rig.h"

namespace {
using namespace app_test;
using json::Value;
using Amounts = std::map<std::string, double>;

const fs::path kPlayer = fs::path(STOCK_CLAP_DIR) / "Script Player.clap";
constexpr auto kVoice = R"lua(
local sing = knob("Sing",.5,0,1)
local form = knob("Vowel",.35,0,1)
local seam = knob("Seam",.6,0,3)
local air = knob("Air",.2,0,.5)
local stem = sine(pitch)*sing + sine(pitch*2)*form + seam*sine(200)*decay(.03)
local v = instrument("Carriage",(stem + air*sine(1337))*adsr(.001,0,1,.1),
 {gain=.2, words={
  da={Sing=-.2,Vowel=-.1,Seam=.25}, oo={Sing=.12,Vowel=-.15}, ah={Sing=.28,Vowel=.35},
  air={}, plain={}, top={Sing=8}, clear={Seam=0}, ["élan"]={Vowel=.5}}})
)lua";
constexpr auto kSong = R"lua(
play(v,0,69,.5,{word="da",turn={Air=.1}})
play(v,.5,69,.5,{word="oo",turn={Air=.1}})
play(v,1,69,.5,{word="ah",turn={Air=.1}})
)lua";

struct Roll : AppRig {
    Value made;
    explicit Roll(const std::string& line = kSong) : AppRig(true) {
        made = run("music.instrument", Value::object({{"source", std::string(kVoice) + line},
                                                      {"target", "track"},
                                                      {"length", 2},
                                                      {"copy_notes", true}}));
    }

    Value target() { return Value::object({{"item", made["item"]}}); }
    Value notes() { return run("midi.notes", target())["notes"]; }
    Amounts offsets(std::size_t i) {
        const auto list = notes();
        Amounts out;
        if (const auto* turns = list.at(i).find("turns"))
            for (const auto& turn : turns->asArray())
                out.emplace(turn.find("knob")->find("name")->asString(),
                            turn.find("amount")->asDouble());
        return out;
    }
    Value ops(const std::string& contents) {
        auto args = target();
        args["ops"] = j("[" + contents + "]");
        return args;
    }
    Value edit(const std::string& contents) { return run("midi.edit", ops(contents)); }
    auto audio() {
        return requireValue(app->renderSession(app->head(), {.endSeconds = 1.0})).audio.channels;
    }
    void blocked(std::string op, std::string code) {
        const auto version = app->head().version;
        const auto original = notes();
        const auto failure = refusal("midi.edit", ops(op));
        CAPTURE(failure.message);
        CHECK(failure.code == code);
        CHECK(failure.path.starts_with("/args/ops"));
        CHECK_FALSE(failure.hint.empty());
        CHECK(app->head().version == version);
        CHECK(notes() == original);
    }
};

TEST_CASE("midi words: move every vowel in a phrase by name and restore the original in one undo") {
    if (!fs::exists(kPlayer)) return;
    Value played;
    std::vector<std::vector<float>> changed;
    {
        Roll f;
        const auto first = f.notes();
        const auto v = f.app->head().version;
        auto list = f.run("midi.words", f.target());
        CHECK(list["instrument"] == "Carriage");
        CHECK(list["fx"] == f.made["fx"]);
        CHECK(list["knobs"].size() == 3);
        CHECK(list["words"].size() == 8);
        CHECK(list["words"]["top"].at(0).find("amount")->asDouble() == 1);
        CHECK(list["words"]["plain"] == Value::array());
        CHECK(list["words"]["clear"].at(0).find("amount")->asDouble() == 0);
        CHECK(f.app->head().version == v);
        const auto sound = f.audio();
        const auto changes = f.edit(R"(
        {"op":"word","notes":[0],"word":"oo"},
        {"op":"word","notes":[1],"word":"ah"},
        {"op":"word","notes":[2],"word":"da"}
        )");
        CHECK(changes == j(R"({"notes":[0,1,2]})"));
        CHECK(f.offsets(0) == Amounts{{"Air", .1}, {"Sing", .12}, {"Vowel", -.15}});
        CHECK(f.offsets(1) == Amounts{{"Air", .1}, {"Sing", .28}, {"Vowel", .35}});
        CHECK(f.offsets(2) == Amounts{{"Air", .1}, {"Sing", -.2}, {"Vowel", -.1}, {"Seam", .25}});
        played = f.notes();
        changed = f.audio();
        CHECK(sound != changed);
        f.run("history.undo");
        CHECK(f.notes() == first);
        CHECK(f.audio() == sound);
        f.run("history.redo");
        CHECK(f.notes() == played);
        CHECK(f.audio() == changed);
        f.run("project.save", R"({"path":"words.json","history":true})");
        f.run("project.open", R"({"path":"words.json"})");
        CHECK(f.notes() == played);
        CHECK(f.audio() == changed);
        f.run("history.undo");
        CHECK(f.audio() == sound);
    }
    // The same change written on the notes gives the same performance.
    Roll rewrite(R"lua(
play(v,0,69,.5,{word="oo",turn={Air=.1}})
play(v,.5,69,.5,{word="ah",turn={Air=.1}})
play(v,1,69,.5,{word="da",turn={Air=.1}})
)lua");
    CHECK(rewrite.notes() == played);
    CHECK(rewrite.audio() == changed);
}

TEST_CASE("midi words: a player's extra wheel strike can be kept or returned to its base") {
    if (!fs::exists(kPlayer)) return;
    Roll f;
    const auto settings = f.run("midi.words", f.target());
    f.edit(R"({"op":"word","notes":[0],"word":"oo","keep_others":true})");
    CHECK(f.offsets(0) == Amounts{{"Air", .1}, {"Sing", .12}, {"Vowel", -.15}, {"Seam", .25}});
    f.edit(R"({"op":"word","notes":[0],"word":"clear","keep_others":true})");
    CHECK(f.offsets(0) == Amounts{{"Air", .1}, {"Sing", .12}, {"Vowel", -.15}});
    f.edit(R"({"op":"word","notes":[0,2],"word":"plain"})");
    CHECK(f.offsets(0) == Amounts{{"Air", .1}});
    CHECK(f.offsets(2) == Amounts{{"Air", .1}});
    f.edit(R"({"op":"word","word":"élan","notes":[1,2]})");
    CHECK(f.offsets(1) == Amounts{{"Air", .1}, {"Vowel", .5}});
    f.edit(R"({"op":"word","word":"top","notes":[0,1,2]})");
    CHECK(f.offsets(0) == Amounts{{"Air", .1}, {"Sing", 1}});
    CHECK(f.run("midi.words", f.target()) == settings);
    const auto heard = f.notes();
    f.run("fx.param.set",
          Value::object({{"fx", f.made["fx"]}, {"values", Value::object({{"sing", .8}})}}));
    CHECK(f.notes() == heard);
    CHECK(f.run("midi.words", f.target()) == settings);
}

TEST_CASE("midi words: two unisons with different words cannot silently become a single strike") {
    if (!fs::exists(kPlayer)) return;
    Roll f(R"lua(
play(v,0,69,1,{word="oo"})
play(v,0,69,1,{word="ah"})
)lua");
    REQUIRE(f.notes().size() == 2);
    f.blocked(R"({"op":"word","notes":[0],"word":"ah"})", "midi.word_merge");
    f.blocked(R"({"op":"word","notes":[0,1],"word":"plain"})", "midi.word_merge");
    CHECK(f.edit(R"({"op":"word","notes":[0],"word":"top"})") == j(R"({"notes":[1]})"));
    CHECK(f.offsets(1) == Amounts{{"Sing", 1}});
    // A later op in the same batch still addresses the original note.
    f.edit(
        R"({"op":"word","notes":[0,1],"word":"ah"},{"op":"velocity","notes":[1],"velocity":44})");
    CHECK(f.notes().size() == 2);
    CHECK(f.notes().at(0).find("velocity")->asInt() == 44);
}

TEST_CASE("midi words: a bad syllable or an unrelated player refuses the whole phrase") {
    if (!fs::exists(kPlayer)) return;
    Roll f;
    f.blocked(R"({"op":"word","notes":[0],"word":"top"},{"op":"word","notes":[2],"word":"Ah"})",
              "midi.word");
    f.blocked(R"({"op":"word","notes":[0]})", "midi.word");
    f.blocked(R"({"op":"word","notes":[0],"word":"oo","fx":"fx_42"})", "midi.word");
    f.blocked(R"({"op":"word","word":"da"})", "midi.no_notes");
    f.blocked(R"({"op":"word","notes":[99],"word":"oo"})", "midi.note_index");
    f.blocked(R"({"op":"word","notes":[0],"word":"oo","settings":[]})", "midi.word");
    f.blocked(R"({"op":"turn","notes":[0],"word":"oo","clear":true})", "midi.word");
    f.blocked(R"({"op":"word","notes":[0],"word":"oo","clear":true})", "midi.turn");
    f.blocked(R"({"op":"remove","notes":[0],"settings":[]})", "midi.turn");
    f.blocked(R"({"op":"set_turns","notes":[0]})", "midi.turn");
    f.blocked(R"({"op":"set_turns","notes":[0],"settings":[
        {"knob":{"key":"sing","name":"Sing","min":0,"max":1},"amount":0.2},
        {"knob":{"key":"sing","name":"Sing","min":0,"max":1},"amount":0.3}]})",
              "midi.turn");
    f.blocked(R"({"op":"set_turns","notes":[0],"settings":[
        {"knob":{"key":"seam","name":"Earlier","min":0,"max":3},"amount":1}]})",
              "midi.turn");
}

TEST_CASE("midi words: one simultaneous set replaces eight turns and refuses a ninth") {
    AppRig f;
    setupFixture(*f.app, f.d, "song_with_item");
    const auto plain = f.run("midi.words", R"({"item":"it_1"})");
    CHECK(plain == j(R"({"knobs":[],"words":{}})"));
    const auto call = [&](const Value& settings) {
        auto op = j(R"({"op":"set_turns","notes":[0]})");
        op["settings"] = settings;
        auto args = j(R"({"item":"it_1","ops":[]})");
        args["ops"].push_back(op);
        return args;
    };
    const auto setting = [](int n, double amount) {
        const auto id = "key" + std::to_string(n);
        return Value::object(
            {{"knob", Value::object({{"name", id}, {"key", id}, {"min", 0}, {"max", 1}})},
             {"amount", amount}});
    };
    auto first = Value::array(), second = Value::array();
    for (int i = 0; i < 8; ++i) {
        first.push_back(setting(i, .125));
        second.push_back(setting(i + 8, -.25));
    }
    f.run("midi.edit", call(first));
    const auto before = f.app->head().version;
    CHECK(f.refusal("midi.edit", call(second)).code == "midi.turn");
    CHECK(f.app->head().version == before);
    for (int i = 0; i < 8; ++i) second.push_back(setting(i, 0));
    f.run("midi.edit", call(second));
    auto notes = f.run("midi.notes", R"({"item":"it_1"})")["notes"];
    REQUIRE(notes.at(0).find("turns")->size() == 8);
    for (const auto& turn : notes.at(0).find("turns")->asArray())
        CHECK(turn.find("amount")->asDouble() == -.25);
    CHECK_FALSE(notes.at(1).find("turns"));
    f.run("history.undo");
    notes = f.run("midi.notes", R"({"item":"it_1"})")["notes"];
    CHECK(*notes.at(0).find("turns") == first);
}
}  // namespace

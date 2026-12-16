// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/music/trace.h>

#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <algorithm>

using namespace supple;
namespace {

struct Stage {
    time::TimeMap map;
    music::Context context{map, {}, 48000, 0, 4, 1, {}};

    music::Program score(std::string_view source) const {
        return requireValue(music::compile(source, context));
    }
};

const std::string voice = R"lua(
local bend=knob('Bend',0,-3,3)
local body=knob('Body',.5,.25,1)
local v=instrument('One',stereo(sine(pitch*2^(bend/12)),noise())*body*adsr(.002,0,1,.09))
)lua";

TEST_CASE("music turns: overlapping unisons hear their own settings through release") {
    Stage s;
    const auto p = s.score(voice + R"lua(
local a={Body=.25,Bend=-2}
play(v,0,60,.5,{turn=a})
a.Bend=2
a.Body=-.25
play(v,0,60,.3,{turn=a})
play(v,.35,60,.5)
)lua");
    const auto ref = s.score(R"lua(
local function sound(bend,body)
    return stereo(sine(pitch*2^(bend/12)),noise()) * body * adsr(.002,0,1,.09)
end
play(sound(-2,.75),0,60,.5)
play(sound(2,.25),0,60,.3)
play(sound(0,.5),.35,60,.5)
)lua");
    CHECK(requireValue(music::render(p)).channels == requireValue(music::render(ref)).channels);
    for (size_t i = 0; i < 3; ++i)
        CHECK(requireValue(music::renderEvent(p, i)).channels ==
              requireValue(music::renderEvent(ref, i)).channels);
    REQUIRE(p.score().events.size() == 3);
    const auto& first = p.score().events.front();
    REQUIRE(first.turns.size() == 2);
    CHECK(first.turns[0].control == 0);
    CHECK(first.turns[0].amount == -2);
    CHECK(first.turns[1].control == 1);
    CHECK(first.turns[1].value == .75);
    CHECK(p.score().events.back().turns.empty());
    CHECK(p.score().costs.size() == 1);
    CHECK(p.score().controls.front().value == 0);
}

TEST_CASE("music turns: a performer can still turn the knob and see its limits") {
    Stage s;
    s.context.controls = {{"Bend", 2.5}, {"Body", .75}};
    auto p = s.score(voice + "play(v,0,69,1,{turn={Bend=1,Body=-.5}})");
    const auto& e = p.score().events.front();
    REQUIRE(e.turn(0));
    CHECK(e.turn(0)->base == 2.5);
    CHECK(e.turn(0)->amount == 1);
    CHECK(e.turn(0)->value == 3);
    CHECK(e.turn(0)->clamped);
    REQUIRE(e.turn(1));
    CHECK(e.turn(1)->value == .25);
    CHECK_FALSE(e.turn(1)->clamped);
    const auto path = requireValue(music::trace(p, std::size_t{0}, 20, .012));
    const auto bend = std::find_if(path.stages.begin(), path.stages.end(),
                                   [](const auto& stage) { return stage.label == "Bend"; });
    REQUIRE(bend != path.stages.end());
    REQUIRE(bend->turn);
    CHECK(bend->turn->amount == 1);
    CHECK(bend->value == 3);
    CHECK_FALSE(bend->listen);
    auto plain = s.score(voice + "play(v,0,69,1)");
    auto changed = s.score(voice + "play(v,0,69,1,{turn={Body=-12,Bend=.5}})");
    CHECK(requireValue(music::render(changed)).channels == requireValue(music::render(p)).channels);
    CHECK(p.score().work == plain.score().work);
    CHECK(requireValue(music::instrument(p)).source ==
          requireValue(music::instrument(plain)).source);
    CHECK(requireValue(music::voiceSource(p)) == requireValue(music::voiceSource(plain)));
    const music::KeyPress key{62, "One", .75, .2};
    CHECK(requireValue(music::renderKey(p, key)).channels ==
          requireValue(music::renderKey(plain, key)).channels);
    auto struck = requireValue(music::trace(p, key, 5));
    CHECK(struck.event.turns.empty());
    for (const auto& stage : struck.stages) CHECK_FALSE(stage.turn);
}

TEST_CASE("music turns: play accepts a whole phrase, a note table and an unpitched hit") {
    Stage s;
    auto p = s.score(voice + R"lua(
local q=phrase("1: C4:q E4:q r:h")
play(v,q,{turn={Bend=2}})
play(v,q[1],{at=2,turn={Bend=-3}})
emit(v,3,.5,{turn={Bend=-4}})
)lua");
    const auto& notes = p.score().events;
    REQUIRE(notes.size() == 4);
    for (const auto& e : notes) REQUIRE(e.turn(0));
    CHECK(notes[0].turn(0)->value == 2);
    CHECK(notes[1].turn(0)->value == 2);
    CHECK(notes[2].turn(0)->value == -3);
    CHECK_FALSE(notes[2].turn(0)->clamped);
    CHECK(notes[3].turn(0)->value == -3);
    CHECK(notes[3].turn(0)->clamped);
}

TEST_CASE("music turns: names belong to knobs actually heard in this voice") {
    Stage s;
    std::string names = "local x=control('Rate',.4,0,1) local y=knob('Colour',1,0,2)\n";
    for (const auto* turn : {"1", "{2}", "{Deep=1}", "{Rate=.2}", "{Colour=1}", "{Bend=v}",
                             "{Body='0.3'}", "{Body=true}", "{Body=1/0}", "{Body=0/0}"}) {
        CAPTURE(turn);
        const auto error = requireError(
            music::compile(voice + names + "play(v,0,60,1,{turn=" + turn + "})", s.context));
        CHECK(error.code == "music.turn");
        CHECK(error.path == "/source");
        CHECK_FALSE(error.hint.empty());
        REQUIRE(error.loc);
        CHECK(error.loc->line == 6);
    }
    CHECK(requireError(music::compile("note(0,60,1,{turn={Bend=1}})", s.context)).code ==
          "music.arguments");
    CHECK(requireError(music::compile("note(phrase('1: C4:w'),{turn={Bend=1}})", s.context)).code ==
          "music.arguments");
}

TEST_CASE("music turns: bad tables report the same fault in any traversal order") {
    Stage s;
    auto fault = [&](const std::string& expression) {
        const auto err = requireError(
            music::compile(voice + "play(v,0,60,1,{turn=" + expression + "})", s.context));
        CHECK(err.code == "music.turn");
        return err.message;
    };
    for (const char* table :
         {"{['']=1}", "{['a\\0b']=1}", "{['\\255']=1}",
          "{['12345678901234567890123456789012345678901234567890123456789012345']=1}"})
        CHECK(fault(table).find("valid knob name") != std::string::npos);
    for (int i = 0; i < 15; ++i) {
        CHECK(fault("{Foo=1,Bar=2,Baz='x'}").find("valid knob name") != std::string::npos);
        CHECK(fault("{Foo=1,Bar=2,Baz=3}").find("'Bar'") != std::string::npos);
    }
}

TEST_CASE("music turns: do not report a decimal endpoint as a lost gesture") {
    Stage s;
    auto p = s.score(R"lua(
local a=knob('A',.1,0,.3)
local b=knob('B',-.1,-.3,0)
emit(a+b,0,1,{turn={A=.2,B=-.2}})
emit(a+b,1,1,{turn={A=.20000001,B=-.20000001}})
)lua");
    REQUIRE(p.score().events.size() == 2);
    for (const auto& event : p.score().events) {
        REQUIRE(event.turns.size() == 2);
        CHECK(event.turns[0].value == .3);
        CHECK(event.turns[1].value == -.3);
        CHECK(event.turns[0].clamped == (event.beat != 0));
        CHECK(event.turns[1].clamped == (event.beat != 0));
    }
}

TEST_CASE("music turns: bounded tables and the last knob of a program") {
    Stage s;
    const auto code = [](int n) {
        return "local v=sine(pitch) local changes={}\n"
               "for i=1,64 do local name='k'..i v=v*knob(name,1,0,2)\n"
               "if 64-i < " +
               std::to_string(n) +
               " then changes[name]=-.25 end end\n"
               "play(v,0,60,1,{turn=changes})";
    };
    const auto p = s.score(code(8));
    CHECK(p.score().events[0].turns.size() == 8);
    CHECK(p.score().events[0].turn(63)->value == .75);
    CHECK(requireError(music::compile(code(9), s.context)).code == "music.turn");
    // The table's dead slots must count just as in a phrase or options table.
    CHECK(requireError(music::compile(voice + R"lua(
local holes={Bend=.5}
for i=1,100000 do holes[i]=1 end
for i=1,100000 do holes[i]=nil end
for i=1,1000 do play(v,0,65,.01,{turn=holes}) end
)lua",
                                      s.context))
              .code == "music.limit");
}

}  // namespace

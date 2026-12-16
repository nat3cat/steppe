// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/music/music.h>
#include <supple/notation/lanes.h>
#include <supple/notation/notation.h>

#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <algorithm>

using namespace supple;

namespace {
using Kind = midi::ControlKind;
using Points = std::vector<midi::Control>;
struct Keyboard {
    time::TimeMap tempo;
    music::Context c{tempo, {}, 48000, 0, 4, 1, {}};
    music::Program run(std::string_view source) const {
        return requireValue(music::compile(source, c));
    }
    Error refuse(std::string_view source) const { return requireError(music::compile(source, c)); }
};

TEST_CASE("music controllers: every alias and ramp agrees with piano-roll notation") {
    Keyboard k;
    for (const auto& [name, cc] : notation::ccNames()) {
        CAPTURE(name);
        const auto lane = requireValue(
            notation::compile("notation 1\nppq 960\n1: C4:w\nlane cc " + name +
                              " ch 2\n1.1 7\n1.2 114 lin\n1.3 78 slow\n1.4 9 fast\n1.4+120t 22\n"));
        const auto p =
            k.run("note(0,60,4) cc('" + name +
                  "', {{0,7},{1,114,'lin'},{2,78,'slow'},{3,9,'fast'},{3.125,22}}, {channel=2})");
        const auto& seq = *p.score().midi;
        REQUIRE(seq.controls.size() > 30);
        CHECK(seq.controls.front().number == cc);
        CHECK(seq.controls == lane.sequence.controls);
        CHECK(p.score().midiLanes.size() == 1);
    }
}

TEST_CASE(
    "music controllers: the pedal catches a release, a restrike damps, channels are independent") {
    Keyboard k;
    auto p = k.run(R"(
note(1,60,.25)
note(0,60,.5)
note(0,62,.5,96,2)
note(.5,67,.25)
pedal(.25, 2)
)");
    const auto& score = p.score();
    REQUIRE(score.events.size() == 4);
    CHECK(score.events[0].ring == 1.25);
    CHECK(score.events[1].ring == 1);
    CHECK(score.events[2].ring == 0);
    CHECK(score.events[3].ring == 1.75);
    CHECK(score.midi->notes[0].length == 480);
    auto longer = k.run("note(1,60,1.25) note(0,60,1) note(0,62,.5,96,2) note(.5,67,1.75)");
    CHECK(longer.score().work == score.work);
    CHECK(requireValue(music::render(p)).channels == requireValue(music::render(longer)).channels);
    auto late = k.run("note(0,65,.5) pedal(.5,2)");
    CHECK(late.score().events.front().ring == 0);
    CHECK(k.run("note(0,65,.5) cc(64,0,63)").score().events[0].ring == 0);
    CHECK(k.run("note(0,65,.5) cc(64,0,64)").score().events[0].ring == 4);
}

TEST_CASE("music controllers: adjacent pedal spans lift before re-pressing even out of order") {
    Keyboard k;
    const auto result = k.run(R"(
pedal(2,2,{depth=71})
pedal(0,2)
cc("sustain", .5, 40, {channel=2})
note(0,60,.5) note(2,64,.5)
)");
    const auto& s = result.score();
    CHECK(s.midi->controls == Points{{0, Kind::CC, 0, 64, 127},
                                     {480, Kind::CC, 1, 64, 40},
                                     {1920, Kind::CC, 0, 64, 0},
                                     {1920, Kind::CC, 0, 64, 71},
                                     {3839, Kind::CC, 0, 64, 0}});
    CHECK(s.events[0].ring == 2);
    CHECK(s.events[1].ring == doctest::Approx(1919. / 960));
}

TEST_CASE(
    "music controllers: pedal spans preserve press order, open ends and independent channels") {
    Keyboard k;
    CHECK(k.refuse("part_pedals()").code == "music.part");
    auto p = k.run(R"(
cc('sustain', {{.25,76},{.5,101},{2,34},{2,64},{2,0},{3,68}})
cc(64, {{.5,127},{1,0}}, {channel=2})
note(0,60,.5) note(1,62,.25,96,2)
)");
    k.c.part = &*p.score().midi;
    k.run(R"(
local s=part_pedals()
assert(#s==3)
assert(s[1].beat==.25 and s[1].duration==1.75 and s[1].depth==76 and s[1].channel==1 and s[1].lifted)
assert(s[2].beat==.5 and s[2].duration==.5 and s[2].channel==2 and s[2].lifted)
assert(s[3].beat==3 and s[3].duration==1 and not s[3].lifted)
s[1].beat=42
assert(part_pedals()[1].beat==.25)
assert(part()[1].ring==2 and part()[2].ring==.25)
note(part())
)");
    CHECK(k.refuse("for i=1,257 do part_pedals() end").code == "music.limit");
}

TEST_CASE("music controllers: copy every controller kind, shift a phrase and rechannel one event") {
    Keyboard k;
    auto p = k.run(R"(
note(0,60,1)
cc(64,1,32,{at=-.75})
midi_control({{kind='bend',beat=0,value=-8192}, {kind='bend',beat=0,value=8191},
 {kind='pressure',beat=1,value=45}, {kind='poly',beat=1,number=63,value=99,channel=16}})
midi_control({kind='program',beat=1.5,value=4})
)");
    k.c.part = &*p.score().midi;
    CHECK(k.run("note(part()) midi_control(part_controls())").score().midi == p.score().midi);
    auto moved = k.run(R"(
note(0,60,1)
local c=part_controls()
midi_control(c,{channel=3,at=.25})
midi_control(c[1],{at=1,channel=4})
)");
    auto expected = p.score().midi->controls;
    for (auto& v : expected) {
        v.tick += 240;
        v.channel = 2;
    }
    expected.insert(expected.begin() + 3, {960, Kind::PitchBend, 3, 0, -8192});
    CHECK(moved.score().midi->controls == expected);
}

TEST_CASE("music controllers: logically coupled messages return to the code together") {
    Keyboard k;
    const auto p = k.run(R"(
note(0,60,1)
cc(0,0,3) cc(32,0,6) midi_control({beat=.1,kind='program',value=37})
cc(6,.2,1) cc(38,.2,2) cc(101,.3,10) cc(97,.5,1)
cc(43,1,1) cc(11,1,110)
cc(43,1,4,{channel=2})
)");
    const auto& base = *p.score().midi;
    auto played = base;
    std::erase_if(played.controls, [](const auto& msg) {
        return msg.number == 32 || msg.number == 38 || msg.number == 11;
    });
    k.c.edits.emplace(base, played);
    const auto next = "note(0,60,1) cc(0,0,7) cc(6,0,17) cc(11,0,96) cc(43,0,80,{channel=2})";
    auto kept = k.run(next);
    REQUIRE(kept.score().midiLanes.size() == 4);
    CHECK(std::count_if(kept.score().midiLanes.begin(), kept.score().midiLanes.end(),
                        [](const auto& lane) { return lane.byHand; }) == 3);
    CHECK(kept.score().midi->controls.size() == played.controls.size());
    k.c.edits->codeLanes = {"ch1:program", "ch1:cc11", "ch1:parameters"};
    auto reset = k.run(next);
    CHECK(reset.score().midi == reset.score().edits->generated);
    k.c.edits->codeLanes.push_back("ch1:cc11");
    CHECK(k.refuse(next).path == "/code_lanes");
}

TEST_CASE("music controllers: a controller cannot silently lengthen a played period") {
    Keyboard k;
    auto base = *k.run("note(0,60,1)").score().midi, played = base;
    played.length = 1920;
    k.c.edits.emplace(base, played, true);
    CHECK(k.refuse("note(0,60,1) cc(11,2,89)").code == "music.edits.conflict");
    CHECK(k.run("note(0,60,1) cc(11,1.99,89)").score().midi->length == 1920);
}

TEST_CASE("music controllers: refuse mistakes and mixed outputs in either order") {
    Keyboard k;
    for (const char* bad : {"cc(11,1,0)", "pedal(0,2)", "cc(11,0,1) emit(saw(44),0,1)",
                            "play(sine(pitch),0,60,1) pedal(0,2)", "cc(11,1,0) report('a',1)"}) {
        INFO(bad);
        CHECK(k.refuse(bad).code == "music.output");
    }
    for (const char* bad : {"pedal(1,0)",
                            "pedal(0,1,{depth=63})",
                            "pedal(0,1,{channel=17})",
                            "pedal(3,2)",
                            "pedal(3.999, .001)",
                            "pedal(1,1) pedal(.5,1)",
                            "pedal(.5,1) pedal(1,1)",
                            "pedal(0,1) cc(64,3,127)",
                            "cc('sustain',2,30) pedal(0,1)",
                            "pedal(0,1,{when=1})",
                            "cc(11,4,30)",
                            "cc(11,0,0,{at=-.1})",
                            "cc(11,0,128)",
                            "cc('oops',0,90)",
                            "cc(11,{{2,40},{1,50}})",
                            "cc(11,{{0,2,'half'}})",
                            "cc(11,{{0,1},[3]={1,2}})",
                            "cc(11,{x=1})",
                            "cc(11,{{[2]=0,[3]=2}})",
                            "cc(11,{{1,2,'lin',3}})",
                            "cc(11,1)",
                            "cc(11,{{0,1}},nil,{})",
                            "cc(11,1,2,{chaNnel=3})",
                            "midi_control({kind='sysex',beat=0,value=0})",
                            "midi_control({{kind='bend',beat=0,value=8192}})",
                            "midi_control({kind='program',beat=0,number=1,value=3})",
                            "midi_control({kind='poly',beat=0,value=0})",
                            "midi_control({[2]={kind='cc',beat=1,number=11,value=3}})",
                            "midi_control({kind='cc',number=11,beat=0,value=2,lane=7})"}) {
        INFO(bad);
        auto e = k.refuse(std::string("note(0,60,1)\n") + bad);
        REQUIRE(e.loc);
        CHECK(e.loc->line == 2);
    }
}

TEST_CASE("music controllers: protect parameter selection against reordering within one tick") {
    Keyboard k;
    for (const char* bad :
         {"cc(101,0,0) cc(100,0,0) cc(6,0,12)", "cc(99,1,4) cc(97,1,1)", "cc(121,2,0) cc(11,2,80)",
          "cc(121,0,0) pedal(0,2)", "cc(100,0,0) cc(99,0,4)"}) {
        INFO(bad);
        const auto e = k.refuse(std::string("note(0,60,1) ") + bad);
        CHECK(e.code == "music.timing");
        CHECK(e.hint.find("1/960") != std::string::npos);
    }
    auto p = k.run(R"(
note(0,60,1)
cc(101,0,0) cc(100,0,0)
cc(6,0,80,{channel=2})
cc(6,1/960,12) cc(38,1/960,1)
cc(101,1/960,127) cc(100,1/960,127)
)");
    k.c.part = &*p.score().midi;
    CHECK(k.run("note(part()) midi_control(part_controls())").score().midi == p.score().midi);
    CHECK(k.refuse("note(0,60,1) cc(7,beats,1)").hint.find("1/960") != std::string::npos);
}

TEST_CASE("music controllers: event count and ramp work are bounded before coalescing") {
    Keyboard k;
    CHECK(k.run("note(0,60,1) for i=1,4096 do cc(11,1,5) end").score().midi->controls.size() == 1);
    CHECK(k.refuse("note(0,60,1) for i=1,4097 do cc(11,1,5) end").code == "music.limit");
    CHECK(k.refuse("note(0,60,1) for i=1,4095 do cc(11,1,5) end pedal(0,1)").code == "music.limit");
    k.c.length = 4096;
    CHECK(k.refuse("note(0,60,1) for i=1,5 do cc(11,{{0,5},{4095,6,'lin'}}) end").code ==
          "music.limit");
    CHECK(k.refuse("note(0,60,1) for i=1,100 do cc(11,{{0,0},{4,127,'lin'}}) end").code ==
          "music.limit");
}
}  // namespace

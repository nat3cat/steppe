// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/music/music.h>

#include <doctest/doctest.h>
#include <supple/notation/notation.h>
#include <supple/test/result.h>

using namespace supple;

namespace {
struct Song {
    time::TimeMap tempo;
    music::Context context{tempo, {}, 48000, 0, 4, 1, {}};
    music::Program run(std::string_view source) {
        return requireValue(music::compile(source, context));
    }
};

TEST_CASE("music: play a whole bar or one entry with the dynamics of the written notes") {
    Song song;
    const auto p = song.run(R"(
local v = instrument("Sparrow",sine(pitch)*velocity)
play(v,phrase("1: G4:q:127 A4:e:49 C5:e:80 r:h"),{gain=.3,pan=-.5,send=.2})
)");
    const auto& e = p.score().events;
    REQUIRE(e.size() == 3);
    CHECK(e[0].line == 3);
    CHECK(e[0].pitch == 67);
    CHECK(e[0].instrument == "Sparrow");
    CHECK(e[0].gain == .3);
    CHECK(e[1].gain == doctest::Approx(.3 * 49 / 127));
    CHECK(e[1].velocity == doctest::Approx(49. / 127.));
    CHECK(e[2].duration == .5);
    CHECK(e[2].send == .2);
    CHECK(e[2].pan == -.5);
    const auto ref = song.run(R"(
local v = instrument("Sparrow",sine(pitch)*velocity)
for _,n in ipairs(phrase("1: G4:q:127 A4:e:49 C5:e:80 r:h")) do
    play(v,n.beat,n.key,n.duration,.3*(n.velocity/127),-.5,n.velocity/127,.2)
end
)");
    CHECK(requireValue(music::render(p)).channels == requireValue(music::render(ref)).channels);
}

TEST_CASE("music: shared notation, same MIDI, marks at the written bars after copies and ties") {
    Song s;
    s.context.length = 16;
    auto text = R"(voice bass ch 2
1: C2:h~ C2:q G2:q
2: C2:w
3-4 = 1-2
voice high ch 5
1: mf [Eb4 G4]:h. f A4:q
2: {Fm7}:w
3-4 = 1-2
voice kit ch 10 grid s
1: kick x... ..x. ..x. ....
2-4 = 1
)";
    const auto reference = requireValue(notation::compile(text));
    auto p = s.run(std::string("local p=phrase([=[\n") + text +
                   "]=])\nassert(p[1].voice=='bass')\nnote(p)");
    const auto& score = p.score();
    REQUIRE(score.midi);
    CHECK(score.midi->notes == reference.sequence.notes);
    CHECK(score.midi->length == reference.sequence.length);
    REQUIRE(score.events.size() == score.midi->notes.size());
    for (std::size_t i = 0; i < score.events.size(); ++i) {
        const auto& n = score.midi->notes[i];
        const auto& e = score.events[i];
        const bool second = (n.start / (960 * 4)) % 2 != 0;
        CHECK(e.line == (n.channel == 9 ? 11 : (n.channel == 1 ? 3 : 7) + int(second)));
    }
    CHECK(score.events.front().duration == 3);
}

TEST_CASE("music: a pickup resolves into a 3/4 bar at the new tempo") {
    Song s;
    s.context.length = 7;
    s.context.position = .25;
    s.tempo = requireValue(
        time::TimeMap::create({{0, 96, time::TempoShape::Ramp}, {6, 157}}, {{1, 4, 4}, {2, 3, 4}}));
    const auto p = s.run(R"(play(sine(pitch),phrase([[
pickup e
0: G4:e
1: A4:h G4:q
]], 2)))");
    const auto& events = p.score().events;
    REQUIRE(events.size() == 3);
    CHECK(events[0].line == 3);
    CHECK(events[0].beat == 3.5);
    CHECK(events[0].start == time::samplesAt(s.tempo.secondsAt(3.75), 48000) -
                                 time::samplesAt(s.tempo.secondsAt(.25), 48000));
    CHECK(events[1].beat == 4);
    CHECK(events[1].line == 4);
    CHECK(events[2].beat == 6);
    CHECK(events[2].end == p.score().frames);
    CHECK(requireError(music::compile("note(phrase('pickup q; 0: G4:q; 1: C4:w'))", s.context))
              .code == "music.timing");
}

TEST_CASE("music: edit a phrase in place or play a single note again") {
    Song s;
    const auto p = s.run(R"(
local riff=phrase("1: E4:q A4:e:96 r:*")
for i,n in ipairs(riff) do
    n.duration = n.duration*.75
    n.velocity = n.velocity/2 + .75
    if i==2 then n.beat=1.25 end
end
note(riff)
note(riff[2],{at=1,transpose=-12,channel=4})
note({beat=3,duration=.5,key="E5"})
)");
    const auto& score = p.score();
    REQUIRE(score.midi);
    const auto& notes = score.midi->notes;
    REQUIRE(notes.size() == 4);
    CHECK(notes[0].length == 720);
    CHECK(notes[1].start == 1200);
    CHECK(notes[1].velocity == 49);
    CHECK(notes[2].start == 2160);
    CHECK(notes[2].pitch == 57);
    CHECK(notes[2].channel == 3);
    CHECK(score.events[2].line == 2);
    CHECK(notes[3].pitch == 76);
    CHECK(notes[3].velocity == 96);
    const auto detuned = s.run(R"(
local bell=sine(pitch+offset)
play(bell,phrase("1: A4:q r:*")[1],{transpose=.25,offset=.14})
)");
    CHECK(detuned.score().events.front().cents == 25);
    CHECK(detuned.score().events.front().offset == .14);
    CHECK(detuned.score().events.front().line == 3);
}

TEST_CASE("music: diagnostics point inside a literal, or back to a generated phrase's call") {
    Song s;
    auto bad = [&](std::string_view src, int line, int column) {
        const auto error = requireError(music::compile(src, s.context));
        INFO(error.toString());
        CHECK(error.code == "music.phrase");
        CHECK(error.path == "/source");
        CHECK_FALSE(error.hint.empty());
        REQUIRE(error.loc);
        CHECK(error.loc->line == line);
        CHECK(error.loc->column == column);
        REQUIRE_FALSE(error.details.empty());
        CHECK(error.details.front().code == "notation.bad_pitch");
    };
    bad("local n=phrase([[\n1: C4:w\n2: Z4:w\n]])\nnote(n)", 3, 4);
    bad("note(phrase('1: Z4:w'))", 1, 17);
    bad("local key='Z4'\nlocal n=phrase('1: '..key..':w')\nnote(n)", 2, 1);
    bad("local a='1: Z4:w'\nlocal n=phrase('1: Z4:w')", 2, 1);
    const auto longScore =
        requireError(music::compile("note(phrase([[\n1: C4:w\n2: E4:w\n]]))", s.context));
    CHECK(longScore.code == "music.timing");
    REQUIRE(longScore.loc);
    CHECK(longScore.loc->line == 3);
    const auto wrongKey =
        requireError(music::compile("play(by_key({C2=1}),phrase([[\n1: D2:w\n]]))", s.context));
    CHECK(wrongKey.code == "music.key");
    REQUIRE(wrongKey.loc);
    CHECK(wrongKey.loc->line == 2);
}

TEST_CASE("music: phrase limits apply across calls and to ordinary Lua note lists") {
    Song s;
    const auto bad = [&](std::string_view source, std::string_view code) {
        INFO(source);
        auto error = requireError(music::compile(source, s.context));
        INFO(error.toString());
        CHECK(error.code == code);
        CHECK(error.loc.has_value());
    };
    bad("phrase('1: C4:w; 2-100000 = 1')", "music.limit");
    bad("for i=1,257 do phrase('1: C4:w') end", "music.limit");
    bad("for i=1,5 do phrase('1: [C3 E3 G3 C4]:w; 2-1000 = 1') end", "music.limit");
    bad("note(phrase('tempo 100; 1: C4:w'))", "music.phrase");
    bad("note(phrase('1: E3:w'),{transpose=.4})", "music.key");
    bad("note(phrase('1: E3:w'),{pan=.4})", "music.arguments");
    bad("note({{beat=0,key=42}})", "music.phrase");
    bad("note({[2]={beat=0,key=50,duration=1}})", "music.phrase");
    bad("note({beat=0,duration=1,key=50,dur=1})", "music.arguments");
    bad("note(phrase('1: C3:q r:*')) play(sine(pitch),phrase('1: C3:w'))", "music.output");
    bad("play(1,phrase('1: C3:w'),{offset=.2})", "music.offset");
    bad("note(phrase('1: C3:w'),{at=-.125})", "music.timing");
    int checks = 0;
    const auto stop = requireError(music::compile("note(phrase('1: E5:q r:*; 2-100 = 1'))",
                                                  s.context, [&] { return ++checks == 10; }));
    CHECK(stop.code == "job.cancelled");
}
TEST_CASE("music: a named part can move, change touch and play to a different rhythm") {
    Song s;
    const auto p = s.run(R"(
local pair = phrase([[
voice melody
1: mf G3:h E4:e D4:e C4:q
voice drone
1: G1:w
]])
local a = instrument("Berry",sine(pitch))
local b = instrument("Hollow",triangle(pitch))
play(b,pair,{voice="drone"})
play(a,pair,{voice="melody",at=.5,step=.75,duration=.45,velocity=.5,gain=.3,transpose=12})
assert(pair[3].beat == 2 and pair[3].duration == .5)
)");
    const auto& e = p.score().events;
    REQUIRE(e.size() == 5);
    CHECK(e[0].instrument == "Hollow");
    CHECK(e[1].instrument == "Berry");
    CHECK(e[1].pitch == 67);
    CHECK(e[2].beat == 1.25);
    CHECK(e[3].gain == .15);
    CHECK(e[4].velocity == .5);
    CHECK(e[4].beat == 2.75);
    CHECK(e[4].duration == .45);
    CHECK(e[4].line == 4);
    const auto m = s.run(R"(
local pair=phrase("voice a; 1: [G3 C4]:w; voice b; 1: G2:w")
note(pair,{voice='a',step=1,channel=8,velocity=65})
note(pair,{voice='b',duration=3})
)");
    const auto& n = m.score().midi->notes;
    REQUIRE(n.size() == 3);
    CHECK(n[0].length == 2880);
    CHECK(n[2].start == 960);
    CHECK(n[2].length == 960);
    CHECK(n[2].velocity == 65);
    CHECK(n[2].channel == 7);
    CHECK(requireError(music::compile("note(phrase('voice a; 1: G1:w'),{voice='b'})", s.context))
              .code == "music.phrase");
}

TEST_CASE("music: place the same touch on each triplet by its written beat across bars") {
    Song s;
    s.context.length = 12;
    for (double start : {0., 17.25, 4096.5}) {
        CAPTURE(start);
        s.context.position = start;
        const auto p = s.run(R"(
local tune = phrase([[
1: C4:e3 D4:e3 E4:e3 r:*
2: G4:e3 A4:e3 B4:e3 r:*
3: r:e3 E4:e3 C4:e3 r:*
]])
local touch = {[0]=78, [1/3]=49, [2/3]=95}
for _,n in ipairs(tune) do
    n.velocity = assert(touch[n.beat_in_bar])
end
note(tune)
)");
        const auto& notes = p.score().midi->notes;
        REQUIRE(notes.size() == 8);
        const int expected[] = {78, 49, 95, 78, 49, 95, 49, 95};
        for (std::size_t i = 0; i < notes.size(); ++i) CHECK(notes[i].velocity == expected[i]);
    }
}

TEST_CASE("music: pickup and new meter keep the exact tick address of a triplet") {
    Song s;
    s.context.position = 4.75;
    s.context.length = 11;
    s.tempo = requireValue(
        time::TimeMap::create({{0, 120}}, {{1, 4, 4}, {2, 7, 8}, {3, 3, 4}, {4, 4, 4}}));
    auto p = s.run(R"(
local n=phrase([[
pickup q
0: r:e3 D4:e3 E4:e3
1: r:e3 F4:e3 G4:e3 r:*
2: r:e3 A4:e3 B4:e3 r:*
]],2)
assert(n[1].bar==1 and n[1].beat_in_bar==17/6)
assert(n[2].bar==1 and n[2].beat_in_bar==19/6)
assert(n[3].bar==2 and n[3].beat_in_bar==1/3)
assert(n[4].bar==2 and n[4].beat_in_bar==2/3)
assert(n[5].bar==3 and n[5].beat_in_bar==1/3)
assert(n[6].bar==3 and n[6].beat_in_bar==2/3)
note(n)
)");
    CHECK(p.score().events.size() == 6);
}

TEST_CASE("music: written bar metadata follows the meter and pickups, even from mid-bar") {
    Song s;
    s.context.position = 4.75;
    s.context.length = 11;
    s.tempo = requireValue(
        time::TimeMap::create({{0, 120}}, {{1, 4, 4}, {2, 7, 8}, {3, 3, 4}, {4, 4, 4}}));
    auto p = s.run(R"(
local n=phrase([[
pickup e
0: D4:e
1: F4:h C5:q
2: G4:w
]],2)
assert(n[1].bar==1 and n[1].beat_in_bar==3)
assert(n[2].bar==2 and n[2].beat_in_bar==0)
assert(n[3].bar==2 and n[3].beat_in_bar==2)
assert(n[4].bar==3 and n[4].beat_in_bar==0)
note(n)
)");
    CHECK(p.score().events[3].beat == 6.5);
}

TEST_CASE("music: scheduled note errors name the entry and mark its writing line") {
    Song s;
    const std::string line = "local p=phrase([[\n1: [C4 E4]:h r:h\n]])\n";
    for (const auto* edit : {"velocity=127.1", "channel=1.5", "key='nonsense'", "key=-2",
                             "duration=0", "beat='later'"}) {
        CAPTURE(edit);
        const auto bad =
            requireError(music::compile(line + "p[2]." + edit + "\nnote(p)", s.context));
        CHECK(bad.code == "music.phrase");
        CHECK(bad.message.find("note 2 ") != std::string::npos);
        REQUIRE(bad.loc);
        CHECK(bad.loc->line == 2);
    }
    for (const auto* stmt :
         {"note(p,{duration=.00001})", "play(1,p,{duration=.000001})", "play(1,p,{offset=.2})"}) {
        const auto bad = requireError(music::compile(line + stmt, s.context));
        REQUIRE(bad.loc);
        CHECK(bad.loc->line == 2);
    }
    const auto p = s.run("note({beat=7.399999999999999,key=46,duration=1},{at=-7.4})");
    CHECK(p.score().events.front().beat == 0);
}

TEST_CASE("music: ignore commented literals and map CRLF, CR and generated phrases") {
    Song s;
    const auto p = s.run("-- '1: C4:w'\r\nlocal p=phrase([=[\r\n1: C4:w\r\n]=])\r\nnote(p)");
    CHECK(p.score().events[0].line == 3);
    const auto q = s.run("--[[hi]]\rlocal p=phrase([[\r1: C4:w\r]])\rnote(p)");
    CHECK(q.score().events[0].line == 3);
    const auto bad = requireError(
        music::compile("-- '1: Z4:w'\nlocal pitch='Z4'\nphrase('1: '..pitch..':w')", s.context));
    REQUIRE(bad.loc);
    CHECK(bad.loc->line == 3);
    REQUIRE(bad.details.size() == 1);
    CHECK(bad.details[0].message.find("Phrase line 1, column 4") != std::string::npos);
    const auto many =
        requireError(music::compile("local x='Z4:w'\nphrase('1: '..x..'\\n2: '..x)", s.context));
    REQUIRE(many.details.size() >= 2);
    CHECK(many.details[1].message.find("Phrase line 2, column 4") != std::string::npos);
}

TEST_CASE("music: a cleared table cannot keep a call walking unused slots indefinitely") {
    Song s;
    const auto err = requireError(music::compile(R"(
local x={}
for i=1,200000 do x[i]=i end
for i=1,200000 do x[i]=nil end
for i=1,200000 do note(x) end
note(0,60,1)
)",
                                                 s.context));
    CHECK(err.code == "music.limit");
    CHECK(err.message.find("table slots") != std::string::npos);
    const auto visit = requireError(music::compile(R"(
local a,b={beat=0,key=42,duration=1,voice='a'},{beat=0,key=43,duration=1,voice='b'}
local t={a}
for i=2,1024 do t[i]=b end
for i=1,65 do note(t,{voice='a'}) end
)",
                                                   s.context));
    CHECK(visit.code == "music.limit");
}
TEST_CASE("music: retained table capacity counts in every Lua binding which walks a table") {
    Song s;
    for (const std::string body :
         {"local x={} clear(x) x[1]={beat=0,key=60,duration=1} for i=1,16000 do note(x) end",
          "local x={beat=0,key=60,duration=1} clear(x) for i=1,16000 do note(x) end",
          "local x={pan=.5} clear(x) local v=sine(440) for i=1,16000 do emit(v,0,.01,x) end",
          "local x={} clear(x) x[60]=0 for i=1,32 do by_key(x) end",
          "local x={} clear(x) local t={} for i=1,1000 do t[i]=x end report('r',t)",
          "local x={beat=0,key=60,duration=1} clear(x) local l={} for i=1,16000 do l[i]=x end "
          "l[16001]={beat=0,key=60,duration=1,voice='a'} for i=1,4 do note(l,{voice='a'}) end"}) {
        CAPTURE(body);
        auto e =
            requireError(music::compile("local function clear(x) for i=1,200000 do x[i]=1 end "
                                        "for i=1,200000 do x[i]=nil end end " +
                                            body,
                                        s.context));
        CHECK(e.code == "music.limit");
        CHECK(e.message.find("table slots") != std::string::npos);
    }
    CHECK(s.run("for i=1,256 do note({}) end note(0,60,1)").score().events.size() == 1);
    CHECK(requireError(music::compile("for i=1,257 do note({}) end", s.context)).code ==
          "music.limit");
}
}  // namespace

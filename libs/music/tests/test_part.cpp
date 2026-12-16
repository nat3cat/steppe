// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/music/music.h>

#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <limits>

using namespace supple;

namespace {
struct Player {
    time::TimeMap tempo;
    music::Context c{tempo, {}, 48000, 0, 4, 1, {}};
    midi::Sequence seq;
    Player() {
        seq.length = 3840;
        seq.notes = {{0, 240, 0, 65, 79, 45},
                     {360, 120, 1, 71, 33, 10},
                     {480, 240, 0, 60, 122, 19},
                     {960, 480, 0, 65, 91, 20},
                     {2880, 120, 0, 69, 65, 0}};
        seq.controls = {{120, midi::ControlKind::CC, 0, 64, 65},
                        {1500, midi::ControlKind::CC, 0, 64, 0},
                        {2999, midi::ControlKind::CC, 0, 64, 127}};
        c.part = &seq;
    }
    music::Program run(std::string_view source) const {
        return requireValue(music::compile(source, c));
    }
};

TEST_CASE("music part: find a triplet by the same written beat as a phrase") {
    Player p;
    p.c.position = 244.75;
    p.c.length = 8;
    p.seq.length = 7680;
    p.seq.controls.clear();
    p.seq.notes = {{4160, 320, 0, 68, 88, 0}, {4480, 320, 0, 69, 86, 0}};
    const auto song = p.run(R"(
local n = part()
local written = phrase("2: r:e3 G#4:e3 A4:e3 r:*")
for i, played in ipairs(n) do
    assert(played.bar==2 and played.beat_in_bar==i/3)
    assert(played.beat_in_bar==written[i].beat_in_bar)
end
note(n)
)");
    CHECK(song.score().midi->notes == p.seq.notes);
}

TEST_CASE("music part: repeated notes, channel pedal, pedal at key-up and pedal held to the end") {
    Player p;
    const auto duet = p.run(R"(
local a=part()
assert(part_beats == 4 and #a==5)
assert(a[1].ring==1 and a[1].duration==.25)
assert(a[2].channel==2 and a[2].ring==a[2].duration)
assert(a[3].ring==1.0625 and a[4].ring==.5625 and a[5].ring==1)
assert(a[1].velocity==79 and a[1].release_velocity==45)
for _,n in ipairs(a) do play(sine(pitch),n,{duration=n.ring}) end
)");
    const auto& ev = duet.score().events;
    REQUIRE(ev.size() == 5);
    CHECK(ev[0].duration == 1);
    CHECK(ev[1].duration == .125);
    CHECK(ev[2].duration == 1.0625);
    CHECK(ev[3].duration == .5625);
    CHECK(ev[4].duration == 1);
    CHECK(ev[0].line == 2);
    CHECK(requireValue(music::render(duet)).frames() == 96000);
}

TEST_CASE("music part: pressing the pedal at the key-off is too late to catch a note") {
    Player p;
    p.seq.controls = {{240, midi::ControlKind::CC, 0, 64, 127}};
    p.run("local a=part() assert(a[1].ring==.25) note(a)");
}

TEST_CASE("music part: notes are fresh tables, with release velocities and ordinary list options") {
    Player p;
    auto d = p.run(R"(
local a=part()
a[1].key=11
a[1].release_velocity=99
assert(part()[1].key==65)
note(part())
)");
    const auto& q = *d.score().midi;
    CHECK(q.notes == p.seq.notes);
    CHECK(q.controls.empty());
    auto transposed = p.run("note(part(),{voice='ch2',transpose=2,channel=7})");
    CHECK(transposed.score().midi->notes == std::vector<midi::Note>{{360, 120, 6, 73, 33, 10}});
    for (auto bad : {"-1", "23.4", "128", "'soft'"}) {
        auto err = requireError(music::compile(
            "local n=part()[1]\nn.release_velocity=" + std::string(bad) + "\nnote(n)", p.c));
        CHECK(err.code == "music.phrase");
        REQUIRE(err.loc);
        CHECK(err.loc->line == 1);
    }
}

TEST_CASE("music part: the pedal gives a second player its cue") {
    Player p;
    p.seq.notes = {{0, 240, 0, 60, 84, 0}, {240, 240, 0, 65, 97, 0}, {1920, 240, 0, 67, 108, 0}};
    const auto answer = R"(
local a=part()
local free=0
for i,n in ipairs(a) do
   free=math.max(free,n.beat+n.ring)
   local gap=(a[i+1] and a[i+1].beat or beats)-free
   if gap>=.75 then note(free+.1,n.key+12,.5) end
end)";
    auto wet = p.run(answer);
    REQUIRE(wet.score().events.size() == 1);
    CHECK(wet.score().events[0].pitch == 79);
    p.seq.controls.clear();
    auto dry = p.run(answer);
    REQUIRE(dry.score().events.size() == 2);
    CHECK(dry.score().events[0].pitch == 77);
    CHECK(dry.score().events[0].beat == doctest::Approx(.6));
}

TEST_CASE("music part: the last pedal change on a tick wins, independent of the other controls") {
    Player p;
    p.seq.controls = {{120, midi::ControlKind::CC, 0, 64, 127},
                      {239, midi::ControlKind::CC, 0, 64, 0},
                      {239, midi::ControlKind::CC, 0, 64, 64},
                      {400, midi::ControlKind::CC, 0, 64, 63},
                      {480, midi::ControlKind::ProgramChange, 2, 0, 5},
                      {840, midi::ControlKind::ChannelPressure, 0, 0, 54},
                      {960, midi::ControlKind::PolyPressure, 3, 62, 95},
                      {1440, midi::ControlKind::PitchBend, 4, 0, -404}};
    auto phrase = p.run(R"(
local events=part_controls()
assert(#events==8 and events[3].beat==239/960 and events[3].kind=="cc" and events[3].number==64)
assert(events[5].kind=="program" and events[6].kind=="pressure" and events[7].kind=="poly")
assert(events[7].number==62 and events[8].kind=="bend" and events[8].channel==5 and events[8].value==-404)
events[8].value=0
assert(part_controls()[8].value==-404)
local n=part()[1]
note(n,{duration=n.ring})
)");
    CHECK(phrase.score().midi->notes.front().length == 400);
}

TEST_CASE(
    "music part: use the score's bar numbering, or an explicit fallback when no part is bound") {
    Player p;
    p.tempo = requireValue(time::TimeMap::create({{0, 120}}, {{1, 4, 4}, {2, 3, 4}}));
    p.c.position = 4.5;
    auto q = p.run("local a=part() assert(a[5].bar==2 and a[5].beat_in_bar==0) note(a[5])");
    CHECK(q.score().events.front().beat == 3.);
    p.c.part = nullptr;
    auto trial = p.run(
        "assert(part_beats==0) local a=part(phrase('1: C4:h E4:q')) assert(a[1].ring==2) note(a)");
    CHECK(trial.score().midi->notes.size() == 2);
    for (const char* text : {"part()", "part_controls()"}) {
        auto err = requireError(music::compile(text, p.c));
        CHECK(err.code == "music.part");
        CHECK(err.path == "/part");
    }
}

TEST_CASE("music part: validate the host data and bound repeated extraction") {
    Player p;
    SUBCASE("large unroll") { p.seq.notes.resize(4097); }
    SUBCASE("invalid time") { p.seq.notes[0].length = std::numeric_limits<std::int64_t>::max(); }
    SUBCASE("past end") { p.seq.controls.back().tick = p.seq.length; }
    SUBCASE("invalid controller channel") { p.seq.controls[0].channel = 16; }
    SUBCASE("invalid key") { p.seq.notes[0].pitch = 250; }
    SUBCASE("out of order") { std::swap(p.seq.notes[0], p.seq.notes[1]); }
    SUBCASE("unbounded copying") {
        CHECK(requireError(music::compile("for i=1,257 do part() end note(0,60,1)", p.c)).code ==
              "music.limit");
        return;
    }
    SUBCASE("the bound fits the VM") {
        p.seq.notes.clear();
        p.seq.controls.clear();
        p.c.length = 8;
        p.seq.length = 7680;
        for (int i = 0; i < 4096; ++i) {
            p.seq.notes.push_back({i, 1, 0, 60, 100, 0});
            p.seq.controls.push_back({i, midi::ControlKind::CC, 0, 1, i % 128});
        }
        auto q = p.run("local n=part() local c=part_controls() assert(#c==4096) note(n)");
        CHECK(q.score().midi->notes.size() == 4096);
        return;
    }
    CHECK(requireError(music::compile("note(0,60,1)", p.c)).code == "music.part");
}
}  // namespace

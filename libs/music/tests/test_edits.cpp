// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/music/music.h>

#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <algorithm>
#include <limits>

using namespace supple;

namespace {
struct Duo {
    time::TimeMap tempo;
    music::Context context{tempo, {}, 48000, 0, 4, 1, {}};
    midi::Sequence base, heard;
    explicit Duo(std::string_view source) {
        base = *requireValue(music::compile(source, context)).score().midi;
        heard = base;
        context.edits.emplace(base, heard);
    }
    music::Program carry(std::string_view source) {
        return requireValue(music::compile(source, context));
    }
};

TEST_CASE("music edits: preserve a player's attack and sustain while the score swings") {
    Duo d("note(0,60,.5) note(.5,62,.5) note(1,64,.5)");
    d.heard.notes[1] = {470, 290, 0, 63, 81, 7};
    d.heard.controls = {{344, midi::ControlKind::CC, 0, 64, 127},
                        {1530, midi::ControlKind::CC, 0, 64, 0}};
    d.heard.sysex = {{123, {0xf0, 1, 2, 0xf7}}};
    const auto program = d.carry("note(0,60,.5)\nnote(.6,62,.5)\nnote(1.1,64,.5)");
    const auto& s = program.score();
    REQUIRE(s.edits);
    REQUIRE(s.midi);
    CHECK(s.edits->removed == 1);
    CHECK(s.edits->added == 1);
    CHECK(s.edits->codeNotes == 2);
    CHECK_FALSE(s.edits->unchanged);
    CHECK(s.midi->controls == d.heard.controls);
    CHECK(s.midi->sysex == d.heard.sysex);
    REQUIRE(s.midi->notes.size() == 3);
    CHECK(s.midi->notes[1] == d.heard.notes[1]);
    CHECK(s.midi->notes[2].start == 1056);
    REQUIRE(s.events.size() == 3);
    CHECK(s.events[1].byHand);
    CHECK(s.events[1].line == 0);
    CHECK(s.events[1].start == 11750);
    CHECK(s.events[2].line == 3);
    CHECK(s.events[2].channel == 1);
    CHECK(s.edits->generated.notes[1].pitch == 62);
    d.base = s.edits->generated;
    d.heard = *s.midi;
    const auto next = d.carry("note(0,60,.5) note(.6,62,.5) note(1.1,64,.5)");
    CHECK(next.score().edits->unchanged);
    CHECK(next.score().midi == s.midi);
    CHECK(requireValue(music::render(next)).channels ==
          requireValue(music::render(program)).channels);
}

TEST_CASE("music edits: remove the right repeated note without stealing its neighbour") {
    Duo d("note(0,60,.06) note(.1,60,.06) note(.2,60,.06)");
    d.heard.notes.erase(d.heard.notes.begin() + 1);
    SUBCASE("unique timing change and exact neighbours") {
        const auto p = d.carry("note(0,60,.06) note(.11,60,.06) note(.2,60,.06)");
        CHECK(p.score().midi == d.heard);
        CHECK(p.score().edits->removed == 1);
        CHECK(p.score().edits->added == 0);
    }
    SUBCASE("the code removed it too") {
        const auto p = d.carry("note(0,60,.06) note(.2,60,.06)");
        CHECK(p.score().midi == d.heard);
        CHECK(p.score().edits->generated == d.heard);
    }
    SUBCASE("ambiguous new attacks fail at the new line") {
        auto error = requireError(music::compile(
            "note(0,60,.06)\nnote(.08,60,.06)\nnote(.12,60,.06)\nnote(.2,60,.06)", d.context));
        CHECK(error.code == "music.edits.conflict");
        CHECK(error.path == "/edits");
        REQUIRE(error.loc);
        CHECK((error.loc->line == 2 || error.loc->line == 3));
    }
}

TEST_CASE("music edits: editing one tone in a chord does not change its neighbours") {
    Duo d("note(0,60,1) note(0,64,1) note(0,67,1)");
    d.heard.notes[1].pitch = 63;
    SUBCASE("a new voicing conflicts with the player's change") {
        const auto error =
            requireError(music::compile("note(0,60,1)\nnote(0,65,1)\nnote(0,67,1)", d.context));
        CHECK(error.code == "music.edits.conflict");
        CHECK(error.message.find("64") != std::string::npos);
        CHECK(error.message.find("65") != std::string::npos);
        REQUIRE(error.loc);
        CHECK(error.loc->line == 2);
    }
    SUBCASE("the player's timing and touch win over a new unison") {
        d.heard.notes[1].velocity = 71;
        d.heard.notes[1].start = 7;
        d.heard.canonicalize();
        auto p = d.carry("note(0,60,1) note(0,63,1,115) note(0,67,1)");
        CHECK(*p.score().midi == d.heard);
        CHECK(p.score().edits->absorbed == 1);
        CHECK(p.score().edits->codeNotes == 2);
    }
    SUBCASE("same pitch on another channel is independent") {
        auto p = d.carry("note(0,60,1) note(0,63,1,100,2) note(0,67,1)");
        REQUIRE(p.score().midi->notes.size() == 4);
        CHECK(p.score().midi->notes[1] == d.heard.notes[1]);
        CHECK(p.score().midi->notes[2].channel == 1);
        CHECK(p.score().edits->absorbed == 0);
    }
}

TEST_CASE("music edits: performance additions, flams and the loop period survive") {
    Duo d("note(.25,60,.5) note(2,72,.5)");
    d.heard.notes.insert(d.heard.notes.begin(), midi::Note{215, 32, 0, 60, 40, 0});
    d.heard.notes.push_back({4000, 240, 0, 60, 81, 0});
    d.heard.length = 4250;
    d.heard.controls.push_back({20, midi::ControlKind::ChannelPressure, 0, 0, 100});
    SUBCASE("no edits to the code") {
        auto p = d.carry("note(.25,60,.5) note(2,72,.5)");
        CHECK(*p.score().midi == d.heard);
        CHECK(p.score().edits->added == 2);
        CHECK(p.score().edits->codeNotes == 2);
        CHECK(p.score().edits->unchanged);
        CHECK(p.score().frames == 106250);
    }
    SUBCASE("an unrelated new ending") {
        auto p = d.carry("note(.25,60,.5) note(2,70,.5)");
        d.heard.notes[2].pitch = 70;
        CHECK(*p.score().midi == d.heard);
        CHECK_FALSE(p.score().edits->unchanged);
    }
}

TEST_CASE("music edits: an overlapping new note cannot obscure a held addition") {
    Duo d("note(.25,60,.5)");
    d.heard.notes.push_back({960, 960, 0, 74, 99, 0});
    auto error = requireError(music::compile("note(.25,60,.5)\nnote(1.9,74,1)", d.context));
    CHECK(error.code == "music.edits.conflict");
    REQUIRE(error.loc);
    CHECK(error.loc->line == 2);
    auto p = d.carry("note(.25,60,.5) note(2,74,1)");
    REQUIRE(p.score().midi->notes.size() == 3);
    CHECK(p.score().midi->notes[1] == d.heard.notes[1]);
}

TEST_CASE("music edits: crossing out the entire phrase can be heard as silence") {
    Duo d("note(0,60,1)");
    d.heard.notes.clear();
    auto silent = d.carry("note(0,60,1)");
    CHECK(silent.score().events.empty());
    CHECK(silent.score().midi == d.heard);
    CHECK(silent.score().edits->codeNotes == 0);
    const auto sound = requireValue(music::render(silent));
    REQUIRE(sound.frames() == 96000);
    CHECK(std::all_of(sound.channels[0].begin(), sound.channels[0].end(),
                      [](float x) { return x == 0; }));
}

TEST_CASE(
    "music edits: a changed format, an unbounded input or a non-MIDI score fails explicitly") {
    Duo d("note(0,60,1)");
    std::string source = "note(0,60,1)";
    SUBCASE("changed PPQ") { d.heard.ppq = 480; }
    SUBCASE("huge time") { d.heard.notes[0].length = std::numeric_limits<std::int64_t>::max(); }
    SUBCASE("huge performance") { d.heard.notes.resize(32769); }
    SUBCASE("different period") { d.base.length = 1920; }
    SUBCASE("audio") { source = "emit(sine(200),0,1)"; }
    CHECK(requireError(music::compile(source, d.context)).code == "music.edits");
}

TEST_CASE("music edits: displaced or ambiguous hats never bring back a crossed-out strike") {
    SUBCASE("straight to triplet swing") {
        Duo d("note(0,42,.1) note(.5,42,.1) note(1,42,.1) note(1.5,42,.1)");
        SUBCASE("the player removed the offbeat") {
            d.heard.notes.erase(d.heard.notes.begin() + 1);
        }
        SUBCASE("the player softened the offbeat") { d.heard.notes[1].velocity = 30; }
        auto error = requireError(music::compile(
            "note(0,42,.1)\nnote(2/3,42,.1)\nnote(1,42,.1)\nnote(5/3,42,.1)", d.context));
        CHECK(error.code == "music.edits.conflict");
        REQUIRE(error.loc);
        CHECK(error.loc->line == 2);
    }
    SUBCASE("two candidates either side without overlap") {
        Duo d("note(0,42,.01) note(.1,42,.01) note(.2,42,.01)");
        d.heard.notes.erase(d.heard.notes.begin() + 1);
        CHECK(requireError(
                  music::compile("note(0,42,.01) note(.07,42,.01) note(.12,42,.01) note(.2,42,.01)",
                                 d.context))
                  .code == "music.edits.conflict");
    }
    SUBCASE("the nearest hat could belong to the previous beat") {
        Duo d("note(0,42,.1) note(.25,42,.1) note(.5,42,.1)");
        d.heard.notes.erase(d.heard.notes.begin() + 1);
        CHECK(
            requireError(music::compile("for i=0,2 do note(i/4+1/6,42,.1) end", d.context)).code ==
            "music.edits.conflict");
    }
}

TEST_CASE("music edits: a code note moving into a played note is a conflict") {
    Duo d("note(0,60,.5) note(2,62,.5)");
    std::string source = "note(0,60,.5)\nnote(2,62,.5)";
    SUBCASE("gate length") {
        d.heard.notes.push_back({960, 480, 0, 60, 90, 0});
        source = "note(0,60,2)\nnote(2,62,.5)";
    }
    SUBCASE("early attack") {
        d.heard.notes.push_back({960, 912, 0, 62, 90, 0});
        source = "note(0,60,.5)\nnote(1.9,62,.5)";
    }
    SUBCASE("a deliberate flam is still there after a velocity change") {
        d.heard.notes.push_back({1896, 50, 0, 62, 48, 0});
        d.heard.canonicalize();
        auto out = d.carry("note(0,60,.5) note(2,62,.5,105)");
        CHECK(out.score().midi->notes.size() == 3);
        return;
    }
    d.heard.canonicalize();
    auto conflict = requireError(music::compile(source, d.context));
    CHECK(conflict.code == "music.edits.conflict");
    REQUIRE(conflict.loc);
}

TEST_CASE("music edits: a shorter played period cannot grow to the end of the last code note") {
    Duo d("note(0,60,.5)");
    d.heard.length = 1920;
    auto ok = d.carry("note(0,60,.5) note(1.5,64,.5)");
    CHECK(ok.score().midi->length == 1920);
    auto bad = requireError(music::compile("note(0,60,.5)\nnote(2,64,.5)", d.context));
    CHECK(bad.code == "music.edits.conflict");
    REQUIRE(bad.loc);
    CHECK(bad.loc->line == 2);
}
TEST_CASE("music edits: a rival just outside the matching window can explain a shifted roll") {
    SUBCASE("the deleted strike has two plausible successors") {
        Duo d("for _,i in ipairs{720,960,1440} do note(i/960,42,30/960,90) end");
        d.heard.notes.erase(d.heard.notes.begin());
        CHECK(requireError(
                  music::compile("for _,i in ipairs{600,860,1500} do note(i/960,42,30/960,90) end",
                                 d.context))
                  .code == "music.edits.conflict");
    }
    SUBCASE("a new strike has two plausible predecessors") {
        Duo d("for _,i in ipairs{720,960,1200,1440} do note(i/960,42,30/960,90) end");
        d.heard.notes.erase(d.heard.notes.begin() + 1);
        CHECK(
            requireError(music::compile(
                             "for _,i in ipairs{600,860,1340,1500} do note(i/960,42,30/960,90) end",
                             d.context))
                .code == "music.edits.conflict");
    }
    SUBCASE("an unmatched original at the edge of the sixteenth guards a small shift") {
        Duo d("note(.75,42,.05) note(1,42,.05) note(2,42,.05)");
        d.heard.notes.erase(d.heard.notes.begin() + 1);
        CHECK(requireError(music::compile("note(.99,42,.05) note(2,42,.05)", d.context)).code ==
              "music.edits.conflict");
    }
    SUBCASE("small moves of the whole run remain unambiguous") {
        Duo d("for i=1,8 do note(i*.25,42,.05) end");
        d.heard.notes.erase(d.heard.notes.begin() + 3);
        auto p = d.carry("for i=1,8 do note(i*.25+.02,42,.05) end");
        REQUIRE(p.score().midi->notes.size() == 7);
        CHECK(p.score().midi->notes[3].start == 1219);
    }
}

TEST_CASE("music edits: a deleted downbeat anticipated at the end of a loop is ambiguous") {
    Duo d("note(0,42,.02) note(1,42,.02)");
    d.heard.notes.erase(d.heard.notes.begin());
    const auto* src = "note(1,42,.02) note(3800/960,42,.02)";
    CHECK(d.carry(src).score().midi->notes.size() == 2);
    d.context.edits->loop = true;
    CHECK(requireError(music::compile(src, d.context)).code == "music.edits.conflict");
}
}  // namespace

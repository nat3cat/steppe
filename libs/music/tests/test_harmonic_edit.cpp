// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/music/trace.h>
#include <supple/test/result.h>
#include <limits>

using namespace supple;
namespace {
using Levels = std::initializer_list<music::HarmonicLevel>;

struct Shaping {
    time::TimeMap tempo;
    music::Context c{tempo, {}, 48000, 0, 4, 1, {}};
    music::Strike strike{std::size_t{0}};
    music::Program compile(std::string_view text) const {
        return requireValue(music::compile(text, c));
    }
    music::TraceStage at(const music::Program& program, int which = 0) const {
        const auto trace = requireValue(music::trace(program, strike));
        for (const auto& stage : trace.stages)
            if (!stage.harmonics.empty() && which-- == 0) return stage;
        FAIL("harmonics missing");
        return {};
    }
    music::StageTrial tryIt(std::string_view source, Levels levels, int which = 0) const {
        return requireValue(
            music::tryHarmonics(source, c, strike, at(compile(source), which).id, levels));
    }
    Error refuse(std::string_view source, Levels levels = {{1, .75}}) const {
        auto id = at(compile(source)).id;
        return requireError(music::tryHarmonics(source, c, strike, id, levels));
    }
};
}  // namespace

TEST_CASE("shape harmonics: keep phase, comments and whitespace in a stereo player's literal") {
    using H = music::Harmonic;
    Shaping r;
    r.c.allowInstrumentOnly = true;
    r.strike = music::KeyPress{57, "Wind", .81, .13, "dark"};
    const std::string text =
        "local left=knob('Balance',.46,0,1)\r\n"
        "local tone=harmonics(stereo(pitch, pitch*1.002), {\r\n"
        "   { -0.3, -- cosine\r\n .4; }, 0x1p-3; -1.25e-2,\r\n"
        " 0; {0,0}, .2,})  -- 6\r\n"
        "local v=instrument('Wind',tone*left,{words={dark={Balance=-.2}}})";
    const auto old = r.compile(text);
    const auto before = r.at(old);
    REQUIRE(before.stereo);
    CHECK(before.op == "harmonics");
    REQUIRE(before.harmonics.size() == 6);
    CHECK(before.harmonics[0] == H{-.3, .4});
    CHECK(before.harmonics[1] == H{.125, 0});
    CHECK(before.harmonics[2] == H{-.0125, 0});
    auto trial = r.tryIt(text, {{5, .025}, {1, .25}, {3, .05}, {4, .1}});
    auto h = r.at(trial.program).harmonics;
    CHECK(h[0].sine == doctest::Approx(-.15));
    CHECK(h[0].cosine == doctest::Approx(.2));
    CHECK(h[1] == before.harmonics[1]);
    CHECK(h[2] == H{-.05, 0});
    CHECK(h[3] == H{.1, 0});
    CHECK(h[4] == H{.025, 0});
    CHECK(h[5] == before.harmonics[5]);
    CHECK(r.at(old).harmonics == before.harmonics);
    const auto& edit = trial.edit;
    CHECK(edit.at.line == 3);
    CHECK(edit.at.column == 6);
    CHECK(edit.events == 0);
    CHECK(edit.instruments == std::vector<std::string>{"Wind"});
    CHECK(edit.after.find("-- cosine\r\n") != std::string::npos);
    CHECK(edit.after.find("}, 0x1p-3; -0.05,") != std::string::npos);
    auto applied = text;
    applied.replace(text.find(edit.before), edit.before.size(), edit.after);
    const auto& key = std::get<music::KeyPress>(r.strike);
    auto heard = requireValue(music::renderKey(trial.program, key));
    CHECK(heard.channels != requireValue(music::renderKey(old, key)).channels);
    CHECK(heard.channels == requireValue(music::renderKey(r.compile(applied), key)).channels);
}

TEST_CASE("shape harmonics: split or join shared tables without changing another oscillator") {
    Shaping r;
    const std::string source =
        R"lua(local a=harmonics(pitch,{1,-.25}) local b=harmonics(pitch,{1,-.25})
local c=harmonics(pitch,{.75,-.25}) local d=harmonics(pitch,{.15})
local pad=instrument("Pad",a+b+c+d)
local reed=instrument("Reed",b*.8)
play(pad,0,57,1) play(reed,1,64,1) play(b,2,48,1) play(c,3,60,1))lua";
    for (double value : {.56, .75}) {
        auto t = r.tryIt(source, {{1, value}}, 1);
        CHECK(t.edit.events == 3);
        CHECK(t.edit.instruments == std::vector<std::string>{"Pad", "Reed"});
        CHECK(t.edit.before == "1");
        CHECK(t.edit.after == (value == .56 ? "0.56" : "0.75"));
        CHECK(r.at(t.program, 0).harmonics[0].sine == 1);
        CHECK(r.at(t.program, 1).harmonics[0].sine == value);
        CHECK(r.at(t.program, 2).harmonics[0].sine == .75);
        CHECK(r.at(t.program, 3).harmonics[0].sine == .15);
        const auto original = r.compile(source);
        auto play = [](const auto& p, int i) {
            return requireValue(music::renderEvent(p, i)).channels;
        };
        CHECK(play(original, 3) == play(t.program, 3));
        CHECK(play(original, 0) != play(t.program, 0));
    }
}

TEST_CASE("shape harmonics: lexical proof keeps the note address after several replacements") {
    Shaping r;
    const std::string text =
        R"lua(local h="harmonics(pitch,{1,.2})" local a=harmonics(pitch,{1,.2}) play(a,phrase("1: F3:w")))lua";
    auto t = r.tryIt(text, {{1, .125}, {2, 0}});
    CHECK(t.edit.before == "1,.2");
    CHECK(t.edit.after == "0.125,0");
    auto target = text;
    target.replace(text.rfind("1,.2"), 4, t.edit.after);
    CHECK(t.program.score().events == r.compile(target).score().events);
    CHECK(t.edit.at.column == static_cast<int>(text.rfind("1,.2")) + 1);
}

TEST_CASE("shape harmonics: computed lists and other changes never become local edits") {
    Shaping r;
    for (auto source :
         {"local w={1,.3} play(harmonics(pitch,w),0,57,1)",
          "play(harmonics(pitch,{1,0.5*1}),0,57,1)", "play(harmonics(pitch,{1,{.1,.3+1}}),0,57,1)",
          "play(harmonics(pitch,{ - -- do not erase\n 1,.5}),0,57,1)",
          "local h=harmonics play(h(pitch,{1}),0,57,1)",
          "for i=1,2 do play(harmonics(pitch,{1}),i,57,1) end",
          "local h=harmonics local function harmonics(f,w) master(w[1]) return h(f,w) end "
          "play(harmonics(pitch,{1}),0,57,1)",
          "local h=harmonics local function harmonics(f,w) return h(f,w)+h(440,w) end "
          "play(harmonics(pitch,{1}),0,57,1)",
          "local h=harmonics local function harmonics(f,w) return h(f,{w[1]*.5}) end "
          "play(harmonics(pitch,{1}),0,57,1)"}) {
        CAPTURE(source);
        auto e = r.refuse(source);
        CHECK(e.code == "music.stage");
        CHECK(e.path == "/swap/stage");
        CHECK_FALSE(e.hint.empty());
    }
}

TEST_CASE("shape harmonics: check range, repeated levels, silent entries and cancellation") {
    Shaping r;
    const std::string text = "play(harmonics(pitch,{1,0,-.5}),0,57,1)";
    const Levels invalid[] = {Levels{},
                              Levels{{0, .5}},
                              Levels{{4, 0}},
                              Levels{{3, .5}},
                              Levels{{1, -.125}},
                              Levels{{1, .8}, {1, .8}},
                              Levels{{1, 1e7}},
                              Levels{{1, std::numeric_limits<double>::infinity()}},
                              Levels{{1, std::numeric_limits<double>::quiet_NaN()}}};
    for (auto bad : invalid) {
        auto e = r.refuse(text, bad);
        CHECK(e.code == "music.harmonics");
        CHECK(e.path.starts_with("/swap/levels"));
    }
    auto trial = r.tryIt(text, {{1, 0}, {3, 0}});
    for (auto pair : r.at(trial.program).harmonics) CHECK(pair == music::Harmonic{0, 0});
    const auto id = r.at(r.compile(text)).id;
    const music::HarmonicLevel change[] = {{1, .25}};
    auto interrupted =
        requireError(music::tryHarmonics(text, r.c, r.strike, id, change, [] { return true; }));
    CHECK(interrupted.code == "job.cancelled");
    CHECK(requireError(music::tryHarmonics(text + " ", r.c, r.strike, id, change))
              .code.starts_with("music."));
}

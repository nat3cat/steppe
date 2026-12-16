// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/music/trace.h>
#include <supple/test/result.h>
#include <algorithm>

using namespace supple;
namespace {
struct Stages {
    time::TimeMap tempo;
    music::Context c{tempo, {}, 48000, 0, 4, 1, {}};
    music::Strike strike{std::size_t{0}};
    music::Program compile(std::string_view text) const {
        return requireValue(music::compile(text, c));
    }
    music::TraceStage at(std::string_view text, std::string_view op, int which = 0) const {
        const auto path = requireValue(music::trace(compile(text), strike));
        for (const auto& stage : path.stages)
            if (stage.op == op && which-- == 0) return stage;
        FAIL("stage missing: " << op);
        return {};
    }
    music::StageTrial tryIt(const std::string& text, const music::TraceStage& stage,
                            const std::string& op, const std::string& written) const {
        CAPTURE(text);
        CAPTURE(written);
        REQUIRE(std::find(stage.alternatives.begin(), stage.alternatives.end(), op) !=
                stage.alternatives.end());
        auto trial = requireValue(music::tryStage(text, c, strike, stage.id, op));
        const auto& edit = trial.edit;
        CHECK(edit.before == stage.op);
        CHECK(edit.after == op);
        CHECK(edit.at.line == stage.line);
        const auto compare = compile(written);
        if (auto* press = std::get_if<music::KeyPress>(&strike)) {
            auto a = requireValue(music::renderKey(trial.program, *press));
            auto b = requireValue(music::renderKey(compare, *press));
            CHECK(a.channels == b.channels);
        } else {
            auto index = std::get<std::size_t>(strike);
            auto a = requireValue(music::renderEvent(trial.program, index));
            auto b = requireValue(music::renderEvent(compare, index));
            CHECK(a.channels == b.channels);
        }
        return trial;
    }
};
using Names = std::vector<std::string>;
}  // namespace

TEST_CASE("stage edit: only alternatives with matching inputs are offered") {
    Stages rig;
    auto check = [&](Names names, std::string args) {
        for (const auto& from : names) {
            auto score = [&](const std::string& op) {
                return "emit(" + op + args + ",0,.125,.12)";
            };
            auto src = score(from);
            auto node = rig.at(src, from);
            auto expected = names;
            std::erase(expected, from);
            CHECK(node.alternatives == expected);
            for (const auto& to : expected) {
                const auto m = rig.tryIt(src, node, to, score(to)).edit;
                CHECK(m.events == 1);
                CHECK(m.instruments.empty());
                CHECK(m.at.column == 6);
            }
            for (const auto& bad :
                 {from, std::string("drift"), std::string("sin"), std::string("Sine")}) {
                auto e = requireError(music::tryStage(src, rig.c, rig.strike, node.id, bad));
                CHECK(e.code == "music.stage");
                CHECK(e.path == "/swap/op");
            }
        }
    };
    check({"sine", "triangle", "saw", "square"}, "(pitch)");
    check({"lowpass", "highpass"}, "(noise(),700)");
    check({"lowpass", "bandpass", "highpass"}, "(noise(),700,1)");
    auto src = "emit(bandpass(sine(pitch),600),0,.25)";
    for (const auto& op : {"bandpass", "pitch"}) {
        auto stage = rig.at(src, op);
        CHECK(stage.alternatives.empty());
        (void)requireError(music::tryStage(src, rig.c, rig.strike, stage.id, "highpass"));
    }
}

TEST_CASE("stage edit: find both sides of one stereo call and the oscillator shaping a filter") {
    Stages r;
    std::string src = "emit(lowpass(sine(stereo(pitch, pitch+7)),800+70*triangle(6),2),0,.2)";
    for (const auto& op : {"sine", "lowpass", "triangle"}) {
        auto stage = r.at(src, op);
        CHECK(stage.stereo == (stage.op != "triangle"));
        auto text = src;
        const auto next = stage.op == "lowpass" ? "bandpass" : "square";
        text.replace(text.find(op), stage.op.size(), next);
        CHECK(r.tryIt(src, stage, next, text).edit.events == 1);
    }
}

TEST_CASE("stage edit: same line, repeated calls, comments and changing byte columns") {
    Stages r;
    for (auto nl : {"\n", "\r", "\r\n", "\n\r"}) {
        const auto prefix = std::string("local ignore='sine()'") + nl + "--[[ «sine(pitch)» ]] ";
        const auto line = std::string(
            "local v=instrument('V',sine(pitch)-sine(pitch)+triangle(pitch)) play(v,phrase([[1: "
            "A3:w]]))");
        auto src = prefix + line;
        for (auto i : {0, 1}) {
            auto stage = r.at(src, "sine", i);
            auto at = i ? line.rfind("sine") : line.find("sine");
            auto after = prefix + std::string(line).replace(at, 4, "triangle");
            const auto m = r.tryIt(src, stage, "triangle", after).edit;
            CHECK(m.at.line == 2);
            CHECK(m.at.column == int(at + 1 + std::string_view("--[[ «sine(pitch)» ]] ").size()));
        }
        auto stage = r.at(src, "triangle");
        auto after = prefix + std::string(line).replace(line.find("triangle"), 8, "sine");
        (void)r.tryIt(src, stage, "sine", after);
    }
}

TEST_CASE("stage edit: count every use including unplayed instruments and unnamed voices") {
    Stages r;
    const std::string src = R"lua(local s=sine(pitch)*adsr(.001,0,1,.002)
local reed=instrument("Reed",s)
local twin=instrument("Twin",s*2)
local bass=instrument("Bass",triangle(pitch))
for i=0,1030 do play(reed,i/512,52,1/512) end
play(bass,2.1,45,.5)
emit(s*.12,3,.25)
)lua";
    auto edited = std::string(src).replace(src.find("sine"), 4, "saw");
    auto trial = r.tryIt(src, r.at(src, "sine"), "saw", edited);
    CHECK(trial.edit.instruments == Names{"Reed", "Twin"});
    CHECK(trial.edit.events == 1032);
    auto before = r.compile(src);
    for (auto name : {"Reed", "Twin", "Bass"}) {
        auto old = requireValue(music::instrument(before, name));
        auto fresh = requireValue(music::instrument(trial.program, name));
        CHECK((old.id == fresh.id) == (old.name == "Bass"));
    }
}

TEST_CASE("stage edit: an unscored keyboard keeps its touch and word") {
    Stages r;
    r.c.allowInstrumentOnly = true;
    r.c.controls["Air"] = .23;
    r.strike = music::KeyPress{78, "Flute", .61, .11, "hush"};
    const std::string src = R"lua(local air=knob("Air",.5,0,1)
local v=instrument("Flute",(sine(pitch)+noise()*air)*adsr(.01,0,.5,.01),
      {words={hush={Air=-.1}}}))lua";
    auto trial = r.tryIt(src, r.at(src, "sine"), "triangle",
                         std::string(src).replace(src.find("sine"), 4, "triangle"));
    CHECK(trial.edit.events == 0);
    CHECK(trial.edit.instruments == Names{"Flute"});
    CHECK(trial.program.score().controls.at(0).value == .23);
}

TEST_CASE("stage edit: a source line cannot stand in for proof") {
    Stages r;
    for (std::string text : {"local wave=sine emit(wave(220),0,1)",
                             "local x={sine=sine,saw=saw} emit(x.sine(220),0,1)",
                             "for i=1,2 do emit(sine(i*110),i,.5) end",
                             "local function saw(f) return triangle(f) end emit(sine(220),0,1)",
                             "local function another(f) master(.5) return saw(f) end local "
                             "saw=another emit(sine(220),0,1)",
                             "local function saw(f) error('oops') end emit(sine(220),0,1)",
                             "emit(sine(220)+sine(330)+sine(441)+sine(552)+sine(662),0,1)"}) {
        CAPTURE(text);
        auto id = r.at(text, "sine").id;
        auto e = requireError(music::tryStage(text, r.c, r.strike, id, "saw"));
        CHECK(e.code == "music.stage");
        CHECK(e.path == "/swap/stage");
        CHECK(e.loc.has_value());
        CHECK_FALSE(e.hint.empty());
    }
}

TEST_CASE("stage edit: a temporary word cannot hide a change to the written word") {
    Stages r;
    r.c.tryWord = music::WordTrial{0, "test", false};
    // Both calls happen on the same line. The temporary word would mask
    // the unintended change from 'one' to 'two' on the scheduled note.
    const std::string src = R"lua(local word="one"
local fn=saw
local saw=function(f) word="two" return fn(f) end local wave=sine(pitch)
local v=instrument("V",wave,{words={one={},two={},test={}}})
play(v,0,60,1,{word=word}))lua";
    auto id = r.at(src, "sine").id;
    auto e = requireError(music::tryStage(src, r.c, r.strike, id, "saw"));
    CHECK(e.code == "music.stage");
}

TEST_CASE("stage edit: stale, wrong voice, cancelled and invalid requests") {
    Stages r;
    std::string src = "emit(sine(220),0,.25) emit(sine(330),1,.25)";
    auto id = r.at(src, "sine").id;
    for (const auto& change : {" ", "--old"}) {
        auto e = requireError(music::tryStage(src + change, r.c, r.strike, id, "saw"));
        CHECK(e.code == "music.trace.stale");
        CHECK(e.path == "/swap/stage");
    }
    auto expect = [&](music::Strike strike, std::string_view code) {
        auto e = requireError(music::tryStage(src, r.c, strike, id, "saw"));
        CHECK(e.code == code);
    };
    expect(std::size_t(1), "music.trace.stale");
    expect(std::size_t(4), "music.event");
    auto e = requireError(music::tryStage(src, r.c, r.strike, id, "saw", [] { return true; }));
    CHECK(e.code == "job.cancelled");
}

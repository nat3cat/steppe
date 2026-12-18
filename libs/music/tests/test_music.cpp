// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/music/music.h>

#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <algorithm>
#include <cmath>
#include <numbers>
#include <thread>

#include "../src/observer.h"
#include "../src/plan.h"

using namespace supple;

namespace {
struct Rig {
    time::TimeMap tempo;
    harmony::ContextIndex harmony;
    music::Context context{
        tempo, [this](double b) {return harmony::Place{harmony.keyAt(b),harmony.chordAt(b)}; },
        48000, 0,
        4,     1,
        {}};
    music::Program program(std::string_view source) {
        return requireValue(music::compile(source, context));
    }
    audio::AudioData hear(std::string_view source) {
        return requireValue(music::render(program(source)));
    }
};

constexpr auto glass = R"(
local ring=knob("Ring",0.28,0.05,0.8)
local glass=instrument("Droplet",
    (sine(pitch)+.39*sine(2.72*pitch)*decay(.125)
    +.19*sine(4.13*pitch)*decay(.0625))*decay(ring))
for i,key in ipairs(chord("Dm9",4)) do
    play(glass,(i-1)*.5,key,1.25,.15,rand(-.6,.6))
end
echo(seconds(.75),.23,.27)
room(1.6,.2)
)";

TEST_CASE("music: one graph plays chords with named controls, provenance and repeatable tails") {
    Rig rig;
    const auto a = rig.program(glass);
    const auto& score = a.score();
    CHECK(score.frames == 96000);
    CHECK_FALSE(score.midi.has_value());
    REQUIRE(score.controls.size() == 1);
    CHECK(score.controls[0].signal);
    CHECK(score.controls[0].name == "Ring");
    REQUIRE(score.events.size() == 5);
    CHECK(score.events[0].pitch == 62);
    CHECK(score.events[4].pitch == 76);
    CHECK(score.events[4].instrument == "Droplet");
    CHECK(score.events[4].line == 7);
    const auto audio = requireValue(music::render(a));
    CHECK(audio.channels == requireValue(music::render(a)).channels);
    CHECK(audio.channels == rig.hear(glass).channels);
    CHECK(audio.channels[0] != audio.channels[1]);
    CHECK(std::abs(audio.channels[0][audio.frames() - 128]) > 0.f);
    CHECK(audio.channels[0].back() == 0.f);
    rig.context.controls["Ring"] = .58;
    CHECK(audio.channels != rig.hear(glass).channels);
    rig.context.controls.clear();
    rig.context.seed++;
    CHECK(audio.channels != rig.hear(glass).channels);
}

TEST_CASE(
    "music: oscillator phase accumulates over blocks and gate, output pan is constant power") {
    Rig rig;
    const auto rendered = rig.hear("play(sine(pitch),.5,'A4',1,.5,-1)");
    CHECK(rendered.frames() == 96000);
    const auto& l = rendered.channels[0];
    CHECK(std::all_of(l.begin(), l.begin() + 12000, [](float x) { return x == 0; }));
    CHECK(std::all_of(l.begin() + 36000, l.end(), [](float x) { return x == 0; }));
    for (size_t t : {0, 17, 255, 256, 257, 711, 23900}) {
        const auto expected = std::sin(2 * std::numbers::pi * 440 * t / 48000.) * std::sqrt(.5);
        CHECK(std::abs(static_cast<double>(l[12000 + t]) - expected) < 1e-6);
    }
    CHECK(std::all_of(rendered.channels[1].begin(), rendered.channels[1].end(),
                      [](float x) { return x == 0; }));
    auto release = rig.hear("emit(adsr(.1,.1,.75,.2),0,.1,1)");
    CHECK(release.channels[0][2400] == doctest::Approx(.5));
    CHECK(release.channels[0][7200] == doctest::Approx(.25));
    CHECK(release.channels[0][12000] == 0);
}

TEST_CASE("music: the project, score and notation agree on all six notes of B minor eleven") {
    Rig rig;
    rig.harmony = harmony::ContextIndex({}, {{0, requireValue(harmony::parseChord("Bm11"))}});
    const auto p = rig.program(R"(
local played = chord_at(0,3)
local written = chord("Bm11",3)
local list = phrase("1: {Bm11}:w")
assert(#list==6 and #written==6 and #played==6)
for i,v in ipairs({59,62,66,69,73,76}) do
    assert(written[i]==v and played[i]==v and list[i].key==v)
end
note(list)
)");
    CHECK(p.score().events.size() == 6);
}

TEST_CASE("music: project time, meter, ramps and context guide audio and MIDI") {
    Rig rig;
    rig.context.position = 4.375;
    rig.context.length = 8;
    rig.tempo = requireValue(
        time::TimeMap::create({{0, 127, time::TempoShape::Ramp}, {8, 87}}, {{1, 4, 4}, {2, 3, 4}}));
    rig.harmony = harmony::ContextIndex({{4, {{'F', 1}, harmony::Scale::Minor}}},
                                        {{7, requireValue(harmony::parseChord("Bm7"))}});
    const auto p = rig.program(R"(
assert(chord_at(0)==nil)
assert(bar(1)==0 and bar(2)==3 and bpm(4)==87)
assert(seconds(1,4)>seconds(1,0))
assert(math.abs(beat_at(seconds(2.25, 3), 3) - 5.25) < 1e-8)
assert(math.abs(beat_at(seconds(6.54)) - 6.54) < 1e-8)
assert(midi("F#4")==66 and hz("A4")==440)
assert(scale("C4","minor")[3]==63)
note(0,scale_at(0,3)[1],.75,117,2)
note(bar(2),chord_at(3,3)[1],1)
)");
    const auto& s = p.score();
    REQUIRE(s.midi.has_value());
    REQUIRE(s.midi->notes.size() == 2);
    CHECK(s.midi->length == 7680);
    CHECK(s.midi->notes[0] == midi::Note{0, 720, 1, 54, 117, 0});
    CHECK(s.midi->notes[1] == midi::Note{2880, 960, 0, 59, 96, 0});
    auto position = [&](double beat) { return time::samplesAt(rig.tempo.secondsAt(beat), 48000); };
    CHECK(s.events[1].start == position(7.375) - position(4.375));
    CHECK(s.frames == position(12.375) - position(4.375));
    auto out = requireValue(music::render(p));
    CHECK(out.channels[0][60] != 0);
}

TEST_CASE("music: noise is per-note, repeatable, and a shared node has a single value") {
    Rig rig;
    auto x = rig.hear("local n=noise()\nemit(n-n,0,1)");
    CHECK(std::all_of(x.channels[0].begin(), x.channels[0].end(), [](float s) { return s == 0; }));
    auto source = "local n=noise()\nemit(n,0,1)\nemit(n,1,1)";
    auto y = rig.hear(source);
    CHECK(y.channels[0][0] != y.channels[0][24000]);
    CHECK(y.channels == rig.hear(source).channels);
    rig.context.seed = 2147483647;
    CHECK(y.channels != rig.hear(source).channels);
}

TEST_CASE("music: signal math, scalar controls, filtering and echo") {
    Rig rig;
    rig.context.controls["Level"] = .5;
    auto out = rig.hear(R"(
local amount=control("Level",.2,0,1)
local tone=sin(tau*440*t)+cos(0)+abs(-.1*square(50))
local a=triangle(200)+saw(440)+tanh(attack(.1))*exp(-5*t)
local b=lowpass(a,1000)+highpass(a,1000)
local test=1+min(1,max(0,abs(a-b)))^2+tone*0
emit(test/2,0,.1,amount,-1)
echo(.1,.5,.5)
)");
    CHECK(out.channels[0][0] == doctest::Approx(.25 * std::sqrt(2.)));
    CHECK(out.channels[1][4800] == doctest::Approx(.125 * std::sqrt(2.)));
    CHECK(out.channels[0][9600] == doctest::Approx(.0625 * std::sqrt(2.)));
}

TEST_CASE("music: fresh capabilities, text-only loading and bounded work") {
    Rig rig;
    (void)rig.program(R"(
assert(not q and not io and not os and not package and not load and not debug)
assert(math.random and pairs and table.sort and string.format and not coroutine and not pcall)
assert(not getmetatable and not next and not string.gsub and not table.move and not unpack)
assert(not rawget and not dofile and not setmetatable and not _G)
residue=1
note(0,60,1)
)");
    (void)rig.program("assert(not residue) note(0,60,1)");
    for (const auto& code :
         {"while true do end", "local a={} for i=1,500000 do a[i]={} end",
          "local x=t for i=1,1200 do x=x+1 end emit(x,0,1)", "for i=1,20000 do note(0,60,1) end",
          "local x=sine(440) for i=1,16000 do emit(x,0,4) end",
          "local s='a' for i=1,30 do s=s..s end note(0,60,1)"}) {
        CAPTURE(code);
        const auto error = requireError(music::compile(code, rig.context));
        CHECK((error.code == "music.limit" || error.code == "music.memory"));
    }
    CHECK(requireError(music::compile("\x1bLua", rig.context)).code == "music.syntax");
    CHECK(requireError(music::compile(std::string(65537, ' '), rig.context)).code ==
          "music.source");
    rig.context.length = 4096;
    CHECK(requireError(music::compile("emit(t,0,1)", rig.context)).code == "music.length");
}

TEST_CASE("music: useful diagnostics, bad signals and cancellation") {
    Rig rig;
    for (const auto& code :
         {"play(sine(pitch),0,'B#9',1)", "note(0,60,.0001)", "note(0,60,1,0)", "note(3,60,2)",
          "play(sine(1),0,60,1,.1,-2)", "note(0,60,1) emit(t,0,1)", "emit(1/0,0,2)",
          "note(0,60.1,1)", "note(0,'C',1)", "emit(adsr(0,0,0,-1),0,1)", "local x=knob('X',1,1,1)",
          "echo(0,0,0)", "emit(noise(),0,0)", "local c=control('X',0,0,1) knob('X',0,0,1)",
          "local x=1+", "note(false,1,1)"}) {
        CAPTURE(code);
        auto error = requireError(music::compile(std::string("-- first\n") + code, rig.context));
        CHECK(error.path == "/source");
        CHECK_FALSE(error.hint.empty());
        REQUIRE(error.loc);
        CHECK(error.loc->line == 2);
    }
    auto bad = rig.program("local f=sine(pitch)\nemit(f/t,0,1)");
    auto error = requireError(music::render(bad));
    CHECK(error.code == "music.signal");
    REQUIRE(error.loc);
    CHECK(error.loc->line == 2);
    CHECK(requireError(music::render(rig.program(glass), [] { return true; })).code ==
          "job.cancelled");
    rig.context.controls["Missing"] = 0;
    CHECK(requireError(music::compile(glass, rig.context)).code == "music.control");
}

TEST_CASE("music: a Lua string may hold exactly 4096 bytes, never one more") {
    Rig r;
    // Lua's own string header is not charged against the 4096 bytes: a
    // literal or a concatenation result may be exactly that long.
    const std::string literal = "local s = '" + std::string(4096, 'x') + "'\n";
    const std::string uses = "assert(#s == 4096) note(0,60,1)";
    CHECK(r.program(literal + uses).score().events.size() == 1);
    CHECK(r.program("local s='x' for i=1,12 do s=s..s end " + uses).score().events.size() == 1);
    for (const std::string& code :
         {"local s = '" + std::string(4097, 'x') + "'",
          std::string("local s='x' for i=1,12 do s=s..s end s=s..'y'"),
          std::string("local s='x' for i=1,12 do s=s..s end local t=s..s..s..s")}) {
        CAPTURE(code.size());
        const auto e = requireError(music::compile(code + " note(0,60,1)", r.context));
        CHECK(e.code == "music.memory");
        CHECK(e.message == "a Lua string would exceed 4096 bytes");
        CHECK(e.hint.find("at most 4096 bytes") != std::string::npos);
    }
}

TEST_CASE("music: source locations and explicit controls survive pathological input") {
    Rig r;
    const auto e = requireError(music::compile("\n\nwhile true do end", r.context));
    REQUIRE(e.loc);
    CHECK(e.loc->line == 3);
    int calls = 0;
    auto stop =
        requireError(music::compile("while true do end", r.context, [&] { return ++calls == 2; }));
    CHECK(stop.code == "job.cancelled");
    CHECK(
        requireError(music::compile("local x='a' for i=1,16 do x=x..x end note(0,60,1)", r.context))
            .code == "music.memory");
    r.context.controls["Ring"] = 5;
    auto bad = requireError(music::compile(glass, r.context));
    CHECK(bad.path == "/controls/Ring");
    CHECK(bad.code == "music.control");
}
TEST_CASE("music: MIDI length is independent of the audio preview and effects are explicit") {
    Rig r;
    r.context.length = 4096;
    auto midi = r.program("for p=48,78 do note(0,p,4096) end");
    CHECK(midi.score().midi->notes.size() == 31);
    CHECK(requireError(music::render(midi)).code == "music.limit");
    for (auto s : {"echo(.25,.5,.3)", "room(1,.3)", "knob('x',.1,0,1)"})
        CHECK(requireError(music::compile(std::string("note(0,60,1) ") + s, r.context)).code ==
              "music.output");
}
TEST_CASE("music: changing a partial or inserting another note leaves noise intact") {
    Rig r;
    auto a = r.hear("emit(noise(),1,1)");
    auto b = r.hear("play(sine(pitch),0,60,.5) emit(sine(330)*0+noise(),1,1)");
    CHECK(std::equal(a.channels[0].begin() + 24000, a.channels[0].end(),
                     b.channels[0].begin() + 24000));
    auto v = r.hear("emit(velocity,0,1,.5) emit(velocity,1,1,.5,0,.25)");
    CHECK(v.channels[0][0] == .5f);
    CHECK(v.channels[0][24000] == .125f);
}

TEST_CASE("music: play a single event without changing its noise stream") {
    Rig rig;
    auto p = rig.program("emit(noise(),0,.5) emit(noise()*.5,2,1,.2,-.1)");
    auto full = requireValue(music::render(p));
    auto note = requireValue(music::renderEvent(p, 1));
    CHECK(note.frames() == 24000);
    for (int c = 0; c < 2; ++c)
        CHECK(std::equal(note.channels[c].begin(), note.channels[c].end(),
                         full.channels[c].begin() + 48000));
    CHECK(requireError(music::renderEvent(p, 2)).code == "music.event");
    auto tail = rig.hear("emit(noise(),0,4) room(2,.9) echo(.1,.7,.8)");
    CHECK(tail.channels[0].back() == 0);
    CHECK(tail.channels[1].back() == 0);
}

TEST_CASE("music: fine pitches, resonators, optional defaults and sends") {
    Rig r;
    auto b = r.program("play(sine(pitch),0,69.25,1,nil,nil,nil,0) echo(.1,.3,.25) master(.5)");
    REQUIRE(b.score().events.size() == 1);
    CHECK(b.score().events.front().cents == 25.);
    auto sound = requireValue(music::render(b));
    for (const int i : {10, 12000, 23000})
        CHECK(sound.channels[0][i] ==
              doctest::Approx(
                  .125 * std::sin(2 * std::numbers::pi * 440 * std::exp2(.25 / 12) * i / 48000)));
    auto sweep = r.hear(R"(
local tone=sine(800)
local q=knob('Q',6,.5,9)
local y=lowpass(tone,800,q)+highpass(tone,800,q)+bandpass(tone,800,q)
emit(y-tone,0,1)
)");
    CHECK(std::all_of(sweep.channels[0].begin(), sweep.channels[0].end(),
                      [](float x) { return std::abs(x) < .000001f; }));
    auto mix = r.hear("emit(1,0,.05,.5,-1,nil,.25) echo(.1,.5,.5)");
    CHECK(mix.channels[1][4800] == doctest::Approx(.0625 * std::sqrt(2.)));
    CHECK(requireError(music::compile("note(0,60,1) master(.2)", r.context)).code ==
          "music.output");
}

TEST_CASE("music: an over-budget score can be profiled and one event still auditioned") {
    Rig r;
    std::string source =
        "local bell=instrument('Busy',sine(pitch)*decay(.2))\nfor i=1,3000 do play(bell,0,60,4) "
        "end";
    auto bad = requireError(music::compile(source, r.context));
    CHECK(bad.message.find("Busy") != std::string::npos);
    r.context.inspectOnly = true;
    auto p = r.program(source);
    REQUIRE(p.score().costs.size() == 1);
    CHECK(p.score().costs[0].samples == p.score().work);
    CHECK(p.score().work > music::kWorkLimit);
    CHECK(requireError(music::render(p)).code == "music.limit");
    CHECK(requireValue(music::renderEvent(p, 10)).frames() == 96000);
}

TEST_CASE("music: shared arithmetic leaves independent random streams and named voices") {
    Rig r;
    auto p = r.program(R"lua(
        local one = instrument("One", sine(2*pitch) + sine(2*pitch))
        local two = instrument("Two", drift(0) - drift(0))
        play(one,1,60,1)
        play(two,0,60,1)
    )lua");
    CHECK(p.score().instrumentNodes.at("One") == 5);
    CHECK(p.score().instrumentNodes.at("Two") == 4);
    const auto sound = requireValue(music::render(p));
    CHECK(sound.channels[0][0] != 0);
    CHECK(sound.channels[0][0] == sound.channels[0][20000]);
    auto source = "emit(drift(3),0,4,1)";
    auto base = r.hear(source);
    r.context.sampleRate = 96000;
    auto again = r.hear(source);
    for (std::size_t i = 0; i < 95000; i += 37)
        CHECK(base.channels.front()[i] ==
              doctest::Approx(static_cast<double>(again.channels.front()[2 * i])).epsilon(1e-6));
}

TEST_CASE("music: sample reads a named recording in seconds with cubic interpolation") {
    Rig r;
    auto recording = std::make_shared<audio::AudioData>();
    recording->sampleRate = 24000;
    recording->channels = {{0, .25f, .5f, .75f}, {.25f, 0, -.25f, -.5f}};
    r.context.input = recording;
    const auto p = r.program(R"(
        assert(input_frames == 4 and input_rate == 24000 and input_channels == 2)
        assert(input_seconds == 4/24000)
        local keys = instrument("Scrub", sample(t, 1))
        play(keys, 0, 69, 1, 1)
    )");
    const auto dry = requireValue(music::render(p));
    CHECK(dry.channels[0][3] == .375f);
    CHECK(dry.channels[0][6] == .75f);
    CHECK(dry.channels[0][8] == 0);
    CHECK(r.hear("emit(sample(t), 0, 1, 1)").channels[0][2] == .125f);
    CHECK(r.hear("emit(sample(3/input_rate-t, 2),0,1,1)").channels[0][2] == -.25f);
    CHECK(r.hear("emit(sample(1e100), 0, 1, 1)").channels[0][0] == 0);
    CHECK(r.hear("emit(sample(-.00001), 0, 1, 1)").channels[0][0] == 0);
    const auto inst = requireValue(music::instrument(p));
    CHECK(inst.material == recording);
    CHECK(inst.source.find("AudioFile material") != std::string::npos);
    CHECK_FALSE(requireValue(music::instrument(r.program(glass))).material);
    r.context.input.reset();
    recording.reset();
    CHECK(requireValue(music::render(p)).channels == dry.channels);
    const auto e = requireError(music::compile("emit(sample(t),0,1)", r.context));
    CHECK(e.code == "music.input");
    CHECK(e.path == "/input");
    CHECK(e.loc.has_value());
    CHECK(r.program("assert(input_seconds == 0) note(0,60,1)").score().midi);
}

TEST_CASE("music: measured attacks place MIDI in musical time, with bounded analysis") {
    Rig r;
    auto input = std::make_shared<audio::AudioData>();
    input->channels = {std::vector<float>(48000, .125f)};
    std::fill(input->channels[0].begin() + 24000, input->channels[0].end(), .5f);
    r.context.input = input;
    r.context.position = 3;
    int calls = 0;
    r.context.detectHits = [&](const auto& in, double sensitivity,
                               const auto&) -> Result<std::vector<double>> {
        CHECK(&in == input.get());
        CHECK(sensitivity == .75);
        ++calls;
        return std::vector<double>{.125, .5};
    };
    const auto p = r.program(R"(
        local a, b = level(0,.5)
        assert(a == .125 and b == .125 and level(2)==0)
        local list = hits(.75)
        for i,hit in ipairs(list) do
            note(hit.beat, 60+i, .25, 100*hit.strength)
        end
    )");
    CHECK(calls == 1);
    CHECK(p.score().hitCount == 2);
    REQUIRE(p.score().midi);
    const auto& notes = p.score().midi->notes;
    REQUIRE(notes.size() == 2);
    CHECK(notes[0].start == 240);
    CHECK(notes[1].start == 960);
    CHECK(notes[0].velocity == 25);
    CHECK(notes[1].velocity == 100);
    CHECK(r.program("assert(#hits(.75, .4) == 1) note(0,60,1)").score().hitCount == 1);
    CHECK(r.program("assert(#hits(.75, .375) == 2) note(0,60,1)").score().hitCount == 2);
    CHECK(requireError(music::compile("hits(.75,-1)", r.context)).code == "music.arguments");
    CHECK(requireError(music::compile("hits(.75) hits(.75)", r.context)).code == "music.limit");
    CHECK(requireError(music::compile("for i=1,1001 do level(0,1) end", r.context)).code ==
          "music.limit");
    CHECK(requireError(music::compile("emit(sample(t, 2.5),0,1)", r.context)).code ==
          "music.arguments");
    CHECK(requireError(music::compile("level(0,-1)", r.context)).code == "music.arguments");
    input->channels.emplace_back();
    CHECK(requireError(music::compile("note(0,60,1)", r.context)).code == "music.input");
}

TEST_CASE("music: spectra hear the recording's own rate and distinguish notes from overtones") {
    Rig r;
    auto input = std::make_shared<audio::AudioData>();
    input->sampleRate = 44100;
    auto& mono = input->channels.emplace_back(44100);
    for (int i = 22050; i < 44100; ++i) {
        const double t = i / 44100.;
        mono[i] = static_cast<float>(.41 * std::sin(2 * std::numbers::pi * 222 * t) +
                                     .12 * std::sin(2 * std::numbers::pi * 444 * t));
    }
    r.context.input = input;
    r.context.inspectOnly = true;
    const auto program = r.program(R"(
        assert(#pitches(0) == 0 and #partials(input_seconds) == 0)
        local notes = pitches(.5)
        local tones = partials(.52,.24)
        assert(#notes == 1 and #tones == 2 and #partials(.5,nil,1)==1)
        assert(notes[1].key == 57 and notes[1].strength == 1 and notes[1].cents > 15)
        assert(math.abs(notes[1].midi - 57.15668) < .002)
        assert(math.abs(tones[2].amplitude-.12)<.001)
        assert(math.abs(tones[2].strength-.12/.41)<.001)
        report("Chord", notes)
        report("Spectrum", tones)
        report("Levels", level(.6))
        report("None", pitches(4))
        notes[1].key = 12
    )");
    const auto& report = program.score().report;
    REQUIRE(report.size() == 4);
    auto chord = report.find("Chord");
    REQUIRE(chord);
    REQUIRE(chord->size() == 1);
    CHECK(chord->at(0).find("key")->asInt() == 57);
    CHECK(chord->at(0).find("hz")->asDouble() == doctest::Approx(222.).epsilon(.0001));
    CHECK(report.find("Spectrum")->size() == 2);
    CHECK(report.find("Levels")->size() == 2);
    CHECK(report.find("None")->isArray());
    CHECK(report.find("None")->size() == 0);
    CHECK(requireError(music::compile("pitches(-1)", r.context)).code == "music.arguments");
    CHECK(requireError(music::compile("partials(0,1.1)", r.context)).code == "music.arguments");
    CHECK(requireError(music::compile("pitches(.5,.01,17)", r.context)).code == "music.arguments");
    CHECK(requireError(music::compile("pitches(.5,.01,.01)", r.context)).code == "music.arguments");
    CHECK(requireError(music::compile("for i=1,513 do pitches(10) end", r.context)).code ==
          "music.limit");
    int stop = 0;
    CHECK(requireError(music::compile("partials(0)", r.context, [&] {
              return ++stop >= 2;
          })).code == "job.cancelled");
    mono[2] = std::numeric_limits<float>::infinity();
    CHECK(requireError(music::compile("partials(0)", r.context)).code == "music.input");
    r.context.input.reset();
    CHECK(requireError(music::compile("partials(0)", r.context)).path == "/input");
}

TEST_CASE("music: reports are bounded, inert, reproducible observations") {
    Rig r;
    CHECK(requireError(music::compile("report('A',1)", r.context)).code == "music.empty");
    r.context.inspectOnly = true;
    const auto program = r.program(R"(
        local t={z=true, two={2, 1}, a="string"}
        report("Values",t)
        report("Beat",beat_at(1))
        t.two[1]=0
    )");
    const auto& report = program.score().report;
    const auto* fields = report.find("Values");
    REQUIRE(fields);
    CHECK(fields->asObject().begin()->key == "a");
    CHECK(fields->find("two")->at(0).asInt() == 2);
    CHECK(fields->find("z")->asBool());
    CHECK(report.find("Beat")->asDouble() == 2.);
    for (auto text : {"report('x',{[3]='hole'})", "report('x',{1,y=2})", "report('x',math.huge)",
                      "report('x',0/0)", "report('x',nil)", "report('x',true) report('x',false)",
                      "report('x',sine(440))", "report('x',math.sin)", R"(report('x','\255'))"}) {
        CAPTURE(text);
        auto error = requireError(music::compile(text, r.context));
        CHECK(error.code == "music.report");
        CHECK(error.loc.has_value());
    }
    for (auto text :
         {"local t={} t[1]=t report('a',t)", "local t={} for i=1,4096 do t[i]=i end report('a',t)",
          "local t={} for i=1,4000 do t[i]='123456789' end report('a',t)",
          "for i=1,33 do report('reading'..i,1) end"}) {
        CAPTURE(text);
        CHECK(requireError(music::compile(text, r.context)).code == "music.limit");
    }
}

TEST_CASE("music: a gesture uses the underlying lane in its own units, without an audio budget") {
    Rig rig;
    rig.context.automation = music::Automation{-150, 12, "dB", [](double t) { return -6 - t; }};
    rig.context.length = 512;
    const auto score =
        rig.program(R"lua(assert(target_min == -150 and target_max == 12 and target_unit == "dB")
local depth = control("Depth",3,0,6)
curve(0,base(0),"slow")
curve(.5,base(.5)-depth,"bezier",-.7)
curve(4,base(4),nil,nil)
curve(beats, target_min)
report("Start",base(0)))lua");
    const auto& points = score.score().curve;
    REQUIRE(points.size() == 4);
    CHECK(points.front().value == -6);
    CHECK(points.front().shape == "slow");
    CHECK(points.front().line == 3);
    CHECK(points[1].value == -9.5);
    CHECK(points[1].shape == "bezier");
    CHECK(points[1].tension == -.7);
    CHECK(points[2].shape == "linear");
    CHECK(points.back().beat == 512);
    CHECK(points.back().value == -150);
    CHECK(score.score().events.empty());
    CHECK_FALSE(score.score().midi);
    CHECK(score.score().work == 0);
    CHECK(music::render(score).error().code == "music.output");
    CHECK(score.score().report.find("Start")->asDouble() == -6);
}

TEST_CASE("music: a curve has one bounded target and points in time order") {
    Rig rig;
    auto bad = [&](std::string_view source, std::string_view code) {
        CAPTURE(source);
        const auto result = music::compile(source, rig.context);
        REQUIRE_FALSE(result);
        CHECK(result.error().code == code);
        CHECK_FALSE(result.error().hint.empty());
    };
    bad("curve(0,1)", "music.automation");
    bad("report('Base',base(0))", "music.automation");
    rig.context.automation = music::Automation{-100, 100, "%", [](double) { return 0.; }};
    bad("curve(-1,100)", "music.arguments");
    bad("curve(1,0) curve(.5,0)", "music.automation");
    bad("curve(1,0) curve(1,4)", "music.automation");
    bad("curve(5,100)", "music.arguments");
    bad("curve(0,100,'sine')", "music.arguments");
    bad("curve(0,1,'linear',.2)", "music.arguments");
    bad("curve(0,1,'bezier',2)", "music.arguments");
    bad("curve(0,base(5))", "music.arguments");
    bad("curve(0,0) note(0,45,1)", "music.output");
    bad("emit(sine(220),0,1) curve(0,2)", "music.output");
    bad("curve(0,1) room(1,.3)", "music.output");
    bad("local shade = knob('Shade',1,0,1) curve(0,1)", "music.output");
    bad("for i=0,1024 do curve(i/256,0) end", "music.limit");
    auto outside = music::compile("curve(0,0)\ncurve(1,101)", rig.context);
    REQUIRE_FALSE(outside);
    REQUIRE(outside.error().loc);
    CHECK(outside.error().loc->line == 2);
    CHECK(outside.error().hint.find("-100.0 to 100.0 %") != std::string::npos);
    rig.context.automation->base = {};
    bad("curve(1,1)", "music.context");
}

TEST_CASE("music: named dynamics are interchangeable with positional arguments") {
    Rig r;
    auto named = r.hear(R"(
        local touch = {send=0.3, velocity=.4, gain=.8, pan=-.1}
        play(sine(pitch)*velocity,0,63,1,touch)
        emit(noise()*velocity,1,1,{pan=.35})
        emit(1,2,1,{})
        room(1.3,.5)
    )");
    auto plain = r.hear(R"(
        play(sine(pitch)*velocity,0,63,1,.8,-.1,.4,.3)
        emit(noise()*velocity,1,1,nil,.35)
        emit(1,2,1)
        room(1.3,.5)
    )");
    CHECK(named.channels == plain.channels);
    auto midi = r.program("note(0,'E4',1,{channel=2,velocity=87}) note(1,64,1,{})");
    REQUIRE(midi.score().midi);
    const auto& events = midi.score().midi->notes;
    REQUIRE(events.size() == 2);
    CHECK(events[0].channel == 1);
    CHECK(events[0].velocity == 87);
    CHECK(events[1].channel == 0);
    CHECK(events[1].velocity == 96);
    for (auto bad : {"note(0,60,1,{pan=1})", "emit(1,0,1,{.5})", "play(t,0,60,1,{gian=.1})",
                     "play(t,0,60,1,{pan=.2},.2)", "emit(t,0,1,{['pan\\0extra']=1})",
                     "note(0,'A4',1,{velocity=128})", "emit(t,0,1,{send=1.1})"}) {
        CAPTURE(bad);
        auto e = requireError(music::compile(std::string("\n") + bad, r.context));
        CHECK(e.code == "music.arguments");
        REQUIRE(e.loc);
        CHECK(e.loc->line == 2);
    }
}

TEST_CASE("music: per-key numbers are frozen, intersected, and independent of phrase order") {
    Rig r;
    auto a = r.program(R"(
        local starts = {["C#3"]=.25,[47]=.125,[55]=.75}
        local amp = by_key(starts)
        starts[47]=1
        local kit = instrument("Stamp",amp*by_key({[47]=1,Db3=.5}))
        play(kit,0,47.25,.1,{gain=1})
        play(kit,1,"Db3",.1,{gain=1})
    )");
    const auto s = requireValue(music::render(a));
    CHECK(s.channels[0][0] == .125f);
    CHECK(s.channels[0][24000] == .125f);
    const std::vector<int> keys{47, 49};
    CHECK(a.score().instrumentKeys.at("Stamp") == keys);
    const auto voice = requireValue(music::instrument(a));
    CHECK(voice.mappedKeys == keys);
    auto second = r.program(R"(
        local unused = by_key({C1=1})
        local v=instrument("Stamp",
           by_key({G3=.75,[47]=.125,Db3=.25})*by_key({['C#3']=.5,[47]=1}))
        play(v,.5,'B2',.2)
    )");
    CHECK(voice.id == requireValue(music::instrument(second)).id);
    auto changed = r.program(
        "local v=instrument('Stamp',by_key({G3=.75,[47]=.2,Db3=.25})*by_key({Db3=.5,[47]=1})) "
        "play(v,1,47,.2)");
    CHECK(voice.id != requireValue(music::instrument(changed)).id);
    auto chromatic = r.program("local k=by_key({C2=.3},.4) play(k,0,36,1) emit(k,1,1)");
    CHECK(chromatic.score().instrumentKeys.empty());
    auto rendered = requireValue(music::render(chromatic));
    CHECK(rendered.channels[0][0] == doctest::Approx(.075));
    CHECK(rendered.channels[0][24000] == doctest::Approx(.1));
}

TEST_CASE("music: one-shot envelopes outlast short key presses and obey the item cut") {
    Rig r;
    auto hit = r.program("play(oneshot(.2),0,41,.01,{gain=.8})");
    const auto& e = hit.score().events.at(0);
    CHECK(e.duration == .01);
    CHECK(e.end == 9600);
    CHECK(hit.score().work == 9600);
    const auto full = requireValue(music::render(hit));
    CHECK(full.channels[0][9300] == doctest::Approx(.8));
    CHECK(full.channels[0][9551] == doctest::Approx(.4));
    CHECK(full.channels[0][9599] == 0);
    CHECK(full.channels == r.hear("emit(oneshot(.2),0,.8,.8)").channels);
    CHECK(requireValue(music::renderEvent(hit, 0)).frames() == 9600);
    auto two = r.program("emit(oneshot(.2)+adsr(.002,.01,.4,.5),3.95,.02)");
    CHECK(two.score().events[0].end == two.score().frames);
    CHECK(r.program("emit(oneshot(.2)+adsr(.002,.01,.4,.5),0,.1)").score().events[0].end == 26400);
}

TEST_CASE("music: 300 different input offsets use one named graph and can be soloed exactly") {
    Rig r;
    auto sound = std::make_shared<audio::AudioData>();
    sound->sampleRate = 24000;
    sound->channels.resize(1);
    for (int i = 0; i < 12000; ++i)
        sound->channels[0].push_back(static_cast<float>(std::sin(.071 * i)));
    r.context.input = sound;
    auto p = r.program(R"(
        local grain=instrument("Grain", sample(t+offset)*oneshot(.003))
        for i=0,299 do
          play(grain,i*.01,60,.002,{gain=.4, offset=i/1000})
        end
    )");
    auto old = r.program(R"(
        for i=0,299 do
           play(sample(t+i/1000)*oneshot(.003),i*.01,60,.002,.4)
        end
    )");
    REQUIRE(p.score().costs.size() == 1);
    CHECK(p.score().costs[0].instrument == "Grain");
    CHECK(p.score().costs[0].events == 300);
    CHECK(p.score().events[150].offset == .15);
    CHECK(requireValue(music::render(p)).channels == requireValue(music::render(old)).channels);
    CHECK(requireValue(music::renderEvent(p, 113)).channels ==
          requireValue(music::renderEvent(old, 113)).channels);
}

TEST_CASE("music: bad key maps and ambiguous strikes fail on the line that made them") {
    Rig r;
    for (auto source :
         {"emit(by_key({}),0,1)", "play(by_key({[131]=.25}),0,60,1)",
          "play(by_key({Db3=1,['C#3']=.1}),0,49,1)", "play(by_key({C4=1})*by_key({D4=1}),0,60,1)",
          "play(by_key({C4=1}),0,62,1)", "emit(by_key({A4=1}),0,1)", "emit(by_key({C2=t},0),0,1)",
          "emit(oneshot(-.1),0,1)", "emit(oneshot(40),0,1)", "emit(1,0,1,{offset=.25})",
          "play(offset,0,60,1,{offset=-.2})"}) {
        CAPTURE(source);
        auto error = requireError(music::compile(std::string("\n\n") + source, r.context));
        REQUIRE(error.loc);
        CHECK(error.loc->line == 3);
    }
    CHECK(requireError(music::compile("for i=1,33 do by_key({A4=i}) end", r.context)).code ==
          "music.limit");
}
TEST_CASE("music: play an arbitrary key on the initial patch, independent of a score") {
    Rig r;
    r.context.allowInstrumentOnly = true;
    const auto patch = r.program(R"(
        local m = by_key({C2=1,D2=.5})
        instrument("Head", m * velocity * oneshot(.2))
    )");
    CHECK(patch.score().events.empty());
    const auto a = requireValue(music::renderKey(patch, {36, "", 1, .05}));
    CHECK(a.frames() == 9600);
    CHECK(a.channels[0][3500] == doctest::Approx(.25));
    const auto soft = requireValue(music::renderKey(patch, {38, "Head", .5, .05}));
    CHECK(soft.channels[0][3500] == doctest::Approx(.03125));
    for (int key : {-1, 37, 128})
        CHECK(requireError(music::renderKey(patch, {key})).code == "music.key");
    for (auto p : {music::KeyPress{36, "", .2, 0}, music::KeyPress{36, "", 1.1, .3}})
        CHECK(requireError(music::renderKey(patch, p)).code == "music.key");
    const auto full = r.program(R"(
        local buzz = instrument("Buzz",saw(pitch))
        local keys = instrument("Keys", sine(pitch) * adsr(.01,.1,1,.25))
        play(buzz, 0, 35, 3, 1)
        master(0)
        room(2,.4)
    )");
    CHECK(requireError(music::renderKey(full, {60})).code == "music.instrument");
    CHECK(requireError(music::renderKey(full, {60, "NotHere"})).code == "music.instrument");
    auto b = requireValue(music::renderKey(full, {60, "Keys", 1, .25}));
    auto example = r.program("play(sine(pitch)*adsr(.01,.1,1,.25), 0, 60, .5)");
    CHECK(b.frames() == 24000);
    CHECK(b.channels == requireValue(music::renderEvent(example, 0)).channels);
    CHECK(requireError(music::renderKey(full, {64, "Buzz"}, [] { return true; })).code ==
          "job.cancelled");
    CHECK(requireError(music::compile("note(0,60,1,{veolcity=12})", r.context))
              .message.find("veolcity") != std::string::npos);
}
TEST_CASE("music: a one-shot length for each pad governs its tail and budget") {
    Rig r;
    auto kit = r.program(R"(
        local hit = instrument("Clay",oneshot(by_key({C2=.025,E2=.32})))
        play(hit, 0, 36, .01)
        play(hit, 1, 40, .01)
    )");
    const auto& s = kit.score();
    REQUIRE(s.events.size() == 2);
    CHECK(s.events[0].end == 1200);
    CHECK(s.events[1].end == 24000 + 15360);
    CHECK(s.work == 2 * (1200 + 15360));
    CHECK(requireValue(music::renderKey(kit, {36, "", 1, .01})).frames() == 1200);
    CHECK(requireValue(music::renderKey(kit, {40, "", 1, .01})).frames() == 15360);
    CHECK(requireValue(music::renderEvent(kit, 1)).channels ==
          requireValue(music::renderKey(kit, {40, "", 1, .01})).channels);
    const auto both = r.program(
        "play(oneshot(by_key({C2=.05},.2))+oneshot(by_key({C2=.08},.1)) + oneshot(.03),0,36,.02)");
    CHECK(both.score().events[0].end == 3840);
    for (auto bad : {"t", "knob('Time',.1,0,1)", "by_key({C2=.2, F2=0})", "by_key({C2=.2},31)"}) {
        std::string source = "play(oneshot(" + std::string(bad) + "),0,36,.01)";
        CHECK(requireError(music::compile(source, r.context)).code == "music.key");
    }
}
TEST_CASE("music: stereo signals carry their two channels through arithmetic, filters and sends") {
    Rig r;
    const auto pair = r.hear(R"(
        local x = sine(stereo(230,322))
        local p = stereo(300,900)
        local v = lowpass(0.2 + tanh(x) * decay(.4),p,stereo(2,.5))
        local l,r = channels(v)
        emit(stereo(-r,l) * adsr(.01,.1,.7,.2),0,1)
    )");
    const auto a =
        r.hear("emit(-lowpass(.2+tanh(sine(322))*decay(.4),900,.5)*adsr(.01,.1,.7,.2),0,1)");
    const auto b =
        r.hear("emit(lowpass(.2+tanh(sine(230))*decay(.4),300,2)*adsr(.01,.1,.7,.2),0,1)");
    CHECK(pair.channels[0] == a.channels[0]);
    CHECK(pair.channels[1] == b.channels[0]);
    CHECK(pair.channels[0] != pair.channels[1]);
    CHECK(r.hear("local n=noise() local l,r=channels(n) emit(stereo(l,r),0,1) room(.3,.4)")
              .channels == r.hear("emit(noise(),0,1) room(.3,.4)").channels);
    auto pan = r.hear("emit(pan(1,4*t-1),0,1,1)");
    CHECK(pan.channels[0][0] == doctest::Approx(std::sqrt(2.)));
    CHECK(pan.channels[1][0] == 0);
    CHECK(pan.channels[0][12000] == doctest::Approx(1));
    CHECK(pan.channels[1][12000] == doctest::Approx(1));
    auto spread = r.hear("emit(pan(stereo(.5,-1),-10),0,1,1)");
    CHECK(spread.channels[0][0] == doctest::Approx(std::sqrt(.5)));
    CHECK(spread.channels[1][0] == 0);
    const auto point = "echo(.05,.3,.5) room(.6,.25)";
    auto wet = r.hear(std::string("emit(pan(.5,-1),0,.05,{send=.5}) ") + point);
    auto placed = r.hear(std::string("emit(.5,0,.05,{pan=-1,send=.5}) ") + point);
    CHECK(wet.channels == placed.channels);
    CHECK(requireError(music::compile("emit(stereo(1,stereo(2,1)),0,1)", r.context)).code ==
          "music.stereo");
    CHECK(requireError(music::compile("emit(pan(1,stereo(-1,1)),0,1)", r.context)).code ==
          "music.stereo");
    CHECK(requireError(music::render(r.program("emit(stereo(1,2e7),0,1)"))).code == "music.signal");
}
TEST_CASE("music formant: one cost for a shared band and a charge on each stereo side") {
    Rig r;
    auto p = r.program(R"(
local a=formant(pitch,760,200)
local b=formant(pitch,760,200)
local v=instrument("Together", a+b)
play(v,0,60,1)
)");
    // Pitch, centre, width, one bank of partials, one addition.
    const auto& s = p.score();
    CHECK(s.instrumentNodes.at("Together") == 20);
    CHECK(s.costs.front().nodes == 20);
    CHECK(s.work == 24000 * 20);
    auto pair = r.program("emit(formant(220,stereo(510,750),180),0,.5)");
    // Two centres, pitch and width, two banks and a stereo output.
    CHECK(pair.score().work == 12000 * 37);
}

TEST_CASE("music formant: heavy banks count against the live, score and audition budgets") {
    Rig r;
    r.context.length = 200;
    auto source = R"(
local voice=0
for i=1,16 do voice=voice+formant(pitch,i*50,320) end
local f=instrument("Crowd",voice * adsr(.01,0,1,60))
play(f,0,24,32)
)";
    CHECK(requireError(music::compile(source, r.context)).code == "music.limit");
    r.context.inspectOnly = true;
    auto p = r.program(source);
    CHECK(p.score().instrumentNodes.at("Crowd") > music::kLiveNodeLimit);
    CHECK(requireError(music::instrument(p, "Crowd")).code == "music.instrument");
    CHECK(requireError(music::renderEvent(p, 0)).code == "music.limit");
    CHECK(requireError(music::renderKey(p, {24, "Crowd", 1, 8})).code == "music.limit");
}
TEST_CASE("music: travel accumulates speed up to the start of each frame, without wrapping") {
    Rig r;
    for (const int rate : {44100, 48000, 96000}) {
        CAPTURE(rate);
        r.context.sampleRate = rate;
        // Exact at constant speed, including the attack and release of a second key.
        CHECK(r.hear("play(travel(1)*adsr(0,0,1,.12),.13,60,3,1)").channels ==
              r.hear("play(t*adsr(0,0,1,.12),.13,60,3,1)").channels);
        // For x(t)=2-8t the discrete integral is 2t-4t(t-dt). The left
        // stops, then runs backwards. The right never stops or resets.
        const auto y = r.hear("emit(travel(stereo(2-8*t,3)),0,2,1)");
        double error = 0;
        for (int i = 0; i < rate - 200; ++i) {
            const double t = static_cast<double>(i) / rate;
            error = std::max({error,
                              std::abs(static_cast<double>(y.channels[0][i]) -
                                       (2 * t - 4 * t * (t - 1. / rate))),
                              std::abs(static_cast<double>(y.channels[1][i]) - 3 * t)});
        }
        CHECK(error < 2.e-7);
    }
}

TEST_CASE("music: changing playback speed holds the tape in place, even beyond the recording") {
    Rig r;
    auto tape = std::make_shared<audio::AudioData>();
    tape->sampleRate = 48000;
    tape->channels = {{.125f, .25f, .5f, .75f}};
    r.context.input = tape;
    // Two frames forward, 511 at rest, four forward past the end and back.
    const auto y = r.hear(R"(
local function from(i) return min(1,max(0,(t*sample_rate-i+.5)*2)) end
local head=travel(1-from(2)+from(513)-2*from(517))
emit(sample(head),0,1,1)
)");
    const auto& v = y.channels.front();
    CHECK(v[0] == .125f);
    CHECK(v[1] == .25f);
    CHECK(std::all_of(v.begin() + 2, v.begin() + 514, [](float a) { return a == .5f; }));
    CHECK(v[514] == .75f);
    CHECK(std::all_of(v.begin() + 515, v.begin() + 520, [](float a) { return a == 0.f; }));
    CHECK(v[520] == .75f);
    CHECK(v[523] == .125f);
    CHECK(v[524] == 0.f);
}

TEST_CASE("music: travel follows each note's own pitch and release across render blocks") {
    Rig r;
    const auto both = r.hear(R"(
local bend = pitch * (.98+.02*attack(.3))
local phase = travel(bend)
local pair=instrument("Phase", stereo(sin(tau*phase),sine(bend))*adsr(.002,0,1,.1))
play(pair,0,43,.73,.24)
play(pair,.37,78,.86,.31)
play(pair,.61,65,.25,.32)
)");
    double diff = 0;
    for (std::size_t i = 0; i < both.frames(); ++i)
        diff = std::max(diff, std::abs(static_cast<double>(both.channels[0][i]) -
                                       static_cast<double>(both.channels[1][i])));
    CHECK(diff < 1.e-6);
    CHECK(std::abs(both.channels[0][30000]) > .001);
}

TEST_CASE("music: travel accepts just one finite rate or signal") {
    Rig r;
    for (auto bad : {"travel()", "travel(1,2)", "travel(1,nil)", "travel('2')", "travel({})",
                     "travel(false)", "travel(0/0)", "travel(math.huge)"}) {
        CAPTURE(bad);
        CHECK(requireError(music::compile(bad, r.context)).code == "music.arguments");
    }
    CHECK(requireError(music::render(r.program("emit(travel(1e308),0,1)"))).code == "music.signal");
}

TEST_CASE("music: wrap gives a fractional position in either direction at every sample rate") {
    Rig r;
    for (const int rate : {44100, 48000, 96000}) {
        CAPTURE(rate);
        r.context.sampleRate = rate;
        const auto y = r.hear(R"(
local p=travel(12)
emit(wrap(stereo(p,-p+.5)),0,2,1)
)");
        double error = 0;
        for (int i = 0; i < rate - 200; ++i) {
            const auto step = rate / 12;
            const auto left = (i % step) / double(step);
            const auto right = ((3 * step - 2 * (i % step)) % (2 * step)) / double(2 * step);
            error = std::max({error, std::abs(double(y.channels[0][i]) - left),
                              std::abs(double(y.channels[1][i]) - right)});
        }
        CHECK(error < 4e-8);
    }
    const auto y = r.hear(R"(
local edge=wrap(-1e-20)
emit(stereo((1-edge)*2^53,wrap(-1.25)+wrap(-2)),0,1,1)
)");
    CHECK(y.channels[0][1] == 1);
    CHECK(y.channels[1][1] == .75);
}

TEST_CASE("music: wrap needs just one finite position") {
    Rig r;
    for (const auto* bad : {"wrap()", "wrap(t,2)", "wrap(1,nil)", "wrap('2')", "wrap({})",
                            "wrap(false)", "wrap(0/0)", "wrap(math.huge)"}) {
        CAPTURE(bad);
        CHECK(requireError(music::compile(bad, r.context)).code == "music.arguments");
    }
    CHECK(requireError(music::render(r.program("emit(wrap(t/t),0,1)"))).code == "music.signal");
}

// buffer.render captures one note of a signal as data (docs/specs/music-capture.md).
std::vector<double> numbers(const json::Value& report, std::string_view key) {
    const auto* v = report.find(key);
    REQUIRE(v);
    std::vector<double> out;
    const auto at = [](const json::Value& x) {
        return x.isInt() ? double(x.asInt()) : x.asDouble();
    };
    if (!v->isArray()) return {at(*v)};
    for (std::size_t i = 0; i < v->size(); ++i) out.push_back(at(v->at(i)));
    return out;
}

TEST_CASE("music capture: a rendered note is the scored note before gain, pan and taper") {
    Rig r;
    const auto program = r.program(R"(
local v = (saw(pitch * 1.5) + .1 * noise()) * decay(.05) * velocity
local b = buffer.render(v, .02, {key = 'C4', velocity = .5})
report("b", b:table())
report("rate", b:rate())
play(v, 0, 'C4', 1, 1, 0, .5)
)");
    const auto& report = program.score().report;
    const auto b = numbers(report, "b");
    REQUIRE(b.size() == 960);
    CHECK(numbers(report, "rate")[0] == 48000);
    CHECK(program.score().events.size() == 1);
    const auto note = requireValue(music::renderEvent(program, 0));
    bool same = true;
    for (std::size_t i = 0; i < b.size(); ++i)
        same = same && note.channels[0][i] == static_cast<float>(b[i]);
    CHECK(same);
    CHECK(std::any_of(b.begin(), b.end(), [](double x) { return std::abs(x) > .1; }));
}

TEST_CASE("music capture: stereo gives two buffers, the gate releases, nothing is scheduled") {
    Rig r;
    r.context.inspectOnly = true;
    const auto program = r.program(R"(
local l, r = buffer.render(stereo(sine(pitch), -sine(pitch)) * adsr(0, 0, 1, .005), .02,
                           {gate = .01})
report("n", {#l, #r})
report("sum", (l + r):peak())
report("l", l[101])
report("tail", l:sub(721):peak())
report("held", buffer.render(adsr(0, 0, 1, .005), .02):min())
)");
    const auto& report = program.score().report;
    CHECK(numbers(report, "n") == std::vector<double>{960, 960});
    CHECK(numbers(report, "sum")[0] == 0);
    CHECK(std::abs(numbers(report, "l")[0] - std::sin(2 * std::numbers::pi * 440 * 100 / 48000.)) <
          1e-12);
    CHECK(numbers(report, "tail")[0] == 0);
    CHECK(numbers(report, "held")[0] == 1);
    CHECK(program.score().events.empty());
}

TEST_CASE("music capture: rendering leaves the score's voices and noise untouched") {
    Rig r;
    const auto plain = r.hear("local v = noise() * decay(.1)\nemit(v, 0, 1)\n");
    const auto first =
        r.hear("local v = noise() * decay(.1)\nlocal x = buffer.render(v, .1)\nemit(v, 0, 1)\n");
    const auto after = r.hear(
        "local v = noise() * decay(.1)\nemit(v, 0, 1)\nlocal x = buffer.render(v * 2, .1)\n");
    CHECK(plain.channels == first.channels);
    CHECK(plain.channels == after.channels);
}

TEST_CASE("music capture: a rendered note composes with buffer operations and plays back") {
    Rig r;
    constexpr auto source = R"(
local hit = buffer.render(sine(pitch) * decay(.02), .05, {key = 'A3'})
local both = buffer.concat(hit:reverse(), hit)
report("peak", both:peak())
emit(both:play(t), 0, 1)
)";
    const auto a = r.program(source);
    CHECK(numbers(a.score().report, "peak")[0] > .5);
    const auto heard = requireValue(music::render(a));
    CHECK(heard.channels == r.hear(source).channels);
    CHECK(std::abs(heard.channels[0][2300]) > .05f);
    // The example in docs/specs/music-capture.md.
    const auto example = r.hear(R"(
local hit = buffer.render(resonate(noise() * decay(.002), pitch, .4), .5, {key = 'A3'})
local swell = buffer.concat(hit:reverse(), hit)
emit(swell:play(t), 0, 2)
)");
    CHECK(std::any_of(example.channels[0].begin(), example.channels[0].end(),
                      [](float x) { return x != 0; }));
}

TEST_CASE("music capture: work is charged to the buffer budget and limits refuse early") {
    Rig r;
    r.context.inspectOnly = true;
    const auto charged =
        r.program("report(\"n\", #buffer.render(sine(440), 1))").score().bufferStats;
    CHECK(charged.work >= 96000);
    CHECK(charged.peakBytes >= 48000 * sizeof(double));
    const auto code = [&](std::string_view source) {
        CAPTURE(source);
        return requireError(music::compile(source, r.context)).code;
    };
    CHECK(code("local s = 0\nfor i = 1, 40 do s = s + sine(i * 100) end\n"
               "buffer.render(s, 200)") == "music.limit");
    CHECK(code("buffer.render(sine(440), 300)") == "music.limit");
    CHECK(code("buffer.render(sine(440), 0)") == "music.arguments");
    CHECK(code("buffer.render(sine(440))") == "music.arguments");
    CHECK(code("buffer.render(sine(440), 1, 5)") == "music.arguments");
    CHECK(code("buffer.render(sine(440), 1, {keey = 60})") == "music.arguments");
    CHECK(code("buffer.render(sine(440), 1, {velocity = 2})") == "music.arguments");
    CHECK(code("buffer.render(buffer.zeros(3), 1)") == "music.buffer");
    CHECK(code("buffer.render(by_key({C4 = 1}), 1)") == "music.key");
    CHECK(code("buffer.render(by_key({C4 = 1}), 1, {key = 'D4'})") == "music.key");
    CHECK(code("buffer.render(sine(440), 1, {offset = .5})") == "music.offset");
    CHECK(code("buffer.render(1 / (t - t), .01)") == "music.signal");
    CHECK(code("buffer.render(t * 1e7, 1)") == "music.signal");
    CHECK(music::detail::liveBufferBytes() == 0);
}

TEST_CASE("music capture: cancellation stops a long render and frees its buffers") {
    Rig r;
    r.context.inspectOnly = true;
    int calls = 0;
    const std::function<bool()> stop = [&] { return ++calls > 40; };
    const auto e = requireError(
        music::compile("local b = buffer.render(saw(pitch) * decay(1), 60)", r.context, stop));
    CHECK(e.code == "job.cancelled");
    CHECK(calls > 40);
    CHECK(music::detail::liveBufferBytes() == 0);
}

// Large enough to render notes on several threads where the machine allows.
constexpr auto heavyScore = R"(
local f = pitch * (1 + .004*drift(.5))
local v = instrument("Heavy", lowpass(saw(f) + saw(f*1.004) + .2*noise(), 900 + 1800*velocity)
    * adsr(.05,.3,.6,.4) * .08)
for i = 0, 47 do
    play(v, i*.6, 40 + (i*7)%30, 3, rand(.4,1), rand(-.8,.8))
end
)";

TEST_CASE("music: a long score adds its notes in event order, whatever the thread count") {
    Rig rig;
    rig.context.length = 36;
    const auto program = rig.program(heavyScore);
    const auto& score = program.score();
    REQUIRE(score.work > 100000000);
    const auto audio = requireValue(music::render(program));
    // Each event alone, added in event order, is exactly the full render.
    audio::AudioData sum = audio;
    for (auto& channel : sum.channels) std::fill(channel.begin(), channel.end(), 0.f);
    for (std::size_t i = 0; i < score.events.size(); ++i) {
        const auto one = requireValue(music::renderEvent(program, i));
        const auto start = static_cast<std::size_t>(score.events[i].start);
        for (std::size_t c = 0; c < 2; ++c)
            for (std::size_t f = 0; f < one.frames(); ++f)
                sum.channels[c][start + f] += one.channels[c][f];
    }
    CHECK(audio.channels == sum.channels);
    for (int repeat = 0; repeat < 3; ++repeat)
        CHECK(requireValue(music::render(program)).channels == audio.channels);
    // Effects and a separate send bus stay deterministic too.
    const auto wet = rig.program(std::string(heavyScore) + "echo(seconds(.3),.4,.3) room(1.5,.25)");
    const auto first = requireValue(music::render(wet));
    CHECK(requireValue(music::render(wet)).channels == first.channels);
}

TEST_CASE("music: a long score reports the earliest failing note and honours cancellation") {
    Rig rig;
    rig.context.length = 36;
    const auto program = rig.program(std::string(heavyScore) +
                                     "local first = instrument('First', sine(pitch)/(t-1.25))\n"
                                     "local second = instrument('Second', sine(pitch)/(t-.01))\n"
                                     "play(first, 1, 60, 3)\n"
                                     "play(second, 20, 60, 3)\n");
    // The second note fails sooner after its onset, but the first note
    // precedes it in event order, as on one thread.
    for (int repeat = 0; repeat < 5; ++repeat) {
        const auto error = requireError(music::render(program));
        CHECK(error.code == "music.signal");
        REQUIRE(error.loc);
        CHECK(error.loc->line == 8);
    }

    const auto clean = rig.program(heavyScore);
    int calls = 0;
    const auto cancelled = requireError(music::render(clean, [&] { return ++calls > 3; }));
    CHECK(cancelled.code == "job.cancelled");
}
// docs/specs/music-graph-reuse.md
const music::detail::Plan& planOf(const music::Program& p) {
    return music::detail::Inspector::plan(p);
}
std::string loop(std::string_view body, int notes = 8000) {
    return "for i = 0, " + std::to_string(notes - 1) + " do\n" + std::string(body) + "\nend\n";
}
constexpr auto kInline =
    "  play(sine(pitch) * decay(.1) + sine(pitch * 2) * decay(.05), i * 0.0005, 60, 0.0005)";

TEST_CASE("music reuse: below the node limit every construction keeps its id and voice") {
    Rig r;
    const auto p = r.program(loop(kInline, 100));
    const auto& plan = planOf(p);
    // Five inputs, then eleven nodes per note: nothing is shared or renumbered.
    CHECK(plan.wiring->nodes.size() == 5 + 100 * 11);
    REQUIRE(plan.voices.size() == 100);
    for (std::size_t i = 0; i < 100; ++i) {
        CHECK(plan.eventVoice[i] == static_cast<int>(i));
        CHECK(plan.voices[i].original == static_cast<int>(5 + 11 * i + 10));
    }
    const auto first = requireValue(music::trace(p, std::size_t{0}));
    const auto second = requireValue(music::trace(p, std::size_t{1}));
    CHECK(first.stages.front().id != second.stages.front().id);
}

TEST_CASE("music reuse: an 8000-note voice built inside the loop plays like the hoisted one") {
    Rig r;
    const auto inline_ = r.program(loop(kInline));
    const auto hoisted =
        r.program("local v = sine(pitch) * decay(.1) + sine(pitch * 2) * decay(.05)\n" +
                  loop("  play(v, i * 0.0005, 60, 0.0005)"));
    const auto& plan = planOf(inline_);
    CHECK(plan.wiring->nodes.size() <= 32768 + 5);
    CHECK(plan.score.events.size() == 8000);
    // Later notes reuse the first note's nodes and voice, as if hoisted.
    CHECK(plan.voices.size() < 3000);
    CHECK(plan.eventVoice.back() == plan.eventVoice.front());
    CHECK(inline_.score().work == hoisted.score().work);
    CHECK(requireValue(music::render(inline_)).channels ==
          requireValue(music::render(hoisted)).channels);
    // A different value at the same site is a different signal.
    const auto alternating = r.program(loop(
        "  play(sine(pitch) * decay(i % 2 == 0 and .1 or .2), i * 0.0005, 60 + i % 2, 0.0005)"));
    const auto two =
        r.program("local a, b = sine(pitch) * decay(.1), sine(pitch) * decay(.2)\n" +
                  loop("  play(i % 2 == 0 and a or b, i * 0.0005, 60 + i % 2, 0.0005)"));
    const auto& alt = planOf(alternating);
    CHECK(alt.eventVoice[7998] != alt.eventVoice[7999]);
    CHECK(alt.unison == planOf(two).unison);
    CHECK(requireValue(music::render(alternating)).channels ==
          requireValue(music::render(two)).channels);
}

TEST_CASE("music reuse: separate calls, noise and named instruments are never merged") {
    Rig r;
    // Two identical calls on one line are two sites: a stage edit can tell
    // them apart, and an edit that would change many notes is still refused.
    const auto twin = loop(
        "  play(sine(pitch) * decay(.1), i * .0008, 60, .0004) play(sine(pitch) * decay(.1), i * "
        ".0008, 62, .0004)",
        5000);
    const auto p = r.program(twin);
    const auto& plan = planOf(p);
    CHECK(plan.wiring->nodes.size() <= 32768 + 5);
    const auto& last = plan.voices[plan.eventVoice[9999]];
    const auto& before = plan.voices[plan.eventVoice[9998]];
    CHECK(last.original != before.original);
    CHECK(plan.voices[plan.eventVoice[9997]].original == last.original);
    const auto path = requireValue(music::trace(p, std::size_t{9999}));
    const auto stage = std::find_if(path.stages.begin(), path.stages.end(),
                                    [](const auto& s) { return s.op == "sine"; });
    REQUIRE(stage != path.stages.end());
    CHECK(
        requireError(music::tryStage(twin, r.context, std::size_t{9999}, stage->id, "saw")).code ==
        "music.stage");
    // Every noise() is its own source, so a noisy voice built per note
    // still reaches the node limit.
    const auto noisy = requireError(music::compile(
        loop("  play((noise() + noise()) * decay(.1), i * 0.0005, 60, 0.0005)"), r.context));
    CHECK(noisy.code == "music.limit");
    CHECK(noisy.hint.find("before the loop") != std::string::npos);
    // Naming a signal that stands in for an earlier one would name both.
    constexpr auto helper =
        "local function v() return sine(pitch) * decay(.1) + sine(pitch * 2) * decay(.05) end\n";
    const auto late = requireError(
        music::compile(std::string(helper) + loop("  play(v(), i * 0.0005, 60, 0.0005)") +
                           "local lead = instrument('Lead', v())\nplay(lead, 0, 60, 1)",
                       r.context));
    CHECK(late.code == "music.instrument");
    REQUIRE(late.loc);
    CHECK(late.loc->line == 5);
    // A named signal is never reused for an unnamed one.
    const auto early =
        r.program(std::string(helper) + "local lead = instrument('Lead', v())\n" +
                  loop("  play(v(), i * 0.0005, 60, 0.0005)") + "play(lead, 3, 60, .5)");
    const auto& events = early.score().events;
    CHECK(std::count_if(events.begin(), events.end(),
                        [](const auto& e) { return e.instrument == "Lead"; }) == 1);
    CHECK(events.back().instrument == "Lead");
    CHECK(events[7999].instrument.empty());
    const auto& ep = planOf(early);
    CHECK(ep.voices[ep.eventVoice[7999]].original != ep.voices[ep.instruments.at("Lead")].original);
}

TEST_CASE("music signals: registry bindings keep input ids, arity hints and special cases") {
    using music::detail::Op;
    Rig r;
    const auto p = r.program(
        "local s = stereo(sine(pitch), -saw(velocity))\n"
        "emit(bandpass(s, 800) + lowpass(noise(), 300, 2) + resonate(noise(), 440, .2) *\n"
        "     adsr(.01, .1, .5, .2) + pan(sine(offset), t) - pressure, 0, 1)");
    const auto& nodes = planOf(p).wiring->nodes;
    // The pre-bound inputs come first, in Op order.
    REQUIRE(nodes.size() > 5);
    CHECK(nodes[0].op == Op::Time);
    CHECK(nodes[1].op == Op::Pitch);
    CHECK(nodes[2].op == Op::Velocity);
    CHECK(nodes[3].op == Op::Offset);
    CHECK(nodes[4].op == Op::Pressure);
    const auto count = [&](Op op) {
        return std::ranges::count(nodes, op, &music::detail::Node::op);
    };
    CHECK(count(Op::Neg) == 1);  // the unary minus ignores Lua's dummy operand
    CHECK(count(Op::Stereo) >= 1);
    CHECK(count(Op::ResonantLowpass) >= 1);
    CHECK(std::ranges::any_of(nodes,
                              [](const auto& n) { return n.op == Op::Bandpass && n.implicitQ; }));
    CHECK(
        std::ranges::any_of(nodes, [](const auto& n) { return n.op == Op::Resonate && n.d < 0; }));
    CHECK(std::ranges::any_of(nodes, [](const auto& n) {
        return n.op == Op::Adsr && n.x == .01 && n.y == .1 && n.z == .5 && n.w == .2;
    }));
    const auto error = [&](std::string_view source) {
        return requireError(music::compile(source, r.context));
    };
    for (const auto& [source, message] : std::initializer_list<std::pair<const char*, const char*>>{
             {"emit(sine(), 0, 1)", "expected one signal or number"},
             {"emit(min(1), 0, 1)", "expected two signals or numbers"},
             {"emit(noise(1), 0, 1)", "use noise()"},
             {"emit(lowpass(t), 0, 1)", "use filter(signal, frequency_hz [, Q])"},
             {"emit(stereo(t), 0, 1)", "use stereo(left, right)"},
             {"emit(adsr(1, 1, 1), 0, 1)",
              "use adsr(attack_seconds, decay_seconds, sustain_level, release_seconds)"},
             {"emit(formant(1, 2), 0, 1)", "use formant(frequency_hz, centre_hz, width_hz)"},
             {"emit(resonate(t, 1), 0, 1)",
              "use resonate(excitation, frequency_hz, ring_seconds [, strike])"},
         }) {
        CAPTURE(source);
        const auto e = error(source);
        CHECK(e.code == "music.arguments");
        CHECK(e.message.find(message) != std::string::npos);
    }
    CHECK(error("emit(stereo(stereo(t, t), t), 0, 1)").code == "music.stereo");
    CHECK(error("emit(pan(t, stereo(t, t)), 0, 1)").code == "music.stereo");
}

TEST_CASE("music capture: rendering one signal again charges no further expansion") {
    Rig r;
    r.context.inspectOnly = true;
    constexpr auto big = "local s = 0\nfor k = 1, 250 do s = s + sine(pitch * k) end\n";
    const auto p = r.program(std::string(big) +
                             "for i = 1, 200 do buffer.render(s, .001) end\nreport('n', 1)");
    CHECK(p.score().bufferStats.created == 200);
    // Different signals still count against the limit, one by one.
    CHECK(requireError(
              music::compile(std::string(big) + "for i = 1, 200 do buffer.render(s * i, .001) end",
                             r.context))
              .code == "music.limit");
}

// Overlapping notes, some with their own send level, light enough for a
// Debug build. The test hook forces the helper path whatever the machine.
constexpr auto lightScore = R"(
local f = pitch * (1 + .004*drift(.5))
local v = instrument("Light", lowpass(saw(f) + .2*noise(), 900 + 1800*velocity)
    * adsr(.02,.2,.6,.2) * .1)
for i = 0, 11 do
    play(v, i*.25, 40 + (i*5)%24, 1, {velocity=rand(.4,1), pan=rand(-.8,.8), send=i%3 == 0 and .3 or 1})
end
)";

TEST_CASE("music: forced helper threads reproduce the one-thread render bit for bit") {
    Rig rig;
    rig.context.length = 8;
    for (const auto* tail : {"", "echo(seconds(.3),.4,.3) room(1.5,.25)"}) {
        CAPTURE(tail);
        const auto program = rig.program(std::string(lightScore) + tail);
        REQUIRE(program.score().events.size() == 12);
        audio::AudioData reference;
        {
            music::detail::ParallelRenderTest serial(0);
            reference = requireValue(music::render(program));
            CHECK(serial.renders == 0);
        }
        for (unsigned helpers : {2u, 3u, 8u}) {
            CAPTURE(helpers);
            music::detail::ParallelRenderTest forced(helpers);
            for (int repeat = 0; repeat < 3; ++repeat)
                CHECK(requireValue(music::render(program)).channels == reference.channels);
            CHECK(forced.renders == 3);
            CHECK(forced.rendered > 0);
        }
    }
}

TEST_CASE("music: forced helper threads report the earliest failing note") {
    Rig rig;
    rig.context.length = 8;
    const auto program = rig.program(std::string(lightScore) +
                                     "local first = instrument('First', sine(pitch)/(t-.25))\n"
                                     "local second = instrument('Second', sine(pitch)/(t-.01))\n"
                                     "play(first, .5, 60, 1)\n"
                                     "play(second, 6, 60, 1)\n");
    // The second note fails sooner after its onset, but the first note
    // precedes it in event order, as on one thread.
    for (unsigned helpers : {0u, 2u, 3u}) {
        CAPTURE(helpers);
        music::detail::ParallelRenderTest forced(helpers);
        for (int repeat = 0; repeat < 3; ++repeat) {
            const auto error = requireError(music::render(program));
            CHECK(error.code == "music.signal");
            REQUIRE(error.loc);
            CHECK(error.loc->line == 8);
        }
    }
}

TEST_CASE("music: forced helper threads honour cancellation, even with every note ready") {
    Rig rig;
    rig.context.length = 8;
    const auto program = rig.program(lightScore);
    const auto events = program.score().events.size();
    const auto caller = std::this_thread::get_id();

    // Cancelled before the first note: no note is added.
    {
        music::detail::ParallelRenderTest forced(2);
        int calls = 0;
        bool elsewhere = false;
        const auto error = requireError(music::render(program, [&] {
            elsewhere |= std::this_thread::get_id() != caller;
            return ++calls > 0;
        }));
        CHECK(error.code == "job.cancelled");
        CHECK(forced.renders == 1);
        CHECK_FALSE(elsewhere);
    }
    // Cancelled once every note waits in the ready queue: the mixdown still
    // stops at its next note. The first poll waits for the helpers, so the
    // queue is full whatever the timing.
    {
        music::detail::ParallelRenderTest forced(2);
        int calls = 0;
        bool elsewhere = false;
        const auto error = requireError(music::render(program, [&] {
            elsewhere |= std::this_thread::get_id() != caller;
            if (++calls == 1) {
                while (forced.rendered.load(std::memory_order_acquire) < events)
                    std::this_thread::yield();
                return false;
            }
            return true;
        }));
        CHECK(error.code == "job.cancelled");
        CHECK(forced.renders == 1);
        CHECK(forced.rendered == events);
        // One poll per note at most: the first note, then the second note's.
        CHECK(calls == 2);
        CHECK_FALSE(elsewhere);
    }
    // A cancellation that never comes leaves the render whole.
    {
        music::detail::ParallelRenderTest forced(3);
        int calls = 0;
        const auto audio = requireValue(music::render(program, [&] { return ++calls < 0; }));
        CHECK(audio.frames() > 0);
        CHECK(calls >= static_cast<int>(events));
    }
}
}  // namespace

// inlet(name, min, max, default) lowers to knob(name, default, min, max)
// (docs/specs/music-inlets.md).
TEST_CASE("music: an inlet is exactly the knob it lowers to") {
    Rig r;
    const auto voice = [](const char* declaration) {
        return std::string("local ring=") + declaration + R"(
local v=instrument("Droplet",sine(pitch)*decay(ring))
play(v,0,62,1) play(v,.5,69,1)
)";
    };
    const auto knob = r.program(voice("knob('Ring',.28,.05,.8)"));
    const auto inlet = r.program(voice("inlet('Ring',.05,.8,.28)"));
    CHECK(inlet.score().controls == knob.score().controls);
    REQUIRE(inlet.score().controls.size() == 1);
    CHECK(inlet.score().controls[0].signal);
    const auto a = requireValue(music::instrument(knob));
    const auto b = requireValue(music::instrument(inlet));
    CHECK(b.id == a.id);
    CHECK(b.script == a.script);
    CHECK(b.source == a.source);
    CHECK(b.fingerprint == a.fingerprint);
    CHECK(b.parameters == a.parameters);
    // The portable voice source is spelled with knob, so any reader of
    // voice.lua sees the same declaration whichever spelling the score used.
    const auto portable = requireValue(music::voiceSource(inlet));
    CHECK(portable == requireValue(music::voiceSource(knob)));
    CHECK(portable.find("inlet") == std::string::npos);
    const auto heard = requireValue(music::render(inlet));
    CHECK(heard.channels == requireValue(music::render(knob)).channels);
    // A rack value overrides the default just as it does for the knob.
    r.context.controls["Ring"] = .6;
    const auto moved = requireValue(music::compile(voice("inlet('Ring',.05,.8,.28)"), r.context));
    CHECK(moved.score().controls[0].value == .6);
    CHECK(
        moved.score().controls ==
        requireValue(music::compile(voice("knob('Ring',.28,.05,.8)"), r.context)).score().controls);
    r.context.controls["Ring"] = .9;
    const auto outside = requireError(music::compile(voice("inlet('Ring',.05,.8,.28)"), r.context));
    CHECK(outside.code == "music.control");
    CHECK(outside.path == "/controls/Ring");
}

TEST_CASE("music: an inlet checks its declaration in its own argument order") {
    Rig r;
    const auto refuse = [&](const char* declaration, const char* code, const char* says) {
        CAPTURE(declaration);
        const auto error =
            requireError(music::compile(std::string("-- inlet\nlocal x=") + declaration +
                                            "\nplay(instrument('V',sine(pitch)*x),0,60,1)",
                                        r.context));
        CHECK(error.code == code);
        CHECK(error.path == "/source");
        CHECK_FALSE(error.hint.empty());
        CHECK(error.message.find(says) != std::string::npos);
        REQUIRE(error.loc);
        CHECK(error.loc->line == 2);
    };
    refuse("inlet('X',0,1)", "music.arguments", "inlet(name, min, max, default)");
    refuse("inlet('X',0,1,.5,2)", "music.arguments", "inlet(name, min, max, default)");
    refuse("inlet(1,0,1,.5)", "music.arguments", "expected a name");
    refuse("inlet('',0,1,.5)", "music.arguments", "1 to 64");
    refuse("inlet('X','0',1,.5)", "music.arguments", "finite number");
    refuse("inlet('X',0,1/0,.5)", "music.arguments", "finite number");
    refuse("inlet('X',0,1,0/0)", "music.arguments", "finite number");
    refuse("inlet('X',1,1,1)", "music.control", "min < max");
    refuse("inlet('X',1,0,.5)", "music.control", "min < max");
    refuse("inlet('X',0,1,2)", "music.control", "[min, max]");
    // The knob order is not silently accepted: default .5 below min 1.
    refuse("inlet('X',.5,0,1)", "music.control", "min < max");
    refuse("inlet('X',0,2,-1)", "music.control", "[min, max]");
    // One namespace with knob and control: declare each name once.
    refuse("knob('X',.5,0,1) local y=inlet('X',0,1,.5)", "music.control",
           "declare each control once");
    refuse("inlet('X',0,1,.5) local y=control('X',.5,0,1)", "music.control",
           "declare each control once");
    // Like a knob it is a signal for a voice, not a score value.
    CHECK(requireError(music::compile("note(0,60,1) inlet('x',0,1,.1)", r.context)).code ==
          "music.output");
}

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio

#include <doctest/doctest.h>
#include <supple/music/music.h>
#include <supple/music/trace.h>
#include <supple/test/result.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <numbers>
#include <string>

using namespace supple;

namespace {
constexpr double kTau = 2 * std::numbers::pi;
struct Rig {
    time::TimeMap tempo;
    music::Context context{tempo, {}, 48000, 0, 1, 1, {}};
    music::Program build(std::string_view code) const {
        return requireValue(music::compile(code, context));
    }
    audio::AudioData hear(std::string_view code) const {
        return requireValue(music::render(build(code)));
    }
    std::shared_ptr<audio::AudioData> input(int length, int rate = 48000) {
        auto sound = std::make_shared<audio::AudioData>();
        sound->sampleRate = rate;
        sound->channels.emplace_back(length);
        context.input = sound;
        return sound;
    }
};
}  // namespace

TEST_CASE("music harmonics: independent sine and cosine weights follow the same pitch changes") {
    // A slow glissando to close to Nyquist and back through zero. Compare
    // every frame with direct sines, including the top 4% fade per term.
    for (const double rate : {8000., 44100., 48000., 96000., 384000.}) {
        CAPTURE(rate);
        Rig r;
        r.context.sampleRate = rate;
        auto audio = r.hear(R"(
local w={}
for i=1,64 do w[i]={.01*i, -.05/i} end
emit(harmonics(stereo(260+160*t,31000-105000*t),w),0,1,1))");
        REQUIRE(audio.channelCount() == 2);
        for (int ch : {0, 1}) {
            CAPTURE(ch);
            double turn = 0, delta = 0;
            for (int i = 0; i < rate * .46; ++i) {
                const double t = i / rate;
                const double f = ch == 0 ? 260 + 160 * t : 31000 - 105000 * t;
                double expected = 0;
                for (int h = 1; h <= 64; ++h) {
                    const double angle = kTau * h * turn;
                    const double fade = std::clamp((.49 - std::abs(f) * h / rate) / .04, 0., 1.);
                    if (fade == 0) break;
                    expected += fade * (.01 * h * std::sin(angle) - .05 / h * std::cos(angle));
                }
                const double sample = static_cast<double>(audio.channels[ch][i]);
                delta = std::max(delta, std::abs(expected - sample));
                turn += std::clamp(f / rate, -.5, .5);
                turn -= std::floor(turn);
            }
            CHECK(delta < 1.1e-6);
        }
    }
}

TEST_CASE("music harmonics: a hand drawn series is immutable and can be played backwards") {
    Rig r;
    auto a = r.hear(R"(
local h={1,-.25,{0, .12}}
local tone=harmonics(-312.5,h)
h[3][2]=1
h[1],h[2]=nil,0
emit(tone,0,1,1))");
    auto b = r.hear("emit(sine(-312.5)-.25*sine(-625)+.12*cos(tau*937.5*t),0,1,1)");
    double delta = 0;
    for (std::size_t i = 0; i < a.frames(); ++i)
        delta = std::max(delta, std::abs(static_cast<double>(a.channels[0][i] - b.channels[0][i])));
    CHECK(delta < 2e-7);
    CHECK(a.channels[0][0] == .12f);
    CHECK(r.hear("emit(harmonics(440,{1}),0,1)").channels ==
          r.hear("emit(sine(440),0,1)").channels);
}

TEST_CASE("music harmonics: recover a period, including phase, without the mean or Nyquist") {
    Rig r;
    auto sound = r.input(122, 24000);
    auto& x = sound->channels[0];
    for (int i = 0; i < 120; ++i) {
        const auto phase = kTau * i / 120;
        x[i + 2] = static_cast<float>(.13 + .6 * std::sin(phase) - .16 * std::cos(phase * 8) -
                                      .27 * std::sin(phase * 19) + .09 * std::cos(phase * 19) +
                                      .32 * (i % 2 ? -1 : 1));
    }
    // Capture the last 120 frames, half the rate of the score. Put the
    // fundamental and one pair of weights under direct Lua control.
    auto y = r.hear(R"(
local w=cycle(2.1/input_rate,1/200,64,2)
assert(#w==59)
local function near(a,b) return math.abs(a-b)<.0000001 end
for n,pair in ipairs(w) do
    assert(near(pair[1], n==1 and .6 or n==19 and -.27 or 0))
    assert(near(pair[2], n==8 and -.16 or n==19 and .09 or 0))
end
local old=harmonics(400,w)
w[1]=0
w[8][2]=-.08
emit(stereo(old,harmonics(400,w)),0,1,1)
)");
    double delta = 0;
    for (int i = 0; i < 23000; ++i) {
        const double dc = static_cast<double>(x[i % 120 + 2]) - .13 - .32 * (i % 2 ? -1 : 1);
        const double phase = i % 120 * kTau / 120.;
        const double changed = dc - .6 * std::sin(phase) + .08 * std::cos(phase * 8);
        delta = std::max({delta, std::abs(dc - static_cast<double>(y.channels[0][i])),
                          std::abs(changed - static_cast<double>(y.channels[1][i]))});
    }
    CHECK(delta < 2e-7);
}

TEST_CASE("music harmonics: one odd cycle can include a different last harmonic on each side") {
    Rig r;
    auto x = r.input(129, 44100);
    x->channels.emplace_back(129);
    for (int i = 0; i < 129; ++i) {
        x->channels[0][i] = static_cast<float>(std::sin(kTau * 64 * i / 129));
        x->channels[1][i] = static_cast<float>(.4 * std::cos(kTau * 64 * i / 129));
    }
    r.build(R"(
local d=input_seconds
assert(#cycle(0,d)==32 and #cycle(0,d,3)==3)
local a=cycle(0,d,64,1)[64]
local b=cycle(0,d,64,2)[64]
local c=cycle(0,d,64)[64]
assert(math.abs(a[1]-1)<1e-6 and math.abs(a[2])<1e-6)
assert(math.abs(b[1])<1e-6 and math.abs(b[2]-.4)<1e-6)
assert(math.abs(c[1]-.5)<1e-6 and math.abs(c[2]-.2)<1e-6)
emit(harmonics(240,cycle(0,d,64)),0,.5))");
}

TEST_CASE(
    "music harmonics: reading a pitch from audio and holding it through release travels as "
    "weights") {
    Rig r;
    auto wave = r.input(44100, 44100);
    for (int i = 0; i < 44100; ++i)
        wave->channels[0][i] = static_cast<float>(.25 * std::sin(kTau * 13 * i / 44100) +
                                                  .5 * std::cos(kTau * 17 * i / 44100));
    const auto p = r.build(R"(
local settings=cycle(0,1,64)
local level=knob("Level",.6,.2,1)
local w=instrument("Postcard",harmonics(pitch/2,settings)*level*adsr(.001,.04,.61,.28),
  {words={bright={Level=.4},plain={}}})
play(w,0,59,.3,{word="bright"}))");
    const auto file = requireValue(music::voiceSource(p));
    CHECK(file.find("harmonics(") != std::string::npos);
    CHECK(file.find("cycle(") == std::string::npos);
    const auto live = requireValue(music::instrument(p));
    CHECK_FALSE(live.material);
    Rig second;
    second.context.allowInstrumentOnly = true;
    const auto copy = second.build(file);
    const auto cv = requireValue(music::instrument(copy));
    CHECK(live.script == cv.script);
    CHECK(live.id == cv.id);
    for (const int pitch : {21, 45, 62, 85, 96}) {
        music::KeyPress stroke{pitch, "Postcard", .69, .25, "bright"};
        CHECK(requireValue(music::renderKey(p, stroke)).channels ==
              requireValue(music::renderKey(copy, stroke)).channels);
    }
    const auto path = requireValue(music::trace(p, std::size_t{0}, 12, .05));
    const auto hit = std::find_if(path.stages.begin(), path.stages.end(),
                                  [](const auto& v) { return v.op == "harmonics"; });
    REQUIRE(hit != path.stages.end());
    CHECK(hit->sound);
    CHECK(hit->listen);
    CHECK(hit->peak > .35);
    REQUIRE(hit->inputs.size() == 1);
    CHECK(hit->inputs[0].unit == "Hz");
    CHECK(hit->inputs[0].value == doctest::Approx(123.4708253));
}

TEST_CASE(
    "music harmonics: identical shapes share one oscillator and count against the work budgets") {
    Rig r;
    const auto p = r.build(R"(
local x=harmonics(pitch,{1,-.3,{.1,.25}})
local y=harmonics(pitch,{{1,0},{-.3,0},{.1,.25}})
local sound=instrument("Shell",x+y)
play(sound,0,69,.5))");
    // Pitch, one bank of three harmonics and one addition.
    CHECK(p.score().instrumentNodes.at("Shell") == 1 + 4 + 1);
    CHECK(p.score().work == 12000 * 6);
    r.context.length = 200;
    constexpr auto longHold = R"(
local w={}
for i=1,64 do w[i]=.12/i end
local sum=0
for n=1,9 do sum=sum+harmonics(pitch*n,w) end
local v=instrument("Crowd",sum*adsr(.01,0,1,60))
play(v,0,24,32))";
    CHECK(requireError(music::compile(longHold, r.context)).code == "music.limit");
    r.context.inspectOnly = true;
    const auto distant = r.build(longHold);
    CHECK(requireError(music::instrument(distant)).code == "music.instrument");
    CHECK(requireError(music::renderKey(distant, {24, "Crowd", 1, 8})).code == "music.limit");
}

TEST_CASE("music harmonics: reject ambiguous or oversized spectra and out-of-range captures") {
    Rig r;
    CHECK(requireError(music::compile("cycle(0,.01)", r.context)).code == "music.input");
    r.input(48000);
    for (const auto* expr : {"cycle()",
                             "cycle(0)",
                             "cycle(0,.5,65)",
                             "cycle(0,1,0)",
                             "cycle(-.1,.2)",
                             "cycle(.999,.03)",
                             "cycle(0,.00002)",
                             "cycle(0,1e89)",
                             "cycle(0,.12,2.5)",
                             "cycle(0,.2,5,3)",
                             "cycle(0,.2,5,1,2)",
                             "harmonics()",
                             "harmonics({},1)",
                             "harmonics(110,{},1)",
                             "harmonics(110,{})",
                             "harmonics(110,1)",
                             "harmonics(110,{[0]=1})",
                             "harmonics(110,{[1]=1,[3]=2})",
                             "harmonics(110,{1,bad=1})",
                             "harmonics(110,{{1}})",
                             "harmonics(110,{{0,0,1}})",
                             "harmonics(110,{{1,1,x=.1}})",
                             "harmonics(110,{1,'2'})",
                             "harmonics(110,{1,t})",
                             "harmonics(110,{{1,0/0}})",
                             "harmonics(110,{1/0})",
                             "local t={} for i=1,65 do t[i]=i end harmonics(110,t)"}) {
        CAPTURE(expr);
        const auto e =
            requireError(music::compile(std::string(expr) + "\nemit(sine(220),0,1)", r.context));
        CHECK(e.path == "/source");
        CHECK_FALSE(e.hint.empty());
        CHECK_FALSE(e.message.empty());
    }
    for (const auto* script :
         {"for i=1,33 do harmonics(220,{i}) end", "for i=1,3 do cycle(0,1,64) end",
          "for i=1,512 do cycle(0,.003,1) end partials(0,.01)",
          "local p={1,2} for i=3,150000 do p[i]=i end for i=3,150000 do p[i]=nil end "
          "local h={} for i=1,64 do h[i]=p end harmonics(440,h)"}) {
        CAPTURE(script);
        CHECK(requireError(music::compile(script, r.context)).code == "music.limit");
    }
    int polls = 0;
    CHECK(requireError(music::compile("cycle(0,1,64)", r.context, [&] {
              return ++polls >= 10;
          })).code == "job.cancelled");
}

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Add the harmonics up one sine at a time. Use a closed form for the phase
// of a steady pitch and a running total of cycles for a moving one.
#include <supple/music/music.h>

#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <numbers>
#include <string>
#include <string_view>
#include <vector>

using namespace supple;

namespace {
constexpr double kTurn = 2 * std::numbers::pi;
constexpr double kRates[] = {44100, 48000, 96000};
// Relative to the larger of one and the expected peak. Either side may keep
// or drop a harmonic exactly four widths out, at a level of exp(-16).
constexpr double kClose = 1e-6;

using Samples = std::vector<double>;
struct Setting {
    double hz, centre, width;
};

std::string num(double x) {
    char text[40];
    std::snprintf(text, sizeof text, "%.17g", x);
    return text;
}
std::string call(const std::string& hz, const std::string& centre, const std::string& width) {
    return "formant(" + hz + "," + centre + "," + width + ")";
}
std::string call(const Setting& s) { return call(num(s.hz), num(s.centre), num(s.width)); }

struct Rig {
    time::TimeMap tempo;  // 120 bpm, a beat is half a second
    music::Context context{tempo, {}, 48000, 0, 4, 1, {}};
    explicit Rig(double rate = 48000) { context.sampleRate = rate; }

    double rate() const { return context.sampleRate; }
    music::Program program(std::string_view source) const {
        return requireValue(music::compile(source, context));
    }
    audio::AudioData hear(std::string_view source) const {
        return requireValue(music::render(program(source)));
    }
    // One unity-gain note from the beginning, without its 2 ms end taper.
    std::vector<Samples> pair(const std::string& signal, double beats = 1) const {
        const auto audio = hear("emit(" + signal + ",0," + num(beats) + ",1)");
        const auto length = static_cast<std::ptrdiff_t>(std::llround(beats * .5 * rate()) -
                                                        std::ceil(.003 * rate()));
        REQUIRE(audio.channels.size() == 2);
        REQUIRE(static_cast<std::ptrdiff_t>(audio.frames()) > length);
        std::vector<Samples> out;
        for (const auto& channel : audio.channels)
            out.emplace_back(channel.begin(), channel.begin() + length);
        return out;
    }
    Samples mono(const std::string& signal, double beats = 1) const {
        return pair(signal, beats)[0];
    }
    // Zero before this frame of the note and one from there on.
    std::string from(int frame) const {
        return "min(1,max(0,(t+(" + num((.5 - frame) / rate()) + "))*1e9))";
    }
    std::string during(int begin, int end) const {
        return "(" + from(begin) + "-" + from(end) + ")";
    }
    bool isDuring(double time, int begin, int end) const {
        return time * rate() > begin - .5 && time * rate() < end - .5;
    }
};

double peak(const Samples& x, std::size_t begin = 0, std::size_t end = std::size_t(-1)) {
    double top = 0;
    for (std::size_t i = begin; i < std::min(end, x.size()); ++i)
        top = std::max(top, std::abs(x[i]));
    return top;
}

double gap(const Samples& a, const Samples& b) {
    REQUIRE(a.size() == b.size());
    double worst = 0;
    for (std::size_t i = 0; i < a.size(); ++i) worst = std::max(worst, std::abs(a[i] - b[i]));
    return worst;
}

// The output is in single precision, so a loud sum has a larger rounding error.
double miss(const Samples& heard, const Samples& expected) {
    return gap(heard, expected) / std::max(1., peak(expected));
}

Samples sum(const Samples& a, const Samples& b) {
    REQUIRE(a.size() == b.size());
    Samples out(a);
    for (std::size_t i = 0; i < out.size(); ++i) out[i] += b[i];
    return out;
}

// One sample of the definition with the controls already in range.
double harmonics(double f, double centre, double width, double cycles, double rate) {
    const double low = centre - 4 * width, high = centre + 4 * width, top = .49 * rate;
    if (low > top) return 0;
    double out = 0;
    for (int h = std::max(1, static_cast<int>(low / f)); h * f < top && h * f <= high; ++h) {
        if (h * f < low) continue;
        const double away = (h * f - centre) / width;
        const double fade = std::clamp((top - h * f) / (.04 * rate), 0., 1.);
        const double turns = h * cycles;
        out += std::exp(-away * away) * fade * std::sin(kTurn * (turns - std::floor(turns)));
    }
    return out;
}

Samples steady(std::size_t frames, double rate, const Setting& s) {
    const double f = std::clamp(s.hz, 10., rate / 2);
    const double centre = std::max(0., s.centre), width = std::clamp(s.width, 1., 8 * f);
    Samples out(frames);
    for (std::size_t i = 0; i < frames; ++i)
        out[i] = harmonics(f, centre, width, f * static_cast<double>(i) / rate, rate);
    return out;
}

struct Moving {
    std::function<double(double)> hz, centre, width;
    Samples run(std::size_t frames, double rate) const {
        Samples out(frames);
        double cycles = 0;
        for (std::size_t i = 0; i < frames; ++i) {
            const double time = static_cast<double>(i) / rate;
            const double f = std::clamp(hz(time), 10., rate / 2);
            out[i] = harmonics(f, std::max(0., centre(time)), std::clamp(width(time), 1., 8 * f),
                               cycles, rate);
            // A large unwrapped phase loses precision on every addition,
            // magnified by up to several thousand on high partials.
            cycles = std::remainder(cycles + f / rate, 1.);
        }
        return out;
    }
};

std::function<double(double)> fixed(double value) {
    return [value](double) { return value; };
}
double wave(double hz, double time) { return std::sin(kTurn * hz * time); }

TEST_CASE("music formant: a steady tone is the direct sum of its harmonics at every rate") {
    for (double rate : kRates) {
        CAPTURE(rate);
        const Rig r(rate);
        for (const auto& s : {
                 Setting{110, 730, 90},
                 Setting{146.8323839587038, 1090.7, 133.3},
                 Setting{82.40688922821748, 0, 300},
                 Setting{261.6255653005986, 2440, 1700},
                 Setting{1234.567, 5000, 2500},
                 Setting{30.25, 900, 242},        // 61 harmonics
                 Setting{10, .3 * rate, 80},      // far up a low series
                 Setting{55.5, .44 * rate, 400},  // into the top fade
             }) {
            CAPTURE(s.hz);
            CAPTURE(s.centre);
            CAPTURE(s.width);
            const auto x = r.mono(call(s), 2);
            REQUIRE(peak(x) > .1);
            CHECK(std::abs(x[0]) < 1e-9);
            CHECK(miss(x, steady(x.size(), rate, s)) < kClose);
        }
    }
}

TEST_CASE("music formant: a narrow band holds one harmonic with a Gaussian level") {
    for (double rate : kRates) {
        CAPTURE(rate);
        const Rig r(rate);
        for (double hz : {220.3, 440., 1733.21}) {
            CAPTURE(hz);
            for (int h : {1, 3, 7}) {
                CAPTURE(h);
                for (double detune : {0., .5, -1.}) {
                    CAPTURE(detune);
                    const auto x = r.mono(call({hz, h * hz + detune, 1}));
                    Samples expected(x.size());
                    for (std::size_t i = 0; i < x.size(); ++i)
                        expected[i] = std::exp(-detune * detune) *
                                      wave(h * hz, static_cast<double>(i) / rate);
                    CHECK(miss(x, expected) < kClose);
                }
            }
        }
        CHECK(miss(r.mono("formant(440,1320,1)"), r.mono("sine(1320)")) < kClose);
    }
}

TEST_CASE("music formant: a centre between harmonics sounds both or neither") {
    for (double rate : kRates) {
        CAPTURE(rate);
        const Rig r(rate);
        // The third harmonic is more than four widths away.
        const auto x = r.mono("formant(200.5,300.75,70)");
        const double level = std::exp(-std::pow(100.25 / 70, 2));
        Samples expected(x.size());
        for (std::size_t i = 0; i < x.size(); ++i) {
            const double time = static_cast<double>(i) / rate;
            expected[i] = level * (wave(200.5, time) + wave(401, time));
        }
        REQUIRE(peak(x) > .2);
        CHECK(miss(x, expected) < kClose);
        // A Gaussian alone would leave 3e-8 of each neighbour here.
        CHECK(peak(r.mono("formant(1000,1500,120)")) == 0);
        CHECK(peak(r.mono("formant(1000,1500,1)")) == 0);
        // There is no harmonic at zero.
        CHECK(peak(r.mono("formant(1000,0,200)")) == 0);
    }
}

TEST_CASE("music formant: high partials fade out below Nyquist") {
    for (double rate : kRates) {
        CAPTURE(rate);
        const Rig r(rate);
        for (double part : {.44, .455, .46, .47, .48, .489, .49, .495, .5, .7}) {
            CAPTURE(part);
            const double gain = std::clamp((.49 - part) / .04, 0., 1.);
            const auto x = r.mono(call({part * rate, part * rate, 1}), .5);
            Samples expected(x.size());
            for (std::size_t i = 0; i < x.size(); ++i)
                expected[i] = gain * std::sin(kTurn * part * static_cast<double>(i));
            CHECK(miss(x, expected) < kClose);
            if (part > .4901) CHECK(peak(x) == 0);
        }
        // The band can reach down from beyond the last harmonic.
        for (double centre : {.46, .485, .5, .52}) {
            CAPTURE(centre);
            const Setting s{997.3, centre * rate, .035 * rate};
            const auto x = r.mono(call(s), .5);
            REQUIRE(peak(x) > .01);
            CHECK(miss(x, steady(x.size(), rate, s)) < kClose);
        }
        for (double centre : {rate, 1e9, 1e300}) {
            CAPTURE(centre);
            CHECK(peak(r.mono(call({440, centre, 100}), .5)) == 0);
        }
    }
}

TEST_CASE("music formant: each operand stops at its limits") {
    for (double rate : kRates) {
        CAPTURE(rate);
        const Rig r(rate);
        auto same = [&](const std::string& outside, const Setting& limit) {
            CAPTURE(outside);
            const auto x = r.mono(outside, .5);
            REQUIRE(peak(x) > .1);
            CHECK(miss(x, steady(x.size(), rate, limit)) < kClose);
        };
        for (const char* hz : {"10", "9.5", "0", "-440", "-1e300", "5*sin(t)"})
            same(call(hz, "300", "40"), {10, 300, 40});
        for (const char* centre : {"0", "-.5", "-700", "-1e300", "-t"})
            same(call("100", centre, "200"), {100, 0, 200});
        for (const char* width : {"1", ".5", "0", "-30", "-1e300", "t*0"})
            same(call("440", "880.6", width), {440, 880.6, 1});
        for (const char* width : {"800", "801", "1e6", "1e300"})
            same(call("100", "1500", width), {100, 1500, 800});
        // The widest band follows the limited pitch.
        same("formant(1,700,1e6)", {10, 700, 80});
        for (const char* hz : {"1e6", "1e300"})
            CHECK(peak(r.mono(call(hz, num(rate / 2), "1e6"), .5)) == 0);
    }
}

TEST_CASE("music formant: moving the centre or width never restarts the phase") {
    for (double rate : kRates) {
        CAPTURE(rate);
        const Rig r(rate);
        for (int frame : {1, 63, 64, 255, 256, 257, 511, 512, 5000}) {
            CAPTURE(frame);
            const double hz = 313.7;
            const auto step = r.from(frame);
            // From the second harmonic alone to the fifth alone.
            const auto x = r.mono(call(num(hz), num(2 * hz) + "+" + num(3 * hz) + "*" + step, "1"));
            const auto second = steady(x.size(), rate, {hz, 2 * hz, 1});
            const auto fifth = steady(x.size(), rate, {hz, 5 * hz, 1});
            const auto at = static_cast<std::ptrdiff_t>(frame);
            Samples expected(second.begin(), second.begin() + at);
            expected.insert(expected.end(), fifth.begin() + at, fifth.end());
            CHECK(miss(x, expected) < kClose);

            const auto y = r.mono(call(num(hz), "1500", "60+700*" + step));
            const auto narrow = steady(y.size(), rate, {hz, 1500, 60});
            const auto wide = steady(y.size(), rate, {hz, 1500, 760});
            expected.assign(narrow.begin(), narrow.begin() + at);
            expected.insert(expected.end(), wide.begin() + at, wide.end());
            CHECK(miss(y, expected) < kClose);
        }
    }
}

TEST_CASE("music formant: the phase keeps running while nothing sounds") {
    for (double rate : kRates) {
        CAPTURE(rate);
        const Rig r(rate);
        constexpr int kOff = 1000, kOn = 5801;  // an odd count, not a whole number of blocks
        const auto away = r.during(kOff, kOn);
        const Setting s{313.7, 940, 200};
        // Two different ways to silence it. One centre is out of reach and
        // the other falls between harmonics with a narrow band.
        for (const auto& quiet : {call("313.7", "940+1e6*" + away, "200"),
                                  call("313.7", "940-155*" + away, "200-199*" + away)}) {
            CAPTURE(quiet);
            const auto x = r.mono(quiet);
            auto expected = steady(x.size(), rate, s);
            std::fill(expected.begin() + kOff, expected.begin() + kOn, 0.);
            CHECK(peak(x, kOff, kOn) == 0);
            REQUIRE(peak(x, kOn) > .5);
            CHECK(miss(x, expected) < kClose);
        }
        // An excursion in pitch counts at the limited frequency. The high one
        // is silent at half a cycle per frame, so it returns upside down.
        for (double jump : {1e6, -1e6}) {
            CAPTURE(jump);
            const Moving trip{
                [&](double x) { return r.isDuring(x, kOff, kOn) ? 313.7 + jump : 313.7; },
                fixed(940), fixed(200)};
            const auto x = r.mono(call("313.7+" + num(jump) + "*" + away, "940", "200"));
            REQUIRE(peak(x, kOn) > .5);
            if (jump > 0) CHECK(peak(x, kOff, kOn) == 0);
            CHECK(miss(x, trip.run(x.size(), rate)) < kClose);
        }
    }
}

TEST_CASE("music formant: glides cross the audible range and both of its edges") {
    for (double rate : kRates) {
        CAPTURE(rate);
        const Rig r(rate);
        // From below 10 Hz to above Nyquist in half a second.
        const double rise = 2 * std::log(.6 * rate / 8);
        const std::string up = "8*exp(" + num(rise) + "*t)";
        const auto pitch = [=](double time) { return 8 * std::exp(rise * time); };

        const auto through = r.mono(call(up, "2500", "600"));
        REQUIRE(peak(through) > .5);
        CHECK(miss(through, Moving{pitch, fixed(2500), fixed(600)}.run(through.size(), rate)) <
              kClose);

        const auto follow = r.mono(call(up, "3*" + up, up));
        const Moving third{pitch, [&](double x) { return 3 * pitch(x); }, pitch};
        REQUIRE(peak(follow) > .5);
        CHECK(miss(follow, third.run(follow.size(), rate)) < kClose);

        // Sweep a band over a fixed series, then sweep both in opposite directions.
        const double span = 1.4 * rate;
        const std::string sweep = num(span) + "*t-300";
        const auto centre = [=](double time) { return span * time - 300; };
        const auto band = r.mono(call("97.31", sweep, "350"));
        REQUIRE(peak(band) > .5);
        CHECK(miss(band, Moving{fixed(97.31), centre, fixed(350)}.run(band.size(), rate)) < kClose);

        const std::string down = num(.6 * rate) + "*exp(" + num(-rise) + "*t)";
        const double start = .6 * rate;
        const Moving cross{[=](double time) { return start * std::exp(-rise * time); }, centre,
                           [](double time) { return 3000 * time - 200; }};
        const auto both = r.mono(call(down, sweep, "3000*t-200"));
        REQUIRE(peak(both) > .5);
        CHECK(miss(both, cross.run(both.size(), rate)) < kClose);
    }
}

TEST_CASE("music formant: slow and audio-rate controls take effect on every frame") {
    for (double rate : kRates) {
        CAPTURE(rate);
        const Rig r(rate);
        const Moving vibrato{[](double s) { return 196.5 + 6 * wave(5.5, s); },
                             [](double s) { return 900 + 500 * wave(3, s); },
                             [](double s) { return 150 + 100 * wave(2, s); }};
        const auto slow = r.mono(
            call("196.5+6*sin(tau*5.5*t)", "900+500*sin(tau*3*t)", "150+100*sin(tau*2*t)"), 2);
        REQUIRE(peak(slow) > .5);
        CHECK(miss(slow, vibrato.run(slow.size(), rate)) < kClose);

        const Moving fast{[](double s) { return 330 + 290 * wave(617, s); },
                          [](double s) { return 2000 + 1900 * wave(2371, s); },
                          [](double s) { return 500 + 450 * wave(1789, s); }};
        const auto x = r.mono(
            call("330+290*sin(tau*617*t)", "2000+1900*sin(tau*2371*t)", "500+450*sin(tau*1789*t)"));
        REQUIRE(peak(x) > .5);
        CHECK(miss(x, fast.run(x.size(), rate)) < kClose);

        // Every operand leaves its range at both ends.
        const Moving wide{[=](double s) { return rate * (.2 + .4 * wave(41, s)); },
                          [=](double s) { return rate * (.25 + .5 * wave(29, s)); },
                          [](double s) { return 4000 + 9000 * wave(67, s); }};
        const auto y =
            r.mono(call(num(rate) + "*(.2+.4*sin(tau*41*t))", num(rate) + "*(.25+.5*sin(tau*29*t))",
                        "4000+9000*sin(tau*67*t)"));
        REQUIRE(peak(y) > .5);
        CHECK(miss(y, wide.run(y.size(), rate)) < kClose);
    }
}

TEST_CASE("music formant: separate calls on one pitch stay phase-locked") {
    const Rig r;
    const std::string pitch = "(150+60*sin(tau*4.3*t))";
    const auto line = [](double time) { return 150 + 60 * wave(4.3, time); };
    const std::string a = call(pitch, "700", "110"), b = call(pitch, "1200+900*t", "90");
    const auto first = Moving{line, fixed(700), fixed(110)}.run(r.mono(a).size(), r.rate());
    const auto second = Moving{line, [](double time) { return 1200 + 900 * time; }, fixed(90)}.run(
        first.size(), r.rate());
    CHECK(miss(r.mono(a + "+" + b), sum(first, second)) < kClose);
    CHECK(miss(r.mono("(function() local x=" + a + " return x+x end)()"), sum(first, first)) <
          kClose);
    // A band around the fundamental tracks an ordinary oscillator, even after
    // the other band has been silent for a while.
    CHECK(peak(r.mono(call(pitch, pitch, "1") + "-sine(" + pitch + ")")) < kClose);
    const auto gated = call(pitch, "3*" + pitch + "+1e6*" + r.during(700, 9000), "1");
    const auto x = r.mono(gated + "-sine(3*" + pitch + ")");
    CHECK(peak(x, 0, 700) < kClose);
    CHECK(peak(x, 700, 9000) > .9);
    CHECK(peak(x, 9000) < kClose);
}

TEST_CASE("music formant: a gliding vowel matches a Lua loop over sine oscillators") {
    for (double rate : kRates) {
        CAPTURE(rate);
        const Rig r(rate);
        // Singing "ah" towards "ee" with a little vibrato. Twenty-two harmonics
        // cover both bands at the lowest pitch.
        const std::string loop = R"(
            local function band(f, centre, width)
                local sum = 0
                for h = 1, 22 do
                    sum = sum + exp(-((h * f - centre) / width) ^ 2) * sine(h * f)
                end
                return sum
            end
        )";
        const std::string song = R"(
            local f = pitch * (1 + .006 * sin(tau * 5.3 * t))
            local glide = min(1, t / .3)
            local voice = band(f, 730 - 380 * glide, 90) + .5 * band(f, 1090 + 710 * glide, 110)
            local singer = instrument("Singer", voice * attack(.01))
            play(singer, 0, 45, .8, .3)
            play(singer, .7, 49.25, .8, .3, -.4)
            play(singer, 1.43, 52, .8, .3, .4)
        )";
        const auto written = r.hear(loop + song);
        const auto heard = r.hear("local band = formant\n" + song);
        REQUIRE(heard.frames() == written.frames());
        for (std::size_t c = 0; c < 2; ++c) {
            const Samples x(heard.channels[c].begin(), heard.channels[c].end());
            const Samples y(written.channels[c].begin(), written.channels[c].end());
            REQUIRE(peak(y) > .2);
            CHECK(miss(x, y) < kClose);
        }
    }
}

TEST_CASE("music formant: each stereo operand spreads over the mono ones") {
    const Rig r;
    struct Case {
        std::string both;
        Setting left, right;
    };
    for (const auto& c : {
             Case{"formant(stereo(110,164.3),800,150)", {110, 800, 150}, {164.3, 800, 150}},
             Case{"formant(110,stereo(400,2300),150)", {110, 400, 150}, {110, 2300, 150}},
             Case{"formant(110,800,stereo(40,600))", {110, 800, 40}, {110, 800, 600}},
             Case{"formant(stereo(110,97.1),stereo(500,1900),stereo(300,80))",
                  {110, 500, 300},
                  {97.1, 1900, 80}},
         }) {
        CAPTURE(c.both);
        const auto x = r.pair(c.both);
        CHECK(miss(x[0], steady(x[0].size(), r.rate(), c.left)) < kClose);
        CHECK(miss(x[1], steady(x[1].size(), r.rate(), c.right)) < kClose);
        CHECK(gap(x[0], x[1]) > .1);
    }
    const auto same = r.pair("formant(110,800,150)");
    CHECK(gap(same[0], same[1]) == 0);
    const auto swapped =
        r.hear("local l,r=channels(formant(stereo(110,220),800,150)) emit(stereo(r,l),0,1,1)");
    const auto whole = r.hear("emit(formant(stereo(220,110),800,150),0,1,1)");
    CHECK(swapped.channels == whole.channels);
}

TEST_CASE("music formant: every note starts afresh and ends where it was written") {
    const Rig r;
    const std::string voice =
        "local v=instrument('Vowel',formant(pitch,900+2000*t,200)*velocity)\n";
    const auto p = r.program(voice + R"(
        play(v,0,57.3,.5,1)
        play(v,.623,57.3,.5,1)
        play(v,2,57.3,.5,1,0,.5)
    )");
    const auto& events = p.score().events;
    REQUIRE(events.size() == 3);
    CHECK(p.score().frames == 96000);
    const auto song = requireValue(music::render(p));
    const auto& x = song.channels[0];
    const auto n = [](std::int64_t frame) { return static_cast<std::ptrdiff_t>(frame); };
    const auto silent = [](float s) { return s == 0; };
    // The second note does not line up with a processing block.
    CHECK(events[1].start % 256 != 0);
    REQUIRE(*std::max_element(x.begin(), x.begin() + 12000) > .5f);
    for (std::size_t i = 0; i < events.size(); ++i) {
        CAPTURE(i);
        // No release or tail of its own.
        REQUIRE(events[i].end - events[i].start == 12000);
        const auto solo = requireValue(music::renderEvent(p, i));
        REQUIRE(solo.frames() == 12000);
        CHECK(std::equal(solo.channels[0].begin(), solo.channels[0].end(),
                         x.begin() + n(events[i].start)));
        const auto next = i + 1 < events.size() ? x.begin() + n(events[i + 1].start) : x.end();
        CHECK(std::all_of(x.begin() + n(events[i].end), next, silent));
    }
    CHECK(std::equal(x.begin(), x.begin() + 12000, x.begin() + n(events[1].start)));
    const double hz = 440 * std::exp2((57.3 - 69) / 12);
    const Moving sung{fixed(hz), [](double time) { return 900 + 2000 * time; }, fixed(200)};
    auto expected = sung.run(11856, r.rate());  // up to the taper
    CHECK(miss(Samples(x.begin(), x.begin() + 11856), expected) < kClose);
    for (double& s : expected) s *= .5;
    const auto soft = x.begin() + n(events[2].start);
    CHECK(miss(Samples(soft, soft + 11856), expected) < kClose);
}

TEST_CASE("music formant: overlapping notes of one voice do not share a phase") {
    const Rig r;
    const std::string voice = "local v=formant(pitch,700+600*t,180)\n";
    const std::string low = "play(v,0,45,2,.3) ", high = "play(v,.377,52.5,2,.3) ",
                      again = "play(v,.811,45,2,.3) ";
    const auto a = r.hear(voice + low), b = r.hear(voice + high), c = r.hear(voice + again);
    const auto all = r.hear(voice + low + high + again);
    double worst = 0;
    for (std::size_t i = 0; i < all.channels[0].size(); ++i)
        worst = std::max(worst, std::abs(static_cast<double>(all.channels[0][i]) -
                                         static_cast<double>(a.channels[0][i]) -
                                         static_cast<double>(b.channels[0][i]) -
                                         static_cast<double>(c.channels[0][i])));
    CHECK(worst < kClose);
}

TEST_CASE("music formant: knobs reach all three operands") {
    Rig r;
    const std::string source = R"(
        local hz = knob("Pitch", 110, 20, 2000)
        local centre = knob("Vowel", 700, 0, 8000)
        local width = knob("Width", 120, 1, 4000)
        emit(formant(hz, centre, width), 0, 1, 1)
    )";
    const auto check = [&](const Setting& s) {
        const auto audio = r.hear(source);
        const auto expected = steady(23856, r.rate(), s);  // up to the taper
        const auto& x = audio.channels[0];
        CHECK(miss(Samples(x.begin(), x.begin() + 23856), expected) < kClose);
    };
    check({110, 700, 120});
    r.context.controls = {{"Pitch", 233.1}, {"Vowel", 2150.5}, {"Width", 640}};
    check({233.1, 2150.5, 640});
}

TEST_CASE("music formant: exactly three signals or numbers are needed") {
    const Rig r;
    for (const char* bad :
         {"formant()", "formant(440)", "formant(440,700)", "formant(440,700,90,1)",
          "formant(440,700,90,nil)", "formant(440,700,nil)", "formant(nil,700,90)",
          "formant('440',700,90)", "formant(440,{700},90)", "formant(440,700,true)",
          "formant(1/0,700,90)", "formant(440,0/0,90)", "formant(440,700,-1/0)"}) {
        CAPTURE(bad);
        const auto error =
            requireError(music::compile("-- first\nemit(" + std::string(bad) + ",0,1)", r.context));
        CHECK(error.code == "music.arguments");
        CHECK(error.path == "/source");
        CHECK_FALSE(error.message.empty());
        CHECK_FALSE(error.hint.empty());
        REQUIRE(error.loc);
        CHECK(error.loc->line == 2);
    }
}
}  // namespace

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Use a closed form for constant controls and a complex phasor for
// moving ones. A strike starts in quadrature. A drive adds in phase.
#include <supple/music/music.h>

#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <initializer_list>
#include <numbers>
#include <string>
#include <string_view>
#include <vector>

using namespace supple;

namespace {
constexpr double kTurn = 2 * std::numbers::pi;
const double kSixtyDb = std::log(1000.);
constexpr double kRates[] = {44100, 48000, 96000};

using Samples = std::vector<double>;
struct Tuning {
    double hz, ring;
};

std::string num(double x) {
    char text[40];
    std::snprintf(text, sizeof text, "%.17g", x);
    return text;
}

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
    std::string impulse(int frame) const { return "(" + from(frame) + "-" + from(frame + 1) + ")"; }
};

double gap(const Samples& a, const Samples& b) {
    REQUIRE(a.size() == b.size());
    double worst = 0;
    for (std::size_t i = 0; i < a.size(); ++i) worst = std::max(worst, std::abs(a[i] - b[i]));
    return worst;
}

double peak(const Samples& x, std::size_t begin = 0, std::size_t end = std::size_t(-1)) {
    double top = 0;
    for (std::size_t i = begin; i < std::min(end, x.size()); ++i)
        top = std::max(top, std::abs(x[i]));
    return top;
}

double shrink(double ring, double rate) { return std::exp(-kSixtyDb / (ring * rate)); }

// A mode set going at `start` with fixed controls.
Samples ringing(std::size_t frames, double rate, double hz, double ring, double level,
                std::size_t start = 0, double phase = 0) {
    Samples out(frames);
    for (std::size_t i = start; i < frames; ++i) {
        const double time = static_cast<double>(i - start) / rate;
        out[i] = level * std::sin(kTurn * hz * time + phase) * std::exp(-kSixtyDb * time / ring);
    }
    return out;
}

// The operation written out literally for controls that move.
struct Mode {
    std::function<double(double)> excitation, hz, ring;
    double strike = 0;
    Samples run(std::size_t frames, double rate) const {
        Samples out(frames);
        std::complex<double> state;
        for (std::size_t i = 0; i < frames; ++i) {
            const double time = static_cast<double>(i) / rate;
            const double f = std::clamp(hz(time), 10., .49 * rate);
            const double r = shrink(std::clamp(ring(time), .005, 60.), rate);
            const double fade = std::clamp((.49 * rate - f) / (.04 * rate), 0., 1.);
            if (i == 0)
                state = {0., -strike * fade};
            else
                state *= std::polar(r, kTurn * f / rate);
            state += 2 * (1 - r) * fade * excitation(time);
            out[i] = state.real();
        }
        return out;
    }
};

// In-phase (sine) and quadrature (cosine) amplitudes at one frequency.
std::complex<double> tone(const Samples& x, double rate, double hz, double begin, double end) {
    const auto first = static_cast<std::size_t>(std::llround(begin * rate));
    const auto last = static_cast<std::size_t>(std::llround(end * rate));
    REQUIRE(last <= x.size());
    std::complex<double> sum;
    for (std::size_t i = first; i < last; ++i) {
        const double phase = kTurn * hz * static_cast<double>(i) / rate;
        sum += x[i] * std::complex<double>(std::sin(phase), std::cos(phase));
    }
    return sum * (2. / static_cast<double>(last - first));
}

TEST_CASE("music resonate: a strike is a decaying sine from the first frame at every rate") {
    for (double rate : kRates) {
        CAPTURE(rate);
        const Rig r(rate);
        for (const auto& mode :
             {Tuning{440, .5}, Tuning{55, 2}, Tuning{3217.25, .04}, Tuning{12000, 60}}) {
            const double hz = mode.hz, ring = mode.ring;
            CAPTURE(hz);
            CAPTURE(ring);
            const auto struck = r.mono("resonate(0," + num(hz) + "," + num(ring) + ",.3)", 2);
            const auto written =
                r.mono(".3*sine(" + num(hz) + ")*decay(" + num(ring / kSixtyDb) + ")", 2);
            CHECK(std::abs(struck[0]) < 1e-9);
            CHECK(gap(struck, written) < 1e-6);
            CHECK(gap(struck, ringing(struck.size(), rate, hz, ring, .3)) < 1e-6);
        }
    }
}

TEST_CASE("music resonate: the ring time is the time to fall by 60 dB") {
    for (double rate : kRates) {
        CAPTURE(rate);
        // 0.3 seconds is a whole number of cycles and of frames.
        const auto x = Rig(rate).mono("resonate(0,500,.3,1)");
        const double early = std::abs(tone(x, rate, 500, .02, .04));
        const double late = std::abs(tone(x, rate, 500, .32, .34));
        REQUIRE(early > .4);
        CHECK(1000 * late / early == doctest::Approx(1).epsilon(.001));
    }
}

TEST_CASE("music resonate: the strike is optional, signed and read only at the note start") {
    const Rig r;
    CHECK(peak(r.mono("resonate(0,440,.5)")) == 0);
    const auto plain = r.mono("resonate(0,440,.5,.3)");
    REQUIRE(peak(plain) > .28);
    CHECK(gap(r.mono("resonate(0,440,.5,.3+5*t)"), plain) < 1e-7);
    CHECK(gap(r.mono("resonate(0,440,.5,.3*" + r.impulse(0) + ")"), plain) < 1e-7);
    CHECK(peak(r.mono("resonate(0,440,.5," + r.from(1) + ")")) < 1e-9);
    CHECK(gap(r.mono("-resonate(0,440,.5,-.3)"), plain) < 1e-7);

    const std::string drive = "resonate(sine(300)*.2,440,.5";
    CHECK(gap(r.mono(drive + ")"), r.mono(drive + ",0)")) < 1e-7);
    const auto both = r.mono(drive + ",.3)");
    const auto apart = r.mono(drive + ")+resonate(0,440,.5,.3)");
    CHECK(gap(both, apart) < 1e-6);
}

TEST_CASE("music resonate: an impulse excites the mode on its own frame across block edges") {
    for (double rate : kRates) {
        CAPTURE(rate);
        const Rig r(rate);
        const double ring = .2, hz = 730;
        const double level = 400 * 2 * (1 - shrink(ring, rate));
        for (int frame : {0, 1, 63, 64, 255, 256, 257, 511, 512, 5000}) {
            CAPTURE(frame);
            const auto x = r.mono("resonate(400*" + r.impulse(frame) + ",730,.2)", .5);
            const auto expected = ringing(x.size(), rate, hz, ring, level,
                                          static_cast<std::size_t>(frame), kTurn / 4);
            CHECK(peak(x, 0, static_cast<std::size_t>(frame)) < 1e-9);
            CHECK(x[static_cast<std::size_t>(frame)] == doctest::Approx(level).epsilon(1e-6));
            CHECK(gap(x, expected) < 1e-5 * level);
        }
    }
}

TEST_CASE("music resonate: a held tone on pitch settles near unity, others fall away") {
    for (double rate : kRates) {
        CAPTURE(rate);
        const Rig r(rate);
        for (const auto& mode : {Tuning{110, 1}, Tuning{440, .3}, Tuning{3000, .08}}) {
            const double hz = mode.hz, ring = mode.ring;
            CAPTURE(hz);
            const auto f = num(hz);
            const auto x = r.mono("resonate(sine(" + f + ")," + f + "," + num(ring) + ")", 4);
            const auto settled = tone(x, rate, hz, 1.5, 1.9);
            CHECK(std::abs(settled) == doctest::Approx(1).epsilon(.015));
            // A sustained on-pitch input and the mode reinforce one another.
            CHECK(std::abs(settled.imag()) < .02);
            CHECK(settled.real() > .98);
            CHECK(peak(x) < 1.03);
        }
        const auto octave = r.mono("resonate(sine(880),440,.3)", 4);
        CHECK(std::abs(tone(octave, rate, 880, 1.5, 1.9)) < .02);
        // The half-power point follows from the decay rate.
        const double ring = .05, side = 2000 + kSixtyDb / (kTurn * ring);
        const auto edge = r.mono("resonate(sine(" + num(side) + "),2000,.05)", 4);
        CHECK(std::abs(tone(edge, rate, side, .9, 1.9)) ==
              doctest::Approx(std::sqrt(.5)).epsilon(.01));
    }
}

TEST_CASE("music resonate: slow and audio-rate controls take effect on every frame") {
    for (double rate : kRates) {
        CAPTURE(rate);
        const Rig r(rate);
        auto wave = [](double hz, double time) { return std::sin(kTurn * hz * time); };
        const Mode vibrato{[&](double s) { return .4 * wave(330, s); },
                           [&](double s) { return 440 + 25 * wave(6, s); },
                           [&](double s) { return .5 + .3 * wave(3, s); }, .3};
        const auto slow =
            r.mono("resonate(.4*sin(tau*330*t),440+25*sin(tau*6*t),.5+.3*sin(tau*3*t),.3)", 2);
        REQUIRE(peak(slow) > .1);
        CHECK(gap(slow, vibrato.run(slow.size(), rate)) < 1e-5);

        const Mode fm{[&](double s) { return .5 * wave(610, s); },
                      [&](double s) { return 1500 + 1300 * wave(2371, s); },
                      [&](double s) { return .06 + .05 * wave(1789, s); }, .6};
        const auto fast = r.mono(
            "resonate(.5*sin(tau*610*t),1500+1300*sin(tau*2371*t),.06+.05*sin(tau*1789*t),.6)");
        REQUIRE(peak(fast) > .1);
        CHECK(gap(fast, fm.run(fast.size(), rate)) < 1e-5);

        // Both controls leave their ranges at both ends while the mode sounds.
        const Mode wide{[&](double s) { return wave(9000, s); },
                        [&](double s) { return rate * (.25 + .35 * wave(41, s)); },
                        [&](double s) { return .2 + .4 * wave(67, s); }, .7};
        const auto sweep = r.mono("resonate(sin(tau*9000*t)," + num(rate) +
                                  "*(.25+.35*sin(tau*41*t)),.2+.4*sin(tau*67*t),.7)");
        REQUIRE(peak(sweep) > .1);
        CHECK(gap(sweep, wide.run(sweep.size(), rate)) < 1e-5);
    }
}

TEST_CASE("music resonate: retuning neither adds energy nor forgets the note") {
    const Rig r;
    for (const auto& hz : std::initializer_list<std::string>{
             "20000*abs(noise())", "200+5000*" + r.from(3000) + "-4900*" + r.from(3001),
             "12000+11900*sin(tau*11000*t)"}) {
        CAPTURE(hz);
        const auto x = r.mono("resonate(0," + hz + ",10,.8)");
        double excess = 0;
        for (std::size_t i = 0; i < x.size(); ++i) {
            const double time = static_cast<double>(i) / r.rate();
            excess = std::max(excess, std::abs(x[i]) - .8 * std::exp(-kSixtyDb * time / 10));
        }
        CHECK(excess < 1e-6);
        CHECK(peak(x, 18000) > .4);
    }
    // A trip above the top of the range mutes new energy only.
    const auto away = "(" + r.from(4800) + "-" + r.from(9600) + ")";
    const auto back = r.mono("resonate(0,500+50000*" + away + ",2,.8)");
    const auto x = std::abs(tone(back, r.rate(), 500, .3, .32));
    CHECK(x == doctest::Approx(.8 * std::exp(-kSixtyDb * .31 / 2)).epsilon(.002));
}

TEST_CASE("music resonate: damping takes energy out for good") {
    const Rig r;
    // Five milliseconds at the shortest ring is another 60 dB.
    const auto damp = "(" + r.from(4800) + "-" + r.from(5040) + ")";
    const auto x = r.mono("resonate(0,1000,30-30*" + damp + ",1)");
    const double before = std::abs(tone(x, r.rate(), 1000, .08, .1));
    const double after = std::abs(tone(x, r.rate(), 1000, .105, .125));
    CHECK(before == doctest::Approx(1).epsilon(.03));
    CHECK(1000 * after / before == doctest::Approx(1).epsilon(.01));
    CHECK(peak(x, 5100) < .0011);
}

TEST_CASE("music resonate: frequency and ring stop at their limits") {
    for (double rate : kRates) {
        CAPTURE(rate);
        const Rig r(rate);
        auto voice = [&](const std::string& hz, const std::string& ring) {
            return r.mono("resonate(.2*sine(90)," + hz + "," + ring + ",.5)");
        };
        const auto low = voice("10", ".4");
        REQUIRE(peak(low) > .1);
        for (const char* hz : {"0", "-440", "9.5", "5*sin(t)"}) {
            CAPTURE(hz);
            CHECK(gap(voice(hz, ".4"), low) < 1e-6);
        }
        const auto brief = voice("700", ".005");
        REQUIRE(peak(brief) > .1);
        for (const char* ring : {"0", "-3", ".0001", "t*0"}) {
            CAPTURE(ring);
            CHECK(gap(voice("700", ring), brief) < 1e-6);
        }
        CHECK(gap(voice("700", "1e6"), voice("700", "60")) < 1e-6);

        const auto lowest = r.mono("resonate(0,-1,1,.5)");
        CHECK(gap(lowest, ringing(lowest.size(), rate, 10, 1, .5)) < 1e-6);
        const auto shortest = r.mono("resonate(0,700,0,.5)");
        CHECK(gap(shortest, ringing(shortest.size(), rate, 700, .005, .5)) < 1e-6);
        const auto longest = r.mono("resonate(0,700,1e6,.5)");
        CHECK(gap(longest, ringing(longest.size(), rate, 700, 60, .5)) < 1e-6);
    }
}

TEST_CASE("music resonate: new energy fades out below Nyquist") {
    for (double rate : kRates) {
        CAPTURE(rate);
        const Rig r(rate);
        for (double part : {.44, .45, .46, .47, .48, .49, .7}) {
            const double gain = std::clamp((.49 - part) / .04, 0., 1.);
            CAPTURE(part);
            const double hz = part * rate, sounding = std::min(part, .49) * rate;
            const auto struck = r.mono("resonate(0," + num(hz) + ",.2,.8)", .5);
            CHECK(gap(struck, ringing(struck.size(), rate, sounding, .2, .8 * gain)) < 1e-6);
            const auto driven =
                r.mono("resonate(400*" + r.impulse(300) + "," + num(hz) + ",.2)", .5);
            const double level = 400 * 2 * (1 - shrink(.2, rate)) * gain;
            CHECK(gap(driven, ringing(driven.size(), rate, sounding, .2, level, 300, kTurn / 4)) <
                  1e-5);
        }
    }
}

TEST_CASE("music resonate: each stereo operand spreads over the mono ones") {
    const Rig r;
    struct Case {
        const char *both, *left, *right;
    };
    for (const auto& c : {
             Case{"resonate(stereo(sine(200),saw(310)),440,.3,.2)", "resonate(sine(200),440,.3,.2)",
                  "resonate(saw(310),440,.3,.2)"},
             Case{"resonate(sine(200),stereo(440,660),.3,.2)", "resonate(sine(200),440,.3,.2)",
                  "resonate(sine(200),660,.3,.2)"},
             Case{"resonate(sine(200),440,stereo(.1,.9),.2)", "resonate(sine(200),440,.1,.2)",
                  "resonate(sine(200),440,.9,.2)"},
             Case{"resonate(sine(200),440,.3,stereo(.5,-.2))", "resonate(sine(200),440,.3,.5)",
                  "resonate(sine(200),440,.3,-.2)"},
             Case{"resonate(stereo(0,sine(90)),stereo(300,900),stereo(.4,.2),stereo(.6,0))",
                  "resonate(0,300,.4,.6)", "resonate(sine(90),900,.2)"},
         }) {
        CAPTURE(c.both);
        const auto x = r.pair(c.both);
        CHECK(gap(x[0], r.mono(c.left)) < 1e-7);
        CHECK(gap(x[1], r.mono(c.right)) < 1e-7);
        CHECK(gap(x[0], x[1]) > .01);
    }
    const auto same = r.pair("resonate(sine(200),440,.3,.2)");
    CHECK(gap(same[0], same[1]) == 0);
    const auto half =
        r.hear("local l,r=channels(resonate(0,stereo(440,660),.3,.2)) emit(stereo(r,l),0,1,1)");
    const auto whole = r.hear("emit(resonate(0,stereo(660,440),.3,.2),0,1,1)");
    CHECK(half.channels == whole.channels);
}

TEST_CASE("music resonate: modes in one voice keep separate state and shared ones run once") {
    const Rig r;
    const std::string a = "resonate(sine(210)*.3,440,.4,.3)",
                      b = "resonate(sine(210)*.3,617,.2,.1)";
    const auto one = r.mono(a), two = r.mono(b);
    auto mix = one, twice = one;
    for (std::size_t i = 0; i < mix.size(); ++i) {
        mix[i] += two[i];
        twice[i] *= 2;
    }
    CHECK(gap(r.mono(a + "+" + b), mix) < 1e-6);
    CHECK(gap(r.mono("(function() local m=" + a + " return m+m end)()"), twice) < 1e-6);

    // One mode can drive another, without an extra frame of delay.
    const Samples inner = ringing(one.size(), r.rate(), 300, .3, .7);
    const Mode body{
        [&](double s) { return inner[static_cast<std::size_t>(std::llround(s * r.rate()))]; },
        [](double) { return 320.; }, [](double) { return .1; }};
    CHECK(gap(r.mono("resonate(resonate(0,300,.3,.7),320,.1)"), body.run(one.size(), r.rate())) <
          1e-6);
}

TEST_CASE("music resonate: every note starts afresh and ends where it was written") {
    const Rig r;
    const std::string voice =
        "local v=instrument('Bar',resonate(.3*sine(3*pitch),pitch,10,velocity))\n";
    const auto p = r.program(voice + R"(
        play(v,0,69,.5,1)
        play(v,.623,69,.5,1)
        play(v,2,69,.5,1,0,.5)
    )");
    const auto& events = p.score().events;
    REQUIRE(events.size() == 3);
    CHECK(events[0].end - events[0].start == 12000);
    CHECK(p.score().frames == 96000);
    const auto song = requireValue(music::render(p));
    const auto& x = song.channels[0];
    const auto n = [](std::int64_t frame) { return static_cast<std::ptrdiff_t>(frame); };
    REQUIRE(*std::max_element(x.begin(), x.begin() + 12000) > .5f);
    // The second note does not line up with a processing block.
    CHECK(events[1].start % 256 != 0);
    CHECK(std::equal(x.begin(), x.begin() + 12000, x.begin() + n(events[1].start)));
    auto silent = [](float s) { return s == 0; };
    CHECK(std::all_of(x.begin() + 12000, x.begin() + n(events[1].start), silent));
    CHECK(std::all_of(x.begin() + n(events[1].end), x.begin() + n(events[2].start), silent));
    CHECK(std::all_of(x.begin() + n(events[2].end), x.end(), silent));
    for (std::size_t i = 0; i < events.size(); ++i) {
        const auto solo = requireValue(music::renderEvent(p, i));
        REQUIRE(solo.frames() == 12000);
        CHECK(std::equal(solo.channels[0].begin(), solo.channels[0].end(),
                         x.begin() + n(events[i].start)));
    }
    // The soft strike lowers the ring while the drive stays constant.
    const auto soft = r.mono("resonate(.3*sine(1320),440,10,.5)", .5);
    Samples heard(x.begin() + n(events[2].start),
                  x.begin() + n(events[2].start) + static_cast<std::ptrdiff_t>(soft.size()));
    CHECK(gap(heard, soft) < 1e-6);

    // The keyboard includes a 2 ms release when there is no envelope.
    const auto key = requireValue(music::renderKey(p, {69, "Bar", 1, .248}));
    const auto strike = r.program(voice + "play(v,0,69,.5)");
    const auto solo = requireValue(music::renderEvent(strike, 0));
    REQUIRE(key.frames() == solo.frames());
    CHECK((key.channels == solo.channels));
}

TEST_CASE("music resonate: overlapping notes of one voice do not share a mode") {
    const Rig r;
    const std::string voice = "local v=resonate(.2*saw(pitch/2),pitch,1,.5)\n";
    const std::string low = "play(v,0,57,2,.4) ", high = "play(v,.377,64,2,.4) ";
    const auto a = r.hear(voice + low), b = r.hear(voice + high), both = r.hear(voice + low + high);
    double worst = 0;
    for (std::size_t i = 0; i < both.channels[0].size(); ++i)
        worst = std::max(worst, std::abs(static_cast<double>(both.channels[0][i]) -
                                         static_cast<double>(a.channels[0][i]) -
                                         static_cast<double>(b.channels[0][i])));
    CHECK(worst < 1e-6);
}

TEST_CASE("music resonate: knobs reach all four operands") {
    Rig r;
    const std::string source = R"(
        local drive = knob("Drive", 0, 0, 1)
        local hz = knob("Tune", 200, 20, 20000)
        local ring = knob("Ring", 1, .01, 10)
        local hit = knob("Hit", 0, 0, 1)
        emit(resonate(drive * sine(330), hz, ring, hit), 0, 1, 1)
    )";
    const auto initial = r.hear(source);
    CHECK(std::all_of(initial.channels[0].begin(), initial.channels[0].end(),
                      [](float x) { return x == 0; }));
    r.context.controls = {{"Drive", .25}, {"Tune", 523.5}, {"Ring", .4}, {"Hit", .7}};
    const auto turned = r.hear(source);
    const auto fixed = Rig().mono("resonate(.25*sine(330),523.5,.4,.7)");
    const Samples heard(turned.channels[0].begin(),
                        turned.channels[0].begin() + static_cast<std::ptrdiff_t>(fixed.size()));
    CHECK(gap(heard, fixed) < 1e-6);
}
}  // namespace

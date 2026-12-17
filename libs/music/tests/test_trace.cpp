// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/music/trace.h>

#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <string>
#include <vector>
#include "../src/operation.h"

using namespace supple;

namespace {
constexpr std::size_t kFirst{0};

struct Rig {
    time::TimeMap tempo;
    music::Context context{tempo, {}, 48000, 0, 4, 1, {}};
    music::Program program(std::string_view source) {
        return requireValue(music::compile(source, context));
    }
    audio::AudioData hear(std::string_view source, const music::Strike& strike = kFirst) {
        const auto p = program(source);
        if (const auto* key = std::get_if<music::KeyPress>(&strike))
            return requireValue(music::renderKey(p, *key));
        return requireValue(music::renderEvent(p, std::get<std::size_t>(strike)));
    }
};

music::Trace look(const music::Program& p, const music::Strike& strike = kFirst, int bins = 0,
                  double seconds = 0) {
    return requireValue(music::trace(p, strike, bins, seconds));
}

// The only stage with this name, optionally on one source line.
music::TraceStage stage(const music::Trace& trace, std::string_view op, int line = 0) {
    const auto matches = [&](const music::TraceStage& s) {
        return s.op == op && (!line || s.line == line);
    };
    CAPTURE(op);
    CAPTURE(line);
    REQUIRE(std::count_if(trace.stages.begin(), trace.stages.end(), matches) == 1);
    return *std::find_if(trace.stages.begin(), trace.stages.end(), matches);
}

music::TraceStage output(const music::Trace& trace) {
    const auto last = [](const music::TraceStage& s) { return s.output; };
    REQUIRE(std::count_if(trace.stages.begin(), trace.stages.end(), last) == 1);
    return *std::find_if(trace.stages.begin(), trace.stages.end(), last);
}

audio::AudioData without(const music::Program& p, const std::string& address,
                         const music::Strike& strike = kFirst) {
    REQUIRE_FALSE(address.empty());
    auto result = requireValue(music::compare(p, strike, music::Listen::Without, address));
    CHECK(result.gain == 1);
    return std::move(result.audio);
}

audio::AudioData bypassed(const music::Program& p, std::string_view op, int line = 0,
                          const music::Strike& strike = kFirst) {
    const auto site = stage(look(p, strike), op, line);
    REQUIRE(site.bypass);
    return without(p, site.id, strike);
}

audio::AudioData muted(const music::Program& p, std::string_view op, int line, std::size_t input) {
    const auto site = stage(look(p), op, line);
    REQUIRE(site.inputs.size() == 2);
    return without(p, site.inputs[input].mute);
}

double peakOf(const audio::AudioData& audio) {
    double peak = 0;
    for (const auto& channel : audio.channels)
        for (float x : channel) peak = std::max(peak, std::abs(static_cast<double>(x)));
    return peak;
}

TEST_CASE("trace: waveform extrema follow values outside the unit interval") {
    Rig r;
    const auto p = r.program("play(sine(-pitch),0,69,1)");
    for (const auto span : {0., .01}) {
        const auto trace = requireValue(music::trace(p, kFirst, 5, .05, {}, span));
        for (const auto op : {"pitch", "neg"}) {
            const auto row = stage(trace, op);
            REQUIRE(row.bins.size() == 5);
            for (const auto& bin : row.bins) {
                CHECK(bin.low == row.value);
                CHECK(bin.high == row.value);
                CHECK(std::abs(bin.value) == 440.);
            }
        }
    }
}

TEST_CASE("trace: a close-up measures the actual frames of the full stereo performance") {
    Rig r;
    const auto p = r.program(
        "local v=lowpass(stereo(noise(),saw(189)),730) * decay(.21)\n"
        "emit(v,0,1,.1)");
    const auto full = look(p, kFirst, 128);
    REQUIRE_FALSE(full.window);
    const auto original = output(full);
    REQUIRE(original.stereo);
    const auto frames = full.event.end - full.event.start;
    const auto rate = full.sampleRate;
    const auto see = [&](double at, double span, int bins = 128) {
        return requireValue(music::trace(p, kFirst, bins, at / rate, {}, span / rate));
    };
    for (const auto frame : {0., 4094.5, static_cast<double>(frames)}) {
        CAPTURE(frame);
        const auto detail = see(frame, 17);
        const auto row = output(detail);
        REQUIRE(detail.window);
        CHECK(detail.seconds == full.seconds);
        CHECK(detail.peak == full.peak);
        CHECK(row.id == original.id);
        CHECK(row.listen == original.listen);
        CHECK(row.rms == original.rms);
        CHECK(row.mean == original.mean);
        CHECK(row.peak == original.peak);
        CHECK(detail.window->frames == 17);
        const auto first = frame == 0 ? 0 : frame < 4095 ? 4087 : frames - 17;
        CHECK(detail.window->first == first);
        REQUIRE(row.bins.size() == 17);
        for (int i = 0; i < 17; ++i) {
            const auto actual = output(look(p, kFirst, 0, (first + i) / rate));
            REQUIRE(actual.right);
            const auto& bin = row.bins[i];
            CHECK(bin.value == actual.value);
            CHECK(bin.low == std::min(actual.value, *actual.right));
            CHECK(bin.high == std::max(actual.value, *actual.right));
        }
        const auto reduced = output(see(frame, 17, 5));
        REQUIRE(reduced.bins.size() == 5);
        for (int i = 0; i < 5; ++i) {
            const auto start = (i * 17 + 4) / 5;
            const auto end = ((i + 1) * 17 + 4) / 5;
            const auto& bin = reduced.bins[i];
            CHECK(bin.value == row.bins[start].value);
            auto lo = bin.value, hi = bin.value;
            for (int j = start; j < end; ++j) {
                lo = std::min(lo, row.bins[j].low);
                hi = std::max(hi, row.bins[j].high);
            }
            CHECK(bin.low == lo);
            CHECK(bin.high == hi);
        }
    }
    CHECK(see(300, .01).window->frames == 1);
    CHECK(see(300, 3.05).window->frames == 4);
    CHECK(see(300, 1e30).window->frames == frames);
    CHECK(see(300, 32).window->first == 284);
    (void)requireError(music::trace(p, kFirst, 64, 0, {}, -.1));
    (void)requireError(music::trace(p, kFirst, 0, 0, {}, .1));
    (void)requireError(music::trace(p, kFirst, 64, 0, {}, std::numeric_limits<double>::infinity()));
    CHECK(requireError(music::trace(
                           p, kFirst, 128, 0, [] { return true; }, .001))
              .code == "job.cancelled");
}

TEST_CASE("trace: levels precede the event gain and taper, and bins share the note's axis") {
    Rig r;
    const auto p = r.program("emit(.5*sine(480)+.25,0,1,.1,-.5)");
    const auto seen = look(p, kFirst, 10);
    const auto sum = output(seen);
    CHECK(seen.sampleRate == 48000);
    CHECK(sum.op == "add");
    CHECK(sum.line == 1);
    CHECK(sum.peak == doctest::Approx(.75));
    CHECK(sum.mean == doctest::Approx(.25));
    CHECK(sum.rms == doctest::Approx(std::sqrt(.1875)));
    REQUIRE(sum.bins.size() == 10);
    for (const auto& bin : sum.bins) {
        CHECK(bin.low == doctest::Approx(-.25));
        CHECK(bin.high == doctest::Approx(.75));
        CHECK(bin.value == doctest::Approx(.25));
    }
    CHECK(seen.peak == doctest::Approx(peakOf(requireValue(music::renderEvent(p, 0)))));
    CHECK(stage(look(p), "sine").bins.empty());

    const auto ramp = r.program("emit(2*t-.5,0,1)");
    const auto bins = output(look(ramp, kFirst, 4)).bins;
    REQUIRE(bins.size() == 4);
    for (int i = 0; i < 4; ++i) {
        CHECK(bins[i].value == doctest::Approx(.25 * i - .5));
        CHECK(bins[i].low == doctest::Approx(.25 * i - .5));
        CHECK(bins[i].high == doctest::Approx(.25 * (i + 1) - .5 - 2 / 48000.));
    }
    CHECK(output(look(ramp, kFirst, 0, .125)).value == doctest::Approx(-.25));
    CHECK(output(look(ramp, kFirst, 0, 6000.5 / 48000)).value ==
          doctest::Approx(2 * 6001 / 48000. - .5).epsilon(1e-9));
}

TEST_CASE("trace: an event or a test key supplies pitch, velocity and articulation") {
    Rig r;
    const auto p = r.program(R"(local bell=instrument("Bell",sine(pitch)*velocity*adsr(.1,.1,.5,.2))
play(bell,0,60,1)
play(bell,2,69,1,.2,.3,.4))");
    const auto at = [&](double seconds) { return look(p, std::size_t{1}, 0, seconds); };
    const auto event = at(.05);
    CHECK(event.event.pitch == 69);
    CHECK(event.event.line == 3);
    CHECK(event.event.instrument == "Bell");
    const auto pitch = stage(event, "pitch");
    CHECK(pitch.value == doctest::Approx(440));
    CHECK_FALSE(pitch.listen);
    const auto tone = stage(event, "sine");
    REQUIRE(tone.inputs.size() == 1);
    CHECK(tone.inputs[0].id == pitch.id);
    CHECK(tone.inputs[0].value == doctest::Approx(440));
    CHECK(stage(event, "velocity").value == doctest::Approx(.4));
    CHECK(stage(event, "adsr").value == doctest::Approx(.5));
    CHECK_FALSE(stage(event, "adsr").listen);
    CHECK(stage(at(.15), "adsr").value == doctest::Approx(.75));
    CHECK(stage(at(.6), "adsr").value == doctest::Approx(.25));  // released at .5 seconds

    const auto key = look(p, music::KeyPress{57, "Bell", .8, .25}, 0, .35);
    CHECK(key.event.pitch == 57);
    CHECK(key.event.instrument == "Bell");
    CHECK(stage(key, "pitch").value == doctest::Approx(220));
    CHECK(stage(key, "velocity").value == doctest::Approx(.8));
    CHECK(stage(key, "adsr").value == doctest::Approx(.25));
}

TEST_CASE("trace: a tone can be heard, a slow modulator is only a measurement") {
    Rig r;
    const auto p = r.program(R"(local wobble=sine(5)
local tone=sine(480+0*wobble)
emit(tanh(3*tone),0,1,.1))");
    const auto seen = look(p);
    const auto slow = stage(seen, "sine", 1);
    CHECK(slow.peak == doctest::Approx(1));
    CHECK_FALSE(slow.listen);
    (void)requireError(music::compare(p, kFirst, music::Listen::Tap, slow.id));

    const auto tone = stage(seen, "sine", 2);
    REQUIRE(tone.listen);
    const auto tap = requireValue(music::compare(p, kFirst, music::Listen::Tap, tone.id));
    const auto dry = r.hear("emit(sine(480),0,1,.1)");
    REQUIRE(tap.audio.channels.size() == 2);
    REQUIRE(tap.audio.frames() == dry.frames());
    CHECK(tap.gain > 0);
    for (std::size_t i : {12025, 12075, 14025}) {  // crests, away from either fade
        const double expected = static_cast<double>(dry.channels[0][i]) * tap.gain;
        CHECK(static_cast<double>(tap.audio.channels[0][i]) ==
              doctest::Approx(expected).epsilon(1e-3));
    }

    const auto biased = r.program("local x=.1*sine(480)+.2\nemit(tanh(x),0,1,.25)");
    const auto offset = stage(look(biased), "add", 1);
    REQUIRE(offset.listen);
    const auto centred =
        requireValue(music::compare(biased, kFirst, music::Listen::Tap, offset.id));
    CHECK(centred.dcRemoved);
    double mean = 0;
    for (float x : centred.audio.channels[0]) mean += static_cast<double>(x);
    mean /= static_cast<double>(centred.audio.frames());
    CHECK(std::abs(mean) < .01 * centred.gain);  // .05 with the offset left in
    CHECK(peakOf(centred.audio) > .02 * centred.gain);
}

TEST_CASE("trace: MIDI, missing strikes and foreign or unsuitable addresses are refused") {
    Rig r;
    const auto midi = r.program("note(0,60,1)");
    (void)requireError(music::trace(midi, kFirst));
    (void)requireError(music::compare(midi, kFirst, music::Listen::Without, "1"));

    const std::string source = R"(local voice=instrument("Reed",tanh(saw(pitch)))
play(voice,0,60,1,.1)
emit(tanh(sine(480)),1,1,.1))";
    const auto p = r.program(source);
    (void)requireError(music::trace(p, std::size_t{2}));
    (void)requireError(music::trace(p, music::KeyPress{60, "Missing", 1, .3}));
    (void)requireError(music::trace(p, music::KeyPress{128, "Reed", 1, .3}));
    CHECK(requireError(music::trace(p, kFirst, 0, 0, [] { return true; })).code == "job.cancelled");

    const auto shaper = stage(look(p), "tanh");
    const auto refuse = [&](const music::Program& target, music::Strike strike,
                            std::string_view address) {
        CAPTURE(address);
        for (auto listen : {music::Listen::Tap, music::Listen::Without})
            (void)requireError(music::compare(target, strike, listen, address));
    };
    refuse(p, kFirst, "");
    refuse(p, kFirst, "not-an-address");
    refuse(p, kFirst, shaper.id + "x");
    refuse(p, std::size_t{1}, shaper.id);  // not in the second voice
    refuse(p, kFirst, stage(look(p), "pitch").id);
    const auto edited = r.program("local unused=noise()\n" + source);
    refuse(edited, kFirst, shaper.id);
    const auto saw = stage(look(p), "saw");
    CHECK_FALSE(saw.bypass);
    (void)requireError(music::compare(p, kFirst, music::Listen::Without, saw.id));
    CHECK(requireError(music::compare(p, kFirst, music::Listen::Without, shaper.id, [] {
              return true;
          })).code == "job.cancelled");
}

TEST_CASE("trace: inspection leaves playback alone and random sources keep their streams") {
    Rig r;
    const std::string start = "local air=noise()\nlocal grit=noise()\nlocal move=drift(30)\n";
    const auto p = r.program(start + R"(local edge=highpass(air,900)
emit(edge+grit*move,1,1,.1,.2)
room(.4,.2))");
    const auto before = requireValue(music::render(p)).channels;
    const auto a = look(p, kFirst, 16, .1), b = look(p, kFirst, 16, .1);
    REQUIRE(a.stages.size() == b.stages.size());
    for (std::size_t i = 0; i < a.stages.size(); ++i) {
        const auto &x = a.stages[i], &y = b.stages[i];
        CHECK(x.id == y.id);
        CHECK(x.peak == y.peak);
        CHECK(x.rms == y.rms);
        CHECK(x.value == y.value);
        CHECK(std::equal(x.bins.begin(), x.bins.end(), y.bins.begin(), y.bins.end(),
                         [](const auto& m, const auto& n) {
                             return m.low == n.low && m.high == n.high && m.value == n.value;
                         }));
    }
    CHECK(bypassed(p, "highpass").channels ==
          r.hear(start + "emit(air+grit*move,1,1,.1,.2)").channels);
    // The muted noise still takes its place ahead of the other two streams.
    CHECK(muted(p, "add", 5, 0).channels ==
          r.hear(start + "emit(0*air+grit*move,1,1,.1,.2)").channels);
    CHECK(requireValue(music::render(p)).channels == before);
}

TEST_CASE("trace: bypass changes one construction site, not an identical twin") {
    Rig r;
    const auto source = [](std::string_view first, std::string_view second) {
        return "local x=saw(210)\nlocal a=" + std::string(first) +
               "\nlocal b=" + std::string(second) + "\nemit(.7*a+.2*b,0,1,.1)";
    };
    const std::string filter = "highpass(x,700)";
    const auto p = r.program(source(filter, filter));
    const auto seen = look(p);
    CHECK(stage(seen, "highpass", 2).id != stage(seen, "highpass", 3).id);
    const auto first = bypassed(p, "highpass", 2), second = bypassed(p, "highpass", 3);
    CHECK(first.channels == r.hear(source("x", filter)).channels);
    CHECK(second.channels == r.hear(source(filter, "x")).channels);
    CHECK(first.channels != second.channels);
}

TEST_CASE("trace: muting an input to a sum leaves its other uses connected") {
    Rig r;
    const auto source = [](std::string_view one, std::string_view twin, std::string_view minus) {
        return "local a=saw(210)\nlocal b=sine(480)\nlocal one=" + std::string(one) +
               "\nlocal twin=" + std::string(twin) + "\nlocal minus=" + std::string(minus) +
               "\nemit(.5*one+tanh(.3*twin)+.2*minus,0,1,.1,-.3)";
    };
    const auto p = r.program(source("a+b", "a+b", "a-b"));
    CHECK(muted(p, "add", 3, 0).channels == r.hear(source("b", "a+b", "a-b")).channels);
    CHECK(muted(p, "add", 4, 1).channels == r.hear(source("a+b", "a", "a-b")).channels);
    CHECK(muted(p, "sub", 5, 0).channels == r.hear(source("a+b", "a+b", "-b")).channels);
    CHECK(muted(p, "sub", 5, 1).channels == r.hear(source("a+b", "a+b", "a")).channels);
}

TEST_CASE("trace: a test key comparison matches the same edit to its instrument") {
    Rig r;
    r.context.allowInstrumentOnly = true;
    const music::KeyPress press{50, "Reed", .6, .2};
    const auto p =
        r.program("instrument('Reed',tanh(2*saw(pitch))*velocity*adsr(.01,.1,.4,.1)*.3)");
    CHECK(bypassed(p, "tanh", 0, press).channels ==
          r.hear("instrument('Reed',2*saw(pitch)*velocity*adsr(.01,.1,.4,.1)*.3)", press).channels);
}

TEST_CASE("trace: one stereo operation on a recording is inspected and changed as a pair") {
    Rig r;
    auto recording = std::make_shared<audio::AudioData>();
    recording->sampleRate = 24000;
    recording->channels.resize(2);
    for (int i = 0; i < 12000; ++i) {
        recording->channels[0].push_back(static_cast<float>(.6 * std::sin(.13 * i)));
        recording->channels[1].push_back(static_cast<float>(.4 * std::sin(.21 * i)));
    }
    r.context.input = recording;
    const auto source = [](std::string_view filtered, std::string_view sum) {
        return "local s=stereo(sample(t,1),sample(t,2))\nlocal f=" + std::string(filtered) +
               "\nlocal p=pan(sine(480),-1)\nemit(" + std::string(sum) + ",0,1,.1,.4)";
    };
    const std::string filter = "highpass(s,stereo(500,1500),2)";
    const auto p = r.program(source(filter, "f+p"));
    const auto seen = look(p);
    const auto pan = stage(seen, "pan");
    CHECK(pan.stereo);
    CHECK(pan.peak == doctest::Approx(std::numbers::sqrt2));
    CHECK(stage(seen, "highpass").stereo);
    CHECK(output(seen).stereo);
    const auto& samples = seen.stages;
    CHECK(std::count_if(samples.begin(), samples.end(), [](const music::TraceStage& s) {
              return s.op == "sample" && s.listen;
          }) == 2);
    CHECK(bypassed(p, "highpass").channels == r.hear(source("s", "f+p")).channels);
    CHECK(muted(p, "add", 4, 0).channels == r.hear(source(filter, "p")).channels);
    CHECK(muted(p, "add", 4, 1).channels == r.hear(source(filter, "f")).channels);
}

TEST_CASE("trace: a loud bypass is trimmed and reports by how much") {
    Rig r;
    const auto p = r.program("emit(tanh(40*sine(480)),0,1,.5)");
    const auto loud =
        requireValue(music::compare(p, kFirst, music::Listen::Without, stage(look(p), "tanh").id));
    const auto edited = r.hear("emit(40*sine(480),0,1,.5)");
    CHECK(loud.gain > 0);
    CHECK(loud.gain < 1);
    CHECK(peakOf(loud.audio) <= 1);
    CHECK(static_cast<double>(loud.audio.channels[0][12025]) ==
          doctest::Approx(static_cast<double>(edited.channels[0][12025]) * loud.gain));
}
TEST_CASE("trace: a tilted signal keeps its tone, a silent stereo side stays silent") {
    Rig r;
    const auto offset = r.program("emit(tanh(.1*sine(80)+.5),0,1,.1)");
    const auto tone = stage(look(offset), "tanh");
    REQUIRE(tone.listen);
    const auto sound = requireValue(music::compare(offset, kFirst, music::Listen::Tap, tone.id));
    CHECK(sound.dcRemoved);
    CHECK(peakOf(sound.audio) > .005);
    const auto left = r.program("emit(highpass(stereo(saw(110),0),700),0,1,.1)");
    const auto filter = stage(look(left), "highpass");
    CHECK(filter.bypass);
    REQUIRE(filter.listen);
    REQUIRE(filter.right);
    CHECK(*filter.right == 0);
    CHECK(filter.inputs[0].right == 0.);
    const auto sample = requireValue(music::compare(left, kFirst, music::Listen::Tap, filter.id));
    CHECK(peakOf(sample.audio) > .05);
    CHECK(std::all_of(sample.audio.channels[1].begin(), sample.audio.channels[1].end(),
                      [](float x) { return x == 0; }));
    const auto control = r.program("emit(highpass(stereo(saw(110),pitch),700),0,1,.1)");
    const auto unsafe = stage(look(control), "highpass");
    CHECK_FALSE(unsafe.bypass);
    CHECK_FALSE(unsafe.listen);
    CHECK_FALSE(music::compare(control, kFirst, music::Listen::Tap, unsafe.id));
}

TEST_CASE("trace: reversing a lifted pair and using two independent signal inputs") {
    Rig r;
    const auto p =
        r.program("local v=pan(sine(440),.6) local a,b=channels(v) emit(stereo(b,a),0,1)");
    const auto mixed = look(p, kFirst, 11, .0005);
    const auto out = output(mixed);
    CHECK(out.op == "stereo");
    REQUIRE(out.right);
    CHECK(out.value == doctest::Approx(2 * *out.right));
    const auto taps = requireValue(music::compare(p, kFirst, music::Listen::Tap, out.id));
    CHECK(double(taps.audio.channels[0][12]) ==
          doctest::Approx(2. * double(taps.audio.channels[1][12])));
    const auto bad = requireError(music::trace(p, kFirst, 129));
    CHECK(bad.path == "/bins");
    CHECK(requireError(music::trace(p, kFirst, 1, .6)).path == "/seconds");
}

TEST_CASE("trace: a new construction on the same source line invalidates old addresses") {
    Rig r;
    const auto code = R"(local pick=control('Pick',1,1,2)
local v={} for i,f in ipairs{220,3520} do v[i]=saw(f) end
emit(tanh(v[pick]),0,1))";
    const auto p = r.program(code);
    const auto saw = stage(look(p), "saw");
    const auto notFilter = requireError(music::compare(p, kFirst, music::Listen::Without, saw.id));
    CHECK(notFilter.path == "/without");
    CHECK(notFilter.code == "music.trace");
    r.context.controls["Pick"] = 2;
    const auto other = r.program(code);
    const auto stale = requireError(music::compare(other, kFirst, music::Listen::Tap, saw.id));
    CHECK(stale.code == "music.trace.stale");
    CHECK(stale.path == "/tap");
    const auto altered = stage(look(other), "saw");
    CHECK(altered.id != saw.id);
    const auto oldFilter = stage(look(p), "tanh");
    CHECK(requireError(music::compare(other, kFirst, music::Listen::Without, oldFilter.id)).path ==
          "/without");
}

TEST_CASE("trace: percussive taps preserve onset, decay and absolute sample position") {
    Rig r;
    for (const auto* signal :
         {"saw(55)*decay(.05)", "square(110)*decay(.01)", "sine(50)*decay(.02)"}) {
        CAPTURE(signal);
        const auto p = r.program(std::string("emit(") + signal + ",0,1,.25,-.3)");
        const auto dry = requireValue(music::renderEvent(p, 0));
        const auto seen = look(p, kFirst, 0, 7. / 48000);
        CHECK(seen.cursor == 7. / 48000);
        const auto last = output(seen);
        REQUIRE(last.listen);
        const auto heard = requireValue(music::compare(p, kFirst, music::Listen::Tap, last.id));
        CHECK_FALSE(heard.dcRemoved);
        CHECK(heard.gain == 1);
        CHECK(heard.audio.channels == dry.channels);
    }
}

TEST_CASE("trace: low oscillators with sharp edges are readings only") {
    Rig r;
    for (const auto* lfo : {"square(.5)", "saw(2)", "square(5)", "triangle(5)", "sine(5)"}) {
        CAPTURE(lfo);
        const auto p =
            r.program(std::string("local lfo=") + lfo + "\nemit((.6+.4*lfo)*sine(220),0,3)");
        const auto seen = look(p);
        const auto control =
            stage(seen, std::string(lfo).substr(0, std::string_view(lfo).find('(')), 1);
        CHECK_FALSE(control.listen);
        CHECK(requireError(music::compare(p, kFirst, music::Listen::Tap, control.id)).code ==
              "music.trace.control");
        CHECK(output(seen).listen);
    }
}

TEST_CASE("trace: the silent side of a stereo sum does not prevent a mute") {
    Rig r;
    for (const auto* source : {"stereo(0,saw(110))+stereo(0,noise())", "stereo(0,saw(110))+noise()",
                               "stereo(0,saw(110))+stereo(noise(),0)"}) {
        CAPTURE(source);
        const auto p = r.program(std::string("emit(") + source + ",0,1,.1)");
        const auto sum = output(look(p));
        REQUIRE(sum.inputs.size() == 2);
        const auto first = without(p, sum.inputs[1].mute);
        const auto second = without(p, sum.inputs[0].mute);
        CHECK(first.channels == r.hear("emit(stereo(0,saw(110)),0,1,.1)").channels);
        CHECK(peakOf(second) > .09);
    }
}

TEST_CASE("trace: a ringing body exposes the sound that set it going") {
    Rig r;
    const auto source = [](std::string mode) {
        return "local x=stereo(sine(440),saw(302)) * decay(.074)\n"
               "local hit=stereo(velocity,velocity*.25)*decay(.003)\n"
               "local v=instrument('Glass'," +
               mode +
               "*oneshot(.4))\n"
               "play(v,0,69,.1,{gain=.27,velocity=.6})";
    };
    auto p = r.program(source("resonate(x,pitch,.8,hit)"));
    auto mode = stage(look(p, kFirst, 12, .03), "resonate");
    CHECK(mode.stereo);
    CHECK(mode.sound);
    CHECK(mode.listen);
    REQUIRE(mode.bypass);
    CHECK(mode.compact);
    REQUIRE(mode.inputs.size() == 4);
    CHECK(mode.inputs[0].name == "excitation");
    CHECK(mode.inputs[1].name == "frequency");
    CHECK(mode.inputs[1].unit == "Hz");
    CHECK(mode.inputs[1].value == doctest::Approx(440.));
    CHECK(mode.inputs[2].name == "ring");
    CHECK(mode.inputs[2].unit == "s");
    CHECK(mode.inputs[2].value == doctest::Approx(.8));
    CHECK(mode.inputs[3].name == "strike");
    CHECK(mode.inputs[3].atStart);
    CHECK_FALSE(mode.inputs[2].atStart);
    CHECK(mode.inputs[3].value == doctest::Approx(.6));
    REQUIRE(mode.inputs[3].right);
    CHECK(*mode.inputs[3].right == doctest::Approx(.15));
    CHECK_FALSE(stage(look(p), "pitch").listen);
    CHECK(without(p, mode.id).channels == r.hear(source("x")).channels);
    const music::KeyPress key{69, "Glass", .4, .02};
    CHECK(bypassed(p, "resonate", 0, key).channels == r.hear(source("x"), key).channels);
    for (const auto* hz : {"390", "stereo(390,440)", "stereo(14,390)"}) {
        CAPTURE(hz);
        const auto struck = r.program("emit(tanh(resonate(0," + std::string(hz) + ",.6,.4)),0,1)");
        const auto path = look(struck);
        const auto dry = stage(path, "resonate");
        CHECK(dry.sound);
        CHECK_FALSE(dry.bypass);
        for (const auto& audible : {dry, output(path)}) {
            REQUIRE(audible.listen);
            const auto tap =
                requireValue(music::compare(struck, kFirst, music::Listen::Tap, audible.id));
            CHECK(tap.audio.channels.size() == 2);
        }
    }
    auto steady = stage(look(r.program("emit(resonate(pitch,440,.1,.2),0,1)")), "resonate");
    CHECK_FALSE(steady.bypass);
    auto driven = stage(look(r.program("emit(resonate(sine(440),440,.2),0,1)")), "resonate");
    CHECK(driven.bypass);
    CHECK(driven.inputs.size() == 3);
}

TEST_CASE("trace: hear the harmonic band, measure the centres and widths") {
    Rig r;
    const auto p = r.program(R"(
local vowel=stereo(440,880)+100*t
local width=60+10*sine(6)
local band=formant(pitch,vowel,width)
local v=instrument("Choir",band*decay(.15))
play(v,0,69,.5)
)");
    const auto path = look(p, kFirst, 20, .1);
    const auto band = stage(path, "formant");
    CHECK(band.sound);
    CHECK(band.compact);
    CHECK(band.stereo);
    REQUIRE(band.listen);
    CHECK_FALSE(band.bypass);
    REQUIRE(band.inputs.size() == 3);
    CHECK(band.inputs[0].name == "frequency");
    CHECK(band.inputs[1].name == "centre");
    CHECK(band.inputs[1].value == doctest::Approx(450));
    REQUIRE(band.inputs[1].right);
    CHECK(*band.inputs[1].right == doctest::Approx(890));
    CHECK(band.inputs[2].name == "width");
    for (const auto& input : band.inputs) CHECK(input.unit == "Hz");
    CHECK_FALSE(stage(path, "sine").listen);
    CHECK_FALSE(stage(path, "add", 2).listen);
    (void)requireValue(music::compare(p, kFirst, music::Listen::Tap, band.id));
    // A slow fundamental alone needn't make this a control. Only its
    // forty-fourth harmonic is heard here.
    const auto low = r.program("emit(formant(10,440,1),0,1)");
    const auto tone = stage(look(low), "formant");
    CHECK(tone.listen);
    (void)requireValue(music::compare(low, kFirst, music::Listen::Tap, tone.id));
}
TEST_CASE("music trace: travel shows distance and rate, with no control tap") {
    Rig r;
    const auto p = r.program(R"(
local head=travel(stereo(440,-220))
emit(sin(tau*head),0,1,.3)
)");
    const auto path = look(p, kFirst, 12, .125);
    const auto head = stage(path, "travel");
    REQUIRE(head.stereo);
    CHECK(head.value == doctest::Approx(55.));
    REQUIRE(head.right.has_value());
    CHECK(*head.right == doctest::Approx(-27.5));
    REQUIRE(head.inputs.size() == 1);
    const auto& rate = head.inputs.front();
    CHECK(rate.name == "rate");
    CHECK(rate.value == 440);
    REQUIRE(rate.right.has_value());
    CHECK(*rate.right == -220);
    CHECK_FALSE(head.sound);
    CHECK_FALSE(head.bypass);
    CHECK_FALSE(head.listen);
    CHECK(requireError(music::compare(p, kFirst, music::Listen::Tap, head.id)).code ==
          "music.trace.control");
    const auto tone = stage(path, "sin");
    REQUIRE(tone.listen);
    (void)requireValue(music::compare(p, kFirst, music::Listen::Tap, tone.id));
}

TEST_CASE("music trace: a pair of moving read positions wraps independently") {
    Rig r;
    const auto p = r.program(R"(
local phase = wrap(travel(stereo(442, -442)))
emit(cos(tau*phase),0,1,.3)
)");
    const auto path = look(p, kFirst, 12, .125);
    const auto head = stage(path, "wrap");
    REQUIRE(head.stereo);
    CHECK(head.value == doctest::Approx(.25));
    REQUIRE(head.right.has_value());
    CHECK(*head.right == doctest::Approx(.75));
    REQUIRE(head.inputs.size() == 1);
    CHECK(head.inputs.front().value == doctest::Approx(55.25));
    CHECK_FALSE(head.listen);
    CHECK(stage(path, "cos").listen);
}
TEST_CASE("trace: stage names, ports and alternatives come from one operation table") {
    using music::detail::Op;
    using music::detail::opInfo;
    namespace table = music::detail::optable;
    for (std::size_t i = 0; i < music::detail::kOpCount; ++i) {
        const auto& info = opInfo(static_cast<Op>(i));
        CAPTURE(info.trace);
        CHECK(static_cast<std::size_t>(info.op) == i);
        for (int slot = 0; slot < info.inputs; ++slot) CHECK_FALSE(info.port(slot).name.empty());
        // Past the wired operands a port is a plain operand.
        CHECK(info.port(info.inputs).signal);
    }
    CHECK(opInfo(Op::ResonantLowpass).trace == "lowpass");
    CHECK(opInfo(Op::ResonantLowpass).lua == "lowpass");
    CHECK(opInfo(Op::Balance).trace == "pan");
    CHECK(opInfo(Op::Play).trace == "buffer");
    CHECK_FALSE(opInfo(Op::Play).live);
    CHECK(opInfo(Op::Knob).display.empty());
    CHECK(opInfo(Op::Formant).cost == table::Cost::Formant);
    CHECK(table::family(table::Family::Oscillator).size() == 4);

    Rig r;
    const auto p = r.program(
        "local x = saw(pitch + t) / 2 ^ velocity\n"
        "emit(pan(bandpass(highpass(lowpass(x, 900, 2), 80), 500), .2), 0, 1)");
    const auto path = look(p);
    const auto names = [](const music::TraceStage& s) {
        std::vector<std::string> result;
        for (const auto& input : s.inputs) result.push_back(input.name + "/" + input.unit);
        return result;
    };
    CHECK(stage(path, "saw").alternatives ==
          std::vector<std::string>{"sine", "triangle", "square"});
    CHECK(stage(path, "lowpass").alternatives == std::vector<std::string>{"bandpass", "highpass"});
    CHECK(stage(path, "highpass").alternatives == std::vector<std::string>{"lowpass"});
    // A two-argument bandpass supplies its own Q, so it has no alternative.
    CHECK(stage(path, "bandpass").alternatives.empty());
    CHECK(names(stage(path, "lowpass")) == std::vector<std::string>{"input/", "cutoff/Hz", "Q/"});
    CHECK(names(stage(path, "saw")) == std::vector<std::string>{"frequency/Hz"});
    CHECK(names(stage(path, "div")) == std::vector<std::string>{"input/", "divisor/"});
    CHECK(names(stage(path, "pow")) == std::vector<std::string>{"input/", "exponent/"});
    CHECK(names(stage(path, "add")) == std::vector<std::string>{"input/", "other/"});
    CHECK(names(stage(path, "pan")) == std::vector<std::string>{"input/", "pan/"});
    CHECK(stage(path, "pitch").unit == "Hz");
    CHECK(stage(path, "t").unit == "s");
    CHECK(stage(path, "velocity").unit.empty());
    CHECK(stage(path, "velocity").compact);
    CHECK(stage(path, "lowpass").bypass);
}
}  // namespace

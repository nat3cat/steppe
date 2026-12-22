// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/music/music.h>

#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <algorithm>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace supple;

namespace {
struct Rig {
    time::TimeMap tempo;
    music::Context context{tempo, {}, 48000, 0, 4, 1, {}};
    Rig() { context.allowInstrumentOnly = true; }
    music::Program program(std::string_view source) const {
        return requireValue(music::compile(source, context));
    }
};

// Compile an extracted voice in an empty song and compare everything a
// player can observe. Return the extracted program for further checks.
std::string roundTrip(const music::Program& original, const std::string& name = {}, int seed = 1) {
    CAPTURE(name);
    const auto live = requireValue(music::instrument(original, name));
    const auto source = requireValue(music::voiceSource(original, name));
    CAPTURE(source);
    Rig song;
    song.context.seed = seed;
    song.context.input = live.material;
    const auto copy = song.program(source);

    const auto again = requireValue(music::instrument(copy));
    CHECK(again.name == live.name);
    CHECK(again.id == live.id);
    CHECK(again.script == live.script);
    CHECK(again.source == live.source);
    CHECK(again.fingerprint == live.fingerprint);
    CHECK(again.generator == live.generator);
    CHECK(again.parameters == live.parameters);
    CHECK(again.usesVelocity == live.usesVelocity);
    CHECK(again.keyboard == live.keyboard);
    CHECK(again.randomSeed == live.randomSeed);
    CHECK(again.usesOffset == live.usesOffset);
    CHECK(again.mappedKeys == live.mappedKeys);
    CHECK(again.material == live.material);

    const auto& score = copy.score();
    CHECK(score.instruments == std::vector<std::string>{live.name});
    CHECK(score.events.empty());
    CHECK_FALSE(score.midi.has_value());
    CHECK(score.controls.size() == live.parameters.size());
    for (const auto& control : score.controls) {
        CAPTURE(control.name);
        const auto& before = original.score().controls;
        const auto match = std::find_if(before.begin(), before.end(),
                                        [&](const auto& c) { return c.name == control.name; });
        REQUIRE(match != before.end());
        CHECK(control.signal);
        CHECK(control.initial == match->value);
        CHECK(control.value == match->value);
        CHECK(control.minimum == match->minimum);
        CHECK(control.maximum == match->maximum);
    }

    const auto keys = live.mappedKeys.empty() ? std::vector<int>{36, 69, 100} : live.mappedKeys;
    for (int key : keys) {
        CAPTURE(key);
        for (double velocity : {1., .3}) {
            const auto a =
                requireValue(music::renderKey(original, {key, live.name, velocity, .03}));
            const auto b = requireValue(music::renderKey(copy, {key, "", velocity, .03}));
            CHECK(a.channels == b.channels);
        }
    }
    CHECK(requireValue(music::voiceSource(copy)) == source);
    CHECK(requireValue(music::voiceSource(copy, live.name)) == source);
    return source;
}

void roundTripAll(const music::Program& program) {
    REQUIRE_FALSE(program.score().instruments.empty());
    for (const auto& name : program.score().instruments) roundTrip(program, name);
}

TEST_CASE("music voice source: only the selected voice leaves, at its current knob settings") {
    Rig r;
    r.context.controls = {{"Tone!", 1234.5678901234567}, {"PRIVATE control", 3}};
    const auto p = r.program(R"(
        -- PRIVATE comment
        local PRIVATE_steps = control("PRIVATE control", 2, 1, 8)
        local other = knob("PRIVATE knob", .2, 0, 1)
        local late = knob("Tone?", .3, 0, 1)
        local tone = knob("Tone!", 800, 20, 8000)
        local base = instrument("PRIVATE voice", saw(pitch) * other)
        local lead = instrument("Lead", lowpass(saw(pitch), tone) * late * velocity * PRIVATE_steps)
        instrument("Layer", base * .5)
        play(base, 0, "C4", 1)
        play(lead, 1, "E4", 1, .3, -.4)
        master(.1) echo(.05, .4, .6) room(.4, .5)
    )");
    const auto source = roundTrip(p, "Lead");
    CHECK(source.find("PRIVATE") == std::string::npos);
    CHECK(source.find("Layer") == std::string::npos);
    // A layer keeps the knob it inherited, but not the inner voice's name.
    CHECK(roundTrip(p, "Layer").find("PRIVATE voice") == std::string::npos);

    // Neither the old phrase nor its mix follows the voice into a new one.
    Rig dry;
    const auto song = dry.program(source + "\nplay(voice, 0, 'C4', 1)\n");
    const auto plain = dry.program(R"(
        local late = knob("Tone?", .3, 0, 1)
        local tone = knob("Tone!", 1234.5678901234567, 20, 8000)
        play(lowpass(saw(pitch), tone) * late * velocity * 3, 0, "C4", 1)
    )");
    CHECK(song.score().events.size() == 1);
    CHECK(song.score().master == 1);
    CHECK(requireValue(music::render(song)).channels ==
          requireValue(music::render(plain)).channels);
}

TEST_CASE("music voice source: score-derived values are frozen and independent of the new song") {
    Rig r;
    r.tempo = time::TimeMap::constant(97);
    const auto chord = requireValue(harmony::parseChord("Bm7"));
    r.context.placeAt = [&](double) { return harmony::Place{std::nullopt, chord}; };
    r.context.position = 5;
    r.context.seed = 73;
    midi::Sequence part;
    part.length = 3840;
    part.notes = {{0, 240, 0, 65, 79, 45}};
    r.context.part = &part;
    const std::string voice = R"(
        local tuned = hz(chord_at(0, 3)[1]) / 440
        local v = instrument("Frozen",
            (sine(pitch * tuned * (1 + rand(-.01, .01))) + noise() * part()[1].velocity / 1270)
            * decay(seconds(1.5)) * (bpm() / 120) * (seed / 100) * (beats / 4))
    )";
    const auto keyboard = r.program(voice);
    const auto source = roundTrip(keyboard, {}, 73);
    const auto phrase = r.program(voice + "for i=0,3 do play(v, i, 60 + i, rand(.1, .9)) end");
    CHECK(requireValue(music::voiceSource(phrase)) == source);

    Rig next;
    next.tempo = time::TimeMap::constant(151, 3);
    next.context.position = 12.25;
    next.context.length = 16;
    next.context.seed = 73;
    const auto song = next.program(source + "\nplay(voice, bar(2), 'C4', 2)\n");
    CHECK(requireValue(music::instrument(song)).source ==
          requireValue(music::instrument(keyboard)).source);
    CHECK(requireValue(music::voiceSource(song)) == source);
}

TEST_CASE("music voice source: every family of signal survives") {
    Rig r;
    roundTripAll(r.program(R"(
        local x = sine(pitch)
        instrument("Waves", saw(pitch) * .1 + triangle(2 * pitch) * .2 + square(pitch / 2) * .3)
        instrument("Math", (sin(x) - cos(x) / 3) * exp(-t) + abs(x) ^ 1.5 + tanh(-x))
        instrument("Bounds", min(x, .4) + max(x, velocity) + 1 / (1 + velocity))
        instrument("Contours", attack(.002) * x + decay(.02) * x * adsr(.001, .01, .4, .03))
        instrument("Filters", lowpass(saw(pitch), 900) + highpass(saw(pitch), 70)
            + bandpass(saw(pitch), 600) + lowpass(saw(pitch), 1800 + 200 * x, 4)
            + highpass(saw(pitch), 300, .8) + bandpass(saw(pitch), 500, 12))
        instrument("Hit", x * oneshot(.02))
    )"));
}

TEST_CASE("music voice source: a voice writes the same script as when it was installed") {
    // A song names its players by the digest of their scripts, and collected
    // or portable voices carry only their code. One changed byte in what a
    // signal writes would leave every saved song that uses it without a player.
    Rig r;
    r.context.seed = 7;
    const auto p = r.program(R"lua(local tone = knob("Tone", 900, 100, 8000)
local depth = knob("Depth", .3, 0, 1)
local x = sine(pitch)
instrument("Waves", saw(pitch) * .1 + triangle(2 * pitch) * .2 - square(pitch / 2) * .3)
instrument("Math", (sin(x) - cos(x) / 3) * exp(-t) + abs(x) ^ 1.5 + tanh(-x))
instrument("Bounds", min(x, .4) + max(x, velocity) + 1 / (1 + pressure), {voices = 5})
instrument("Contours", attack(.002) * x + decay(.02) * x * adsr(.001, .01, .4, .03) * oneshot(.02))
instrument("Filters", lowpass(saw(pitch), tone) + highpass(saw(pitch), 70) + bandpass(saw(pitch), 600)
    + lowpass(saw(pitch), 1800 + 200 * x, 4) + highpass(saw(pitch), 300, .8) + bandpass(saw(pitch), 500, 12))
instrument("Voice", formant(pitch, tone, 120) + .2 * formant(pitch, 2400, 300) * depth)
instrument("Bars", harmonics(pitch, {1, .5, 0, .25, .125}) * velocity)
instrument("Tape", wrap(travel(pitch / 440) * 3 + depth) * sine(pitch * (1 + .01 * drift(4))) + noise() * .02)
instrument("Rung", resonate(noise() * decay(.01), pitch, .4, .2) + resonate(x * .1, pitch * 2.7, .2))
instrument("Kit", sine(by_key({C2 = 55, D2 = 180, [42] = 4000}) * (1 + 3 * decay(.02))) * oneshot(by_key({C2 = .2, D2 = .1, [42] = .05})))
instrument("Wide", pan(saw(pitch), depth * sine(3)) + stereo(lowpass(saw(pitch), 700), saw(pitch * 1.01)) * .5)
instrument("Echoed", (x + delay(x, .03, {max = .05, feedback = .4}) + delay(x, .01)) * decay(.1))
instrument("Long echo", (x + delay(x, .4 * depth, {max = 1, feedback = .4})) * decay(.1), {voices = 6})
local fold = component [[
struct Fold : Processor {
    double held = .25;
    double process(double in, double drive) {
        const double y = tanh(in * (1 + drive)) - .3 * held;
        held = lerp(held, y, .4);
        return y + .2 * delay(in, .002, .02, .5);
    }
};]]
instrument("Folded", fold(saw(pitch), depth) * decay(.3) * velocity, {words = {hard = {Depth = .6}, soft = {Depth = -.2}},
    gain = .4, dynamics = "level"})
instrument("Folded wide", stereo(fold(x, 1), fold(x, 2)) * velocity, {voices = 12, articulation = .7})
)lua");
    const std::map<std::string, std::string> installed = {
        {"Waves", "music_cb98bd1f74a071681e49c1946ea73bf0"},
        {"Math", "music_3b2cd7a72fd0e101c738039e5dd035d9"},
        {"Bounds", "music_a97366c8a24c8a5600f753158ec988b2"},
        {"Contours", "music_ea1055b3b300d27cf44241b457454775"},
        {"Filters", "music_73e4833477d4dd321c542861f4937fcc"},
        {"Voice", "music_fb09566886e87224c92f8caa4abe419d"},
        {"Bars", "music_00d328e774676d546e065cd19bbfce68"},
        {"Tape", "music_371792b370906c05b6b4e16de62ae739"},
        {"Rung", "music_fed2a8a8013ee03a1153447d1c3f8fca"},
        {"Kit", "music_d06353a5ce6caa88b01f5bef6541a3e9"},
        {"Wide", "music_f21dd115848d45e67526c15a6933ed09"},
        {"Echoed", "music_dcb998973498a92b027e8418eda92ebe"},
        {"Long echo", "music_7b728a7d05cdcf14358373fe5cee97dc"},
        {"Folded", "music_0c1590c7b1aa74a352ae78633289499b"},
        {"Folded wide", "music_14a8bd814b0aa61354f1f37a24e276dc"},
    };
    REQUIRE(p.score().instruments.size() == installed.size());
    for (const auto& [name, script] : installed) {
        CAPTURE(name);
        CHECK(requireValue(music::instrument(p, name)).script == script);
    }

    const auto voice = [&](const char* code) {
        return requireValue(music::instrument(r.program(code)));
    };
    const auto noise = voice("instrument('N',noise()*decay(.2))");
    const auto drift = voice("instrument('M',sine(pitch)*drift(40))");
    const auto key = voice("instrument('T Key',sine(pitch)*velocity*knob('Test',.55,0,1))");
    CHECK(noise.script == "music_c5aa7a07c6d25b85c1f38b505ac4969c");
    CHECK(drift.script == "music_e0973d67ba48e8ef199cd3642b47d44d");
    CHECK(key.script == "music_aa486b42bdf2078d0b18b15234bf8c69");
    CHECK(noise.randomSeed == 7);
    CHECK(drift.randomSeed == 7);
    CHECK_FALSE(key.randomSeed);
}

TEST_CASE("music voice source: the fingerprint names the voice, not its spelling") {
    Rig r;
    const auto print = [&](const std::string& code) {
        return requireValue(music::instrument(r.program(code))).fingerprint;
    };
    const auto base = print("instrument('V',sine(pitch)*knob('Tone',.5,0,1)*decay(.3))");
    CHECK(base.starts_with(std::string(music::kVoiceFingerprint) + ":"));
    CHECK(base.size() == music::kVoiceFingerprint.size() + 1 + 64);
    // Lua spelling, locals, unused controls and the seed of a voice without
    // noise do not change it.
    CHECK(print("local unused = knob('U', 0, 0, 1)\nlocal tone = sine(pitch)\n"
                "instrument('V', tone * knob('Tone', 0.5, 0, 1) * decay(0.3))") == base);
    r.context.seed = 99;
    CHECK(print("instrument('V',sine(pitch)*knob('Tone',.5,0,1)*decay(.3))") == base);
    r.context.seed = 1;
    // Everything a player hears or sees does.
    for (const char* other : {
             "instrument('W',sine(pitch)*knob('Tone',.5,0,1)*decay(.3))",
             "instrument('V',sine(pitch)*knob('Tone',.6,0,1)*decay(.3))",
             "instrument('V',sine(pitch)*knob('Tone',.5,0,2)*decay(.3))",
             "instrument('V',sine(pitch)*knob('Tint',.5,0,1)*decay(.3))",
             "instrument('V',sine(pitch)*knob('Tone',.5,0,1)*decay(.31))",
             "instrument('V',saw(pitch)*knob('Tone',.5,0,1)*decay(.3))",
             "instrument('V',sine(pitch)*knob('Tone',.5,0,1)*decay(.3),{voices=9})",
             "instrument('V',sine(pitch)*knob('Tone',.5,0,1)*decay(.3),{gain=.5})",
             "instrument('V',sine(pitch)*knob('Tone',.5,0,1)*decay(.3),{words={a={Tone=1}}})",
         }) {
        CAPTURE(other);
        CHECK(print(other) != base);
    }
    // A baked noise seed is part of the voice.
    const auto noisy = print("instrument('N',noise()*decay(.2))");
    r.context.seed = 2;
    CHECK(print("instrument('N',noise()*decay(.2))") != noisy);
}

TEST_CASE("music voice source: installed scripts verify with the generator that wrote them") {
    Rig r;
    const auto p = r.program("instrument('V',sine(pitch)*velocity*knob('Tone',.5,0,1))");
    const auto live = requireValue(music::instrument(p));
    CHECK(live.generator == music::kVoiceGenerator);

    // The exact installed bytes match, by inspection or with the probe.
    const auto matched = requireValue(music::matchInstrument(p, "V", live.source));
    CHECK(matched.source == live.source);
    CHECK(matched.id == live.id);
    CHECK(matched.fingerprint == live.fingerprint);
    const auto again = requireValue(music::regenerateInstrument(p, "V", live.source));
    CHECK(again.source == live.source);
    CHECK(again.generator == 1);

    // Any other text is refused, even when it would still compile.
    auto spaced = live.source + "\n";
    CHECK(requireError(music::matchInstrument(p, "V", spaced)).code == "music.instrument");
    auto other = live.source;
    other.replace(other.find("0.5"), 3, "0.6");
    CHECK(requireError(music::matchInstrument(p, "V", other)).code == "music.instrument");

    // A version line the generator does not support is never trusted.
    const auto body = live.source.substr(std::string_view("#include <supple/script.h>\n\n").size());
    const auto marked = [&](std::string_view line) {
        return "#include <supple/script.h>\n\n" + std::string(line) + body;
    };
    const auto next =
        "// Music voice generator " + std::to_string(music::kVoiceGenerator + 1) + "\n";
    for (const auto& text :
         {marked(next), marked("// Music voice generator 1\n"),
          marked("// Music voice generator 02\n"), marked("// Music voice generator 2x\n"),
          marked("// Music voice generator -2\n"), marked("// Music voice generator 2"), body,
          std::string(), std::string("// Generated from a named music voice.")}) {
        CAPTURE(text.substr(0, 80));
        CHECK(requireError(music::scriptGenerator(text)).code == "music.generator");
        CHECK(requireError(music::matchInstrument(p, "V", text)).code == "music.generator");
        CHECK(requireError(music::regenerateInstrument(p, "V", text)).code == "music.generator");
    }
    CHECK(requireError(music::scriptGenerator(marked(next))).message.find("newer") !=
          std::string::npos);
}

TEST_CASE("music voice source: independent noise keeps its declaration order") {
    Rig r;
    r.context.seed = 41;
    const auto p = r.program(R"(
        local unused = noise()
        local first, second, slow = noise(), noise(), drift(300)
        instrument("Reverse", lowpass(slow, 80) + second * .3 + first * first * .2)
        instrument("Difference", second - first)
    )");
    for (const auto& name : p.score().instruments) roundTrip(p, name, 41);
}

TEST_CASE("music voice source: constant signals are not folded and keep their exact values") {
    Rig r;
    roundTripAll(r.program(R"(
        instrument("Flat", .5)
        local two, three = (channels(2)), (channels(3))
        instrument("Scalars", (two + three) * .01 + two ^ three * .02 - (-two) * .03
            + two / three + (two - three) + min(.3, .4) + sin(.2))
        instrument("Exact", (1 / 3) * sine(pitch) + tanh(pitch * 5e-324)
            + min(2^63, velocity) + max(-1.7976931348623157e308, t) + 1e22 * 1e-22)
        instrument("Positive zero", max(0.0, sine(pitch)))
        instrument("Negative zero", max(-0.0, sine(pitch)) + 0.0 * t
            + knob("Bias", -0.0, -1, 1) + adsr(0, .01, -0.0, 0) * .1)
    )"));
}

TEST_CASE("music voice source: stereo graphs and either side of a pan") {
    Rig r;
    roundTripAll(r.program(R"(
        local x, y = saw(pitch), sine(pitch * 1.5)
        instrument("Both", pan(x, .3))
        instrument("Left", (channels(pan(x, -.4))))
        instrument("Right", (select(2, channels(pan(x, sine(3))))))
        local a, b = channels(pan(stereo(x, y), .2))
        instrument("Swapped", stereo(b, a))
        instrument("One input", b * .5)
        local left = channels(pan(x, .6))
        local hiss = noise()
        local _, right = channels(pan(x, .6))
        instrument("Interrupted", stereo(right * hiss, left))
        -- Adjacent left and right outputs can be successive pans on one wire.
        local inner = channels(pan(x, pitch))
        local _, outer = channels(pan(inner, pitch))
        instrument("Successive", outer)
        instrument("Constants", stereo(.25, -.75) * decay(.2))
        instrument("Pair filter", lowpass(stereo(x, hiss), stereo(300, 900), stereo(2, .5)))
        instrument("Same", stereo(y, y))
    )"));
}

TEST_CASE("music voice source: mapped keys and their one-shot lengths") {
    Rig r;
    const auto p = r.program(R"(
        local length = by_key({C2=.04, E2=.055, G2=.07})
        local level = by_key({[36]=-0.0, [40]=1/3, B2=.8})
        instrument("Kit", noise() * level * oneshot(length) * oneshot(.045))
        instrument("Fallback", sine(pitch * by_key({C4=.5, [127]=0}, 1.25)))
        instrument("One pad", sine(by_key({A4=93.7})))
    )");
    roundTripAll(p);
    CHECK(requireValue(music::instrument(p, "Kit")).mappedKeys == std::vector<int>{36, 40});
}

TEST_CASE("music voice source: only a sampling voice needs the recording") {
    Rig r;
    auto recording = std::make_shared<audio::AudioData>();
    recording->sampleRate = 24000;
    recording->channels.resize(2);
    for (int i = 0; i < 600; ++i) {
        recording->channels[0].push_back(static_cast<float>(i % 17) / 17.f);
        recording->channels[1].push_back(static_cast<float>(i % 23) / -23.f);
    }
    r.context.input = recording;
    const auto p = r.program(R"(
        local grain = instrument("Grain", sample(t + offset) * oneshot(.02))
        instrument("Wide", stereo(sample(t * pitch / 440, 2), sample(.02 - t, 1)))
        instrument("Moving", sample(stereo(t, t + .003), 1))
        instrument("Measured", sine(pitch) * level(0, .01) * input_seconds)
        play(grain, 0, 69, 1, {offset=.004})
    )");
    roundTripAll(p);
    CHECK(requireValue(music::instrument(p, "Grain")).material == recording);
    CHECK_FALSE(requireValue(music::instrument(p, "Measured")).material);
}

TEST_CASE("music voice source: printable names cannot escape their quotes") {
    Rig r;
    const std::vector<std::string> names{
        "a\"b'c\\", "\\n \\065 %s ${x}", "é7 日本語", "]] --[[ end ]]", " ", std::string(63, 'x')};
    for (const auto& name : names) {
        CAPTURE(name);
        const auto quoted = "[==[" + name + "]==]";
        const auto p =
            r.program("instrument(" + quoted + ", sine(pitch) * knob(" + quoted + ", .5, 0, 1))");
        REQUIRE(p.score().instruments == std::vector<std::string>{name});
        roundTrip(p);
    }
}

TEST_CASE("music voice source: the live node limit applies to deep and wide graphs") {
    Rig r;
    const auto deep = [&](int count) {
        return r.program("local x = sine(pitch) for i = 1, " + std::to_string(count - 2) +
                         " do x = tanh(x) end instrument('Deep', x)");
    };
    const auto full = deep(static_cast<int>(music::kLiveNodeLimit));
    REQUIRE(full.score().instrumentNodes.at("Deep") == music::kLiveNodeLimit);
    roundTrip(full);
    const auto over = deep(static_cast<int>(music::kLiveNodeLimit) + 1);
    REQUIRE(over.score().instrumentNodes.at("Deep") == music::kLiveNodeLimit + 1);
    requireError(music::voiceSource(over));

    // All 96 sources are needed after the last one has been declared.
    const auto wide = r.program(R"(
        local sources = {}
        for i = 1, 96 do sources[i] = noise() end
        local sum = sources[96]
        for i = 95, 1, -1 do sum = sum + sources[i] end
        instrument("Wide", tanh(sum))
    )");
    REQUIRE(wide.score().instrumentNodes.at("Wide") == music::kLiveNodeLimit);
    roundTrip(wide);
}

TEST_CASE("music voice source: a live voice can be too large for one music program") {
    Rig r;
    const auto p = r.program(R"(
        local sum = 0
        for i = 1, 32 do
            local values = {}
            for key = 0, 127 do values[key] = rand() end
            sum = sum + by_key(values)
        end
        instrument("Tables", sum * .01)
    )");
    REQUIRE(p.score().instrumentNodes.at("Tables") <= music::kLiveNodeLimit);
    requireValue(music::instrument(p));
    requireError(music::voiceSource(p));
}

TEST_CASE("music voice source: keyboard settings round trip independently of the score") {
    Rig r;
    const auto tuned = r.program(R"(
        local a=instrument("Violet",sine(pitch)*velocity,
            {gain=.75, voices=15, dynamics="articulation"})
        local b=instrument("Blue",sine(pitch)*velocity*by_key({C2=1}),
            {voices=8, dynamics="level", articulation=.4})
        play(a,0,36,.25,.5,0,.65)
        play(b,1,36,.25,.5,0,.65)
    )");
    const auto original = r.program(R"(
        local a=instrument("Violet",sine(pitch)*velocity)
        local b=instrument("Blue",sine(pitch)*velocity*by_key({C2=1}))
        play(a,0,36,.25,.5,0,.65)
        play(b,1,36,.25,.5,0,.65)
    )");
    CHECK(requireValue(music::render(tuned)).channels ==
          requireValue(music::render(original)).channels);
    for (const auto& label : {"Violet", "Blue"}) {
        CHECK(roundTrip(tuned, label) != roundTrip(original, label));
        CHECK(music::instrument(tuned, label)->id != music::instrument(original, label)->id);
    }
    const auto patch = requireValue(music::instrument(tuned, "Blue")).keyboard;
    CHECK(patch.gain == .25);
    CHECK(patch.voices == 8);
    CHECK(patch.articulation == .4);
    CHECK(patch.response() == "level");
    CHECK(requireValue(music::voiceSource(original, "Blue", patch)) == roundTrip(tuned, "Blue"));
    const auto simple = r.program("instrument('P',sine(pitch))");
    CHECK(roundTrip(simple) ==
          roundTrip(r.program("instrument('P',sine(pitch),{gain=.25,voices=8})")));
    requireError(music::voiceSource(simple, "P", patch));
    auto invalid = patch;
    invalid.voices = 65;
    requireError(music::voiceSource(tuned, "Blue", invalid));
}

TEST_CASE("music voice source: invalid keyboard settings point to the instrument") {
    Rig r;
    for (const auto* settings : {"true", "{level=.6}", "{gain=-.1}", "{gain=1.1}", "{gain=pitch}",
                                 "{voices=0}", "{voices=1.2}", "{voices=65}", "{articulation=-1}",
                                 "{articulation=1.01}", "{dynamics=1}", "{dynamics='colour'}"}) {
        CAPTURE(settings);
        auto why = requireError(music::compile(
            std::string("\ninstrument('X',sine(pitch)*velocity,") + settings + ")", r.context));
        REQUIRE(why.loc);
        CHECK(why.loc->line == 2);
    }
    for (const auto* settings : {"{dynamics='level'}", "{articulation=.3}"}) {
        auto why = requireError(
            music::compile(std::string("instrument('X',sine(pitch),") + settings + ")", r.context));
        CHECK(why.code == "music.instrument");
    }
}

TEST_CASE("music voice source: the key can set level, touch, or both") {
    Rig r;
    // The right side is a fixed tone. Only the left side responds to articulation.
    auto key = [&](const std::string& mode, double velocity) {
        auto program = r.program(
            "instrument('Key',stereo(velocity*sine(250),sine(250)),"
            "{gain=.5,articulation=.75,dynamics='" +
            mode + "'})");
        return requireValue(music::renderKey(program, {69, "", velocity, .12}));
    };
    const auto level = key("level", .5);
    const auto tone = key("articulation", .5);
    const auto both = key("both", .5);
    const auto full = key("both", 1.);
    // Away from the end taper. Gain and touch act independently.
    for (int ch = 0; ch < 2; ++ch) {
        const auto i = static_cast<std::size_t>(ch);
        for (std::size_t at = 1; at < 2000; at += 29) {
            const auto ref = static_cast<double>(full.channels[i][at]);
            CHECK(level.channels[i][at] == doctest::Approx(ref * (ch == 0 ? .375 : .5)));
            CHECK(tone.channels[i][at] == doctest::Approx(ref * (ch == 0 ? .5 : 1.)));
            CHECK(both.channels[i][at] == doctest::Approx(ref * (ch == 0 ? .25 : .5)));
        }
    }
    CHECK(std::abs(full.channels[1][48]) == doctest::Approx(.5));
}

TEST_CASE("music voice source: finger pressure belongs to a held key, separate from the strike") {
    Rig r;
    const auto p = r.program(R"(
        local base=knob("Pressure",.1,0,1)
        local voice=instrument("Wind",stereo(velocity*.1,base+pressure*.4)*adsr(0,0,1,.05),
          {gain=.5,dynamics="articulation",words={mute={Pressure=-.1}}})
        instrument("Bell",sine(pitch))
        play(voice,0,62,.5,{gain=.5,velocity=.75})
    )");
    const auto& keys = p.score().keyboards;
    CHECK(keys.at("Wind").pressure);
    CHECK_FALSE(keys.at("Bell").pressure);
    auto portable = r.program(roundTrip(p, "Wind"));
    CHECK(portable.score().keyboards.at("Wind").pressure);
    const auto scheduled = requireValue(music::renderEvent(p, 0));
    const music::KeyPress touch{62, "Wind", .75, .25};
    CHECK(requireValue(music::renderKey(p, touch)).channels == scheduled.channels);
    for (double pressure : {0., .25, 1.}) {
        CAPTURE(pressure);
        auto key = touch;
        key.pressure = pressure;
        const auto take = requireValue(music::renderKey(p, key));
        CHECK(take.channels == requireValue(music::renderKey(portable, key)).channels);
        CHECK(take.channels[0][240] == doctest::Approx(.0375));
        CHECK(take.channels[1][240] == doctest::Approx(.05 + .2 * pressure));
        key.word = "mute";
        const auto word = requireValue(music::renderKey(portable, key));
        CHECK(word.channels[0] == take.channels[0]);
        CHECK(word.channels[1][240] == doctest::Approx(.2 * pressure));
    }
    for (double bad : {-.1, 1.1, std::numeric_limits<double>::quiet_NaN()}) {
        auto key = touch;
        key.pressure = bad;
        auto e = requireError(music::renderKey(p, key));
        CHECK(e.path == "/pressure");
        CHECK_FALSE(e.hint.empty());
    }
    CHECK(requireError(music::renderKey(p, {62, "Bell", .6, .3, "", .1})).path == "/pressure");
    CHECK(requireValue(music::renderKey(p, touch)).channels == scheduled.channels);
}

TEST_CASE("music voice source: selection must identify a named voice") {
    Rig r;
    const auto two = r.program("instrument('A', sine(pitch)) instrument('B', saw(pitch))");
    requireError(music::voiceSource(two));
    requireError(music::voiceSource(two, "C"));
    requireError(music::voiceSource(two, "a"));
    CHECK(roundTrip(two, "A") != roundTrip(two, "B"));
    requireError(music::voiceSource(r.program("emit(sine(440), 0, 1)")));
    requireError(music::voiceSource(r.program("note(0, 60, 1)")));
}

TEST_CASE("music voice source: a ringing mode keeps its drive, tuning and initial blow") {
    Rig r;
    r.context.controls = {{"Ring", 3.18}};
    auto p = r.program(R"lua(
local sustain=knob("Ring",1.7,.1,5)
local wire=resonate(saw(pitch)*decay(.02),pitch,sustain)
local hit=by_key({[36]=.2,[52]=-.24,[80]=1})
local bell=resonate(wire,stereo(pitch,pitch*1.007),sustain*.7,
                    stereo(velocity*hit,hit*decay(.05)))
instrument("Struck",bell*oneshot(.16))
instrument("Bow",wire*adsr(.02,.03,.7,.1))
instrument("Wood",resonate(0,660,.5,.53)+resonate(0,660,.5,-.1))
)lua");
    roundTripAll(p);
    CHECK(roundTrip(p, "Struck").find("resonate(") != std::string::npos);
}

TEST_CASE("voice source: the two moving bands of a vowel stay phase locked") {
    Rig r;
    auto p = r.program(R"(
local f=pitch*(1+.015*sine(5.5))
local c=knob("Mouth",740,220,1600)
local high=formant(f,stereo(c*3,c*2.93),310)
local v=instrument("Choir",(formant(f,c+300*velocity,200)+.4*high)*decay(.25))
play(v,0,60,1)
)");
    const auto text = roundTrip(p);
    CHECK(text.find("formant(") != std::string::npos);
}
TEST_CASE("voice source: travel retains distinct stereo speeds, a shared clock and release") {
    Rig r;
    const auto p = r.program(R"(
local speed=knob("Travel",1,-2,2)
local hand=adsr(.01,0,1,.15)
local head=travel(stereo(pitch,-pitch*.99)*speed*hand)
local v=instrument("Tape",(sin(tau*head)+.17*cos(2*tau*head))*hand)
play(v,0,66,.3,{turn={Travel=-2}})
)");
    const auto text = roundTrip(p);
    CHECK(text.find("travel(") != std::string::npos);
}

TEST_CASE(
    "music words: the vocabulary travels with the voice and distinguishes installed players") {
    Rig r;
    auto pane = [&](std::string vocabulary) {
        return r.program(R"(
local tuning=control("Elsewhere",2,1,3)
local fog=knob("Cold air",.3,0,1)
local vowel=knob("Say \"ah\"",.1,0,1)
local f=sine(pitch)*(1-vowel)+sine(pitch*2)*vowel
local voice=instrument("Pane",f*fog*adsr(.005,0,1,.1),{gain=.2,words=)" +
                         vocabulary + "})");
    };
    const auto a = pane(
        R"({["tow-2"]={["Cold air"]=-.25},["dùm"]={["Say \"ah\""]=.65,["Cold air"]=.125},["end"]={}})");
    const auto b = pane(
        R"({["dùm"]={["Cold air"]=.125,["Say \"ah\""]=.65},["end"]={},["tow-2"]={["Cold air"]=-.25}})");
    const auto text = roundTrip(a);
    const auto copy = r.program(text);
    CHECK(text == roundTrip(b));
    CHECK(text.find("Elsewhere") == std::string::npos);
    CHECK(text.find("tow-2") != std::string::npos);
    const auto live = requireValue(music::instrument(a));
    CHECK(live.source.find("tow-2") == std::string::npos);
    CHECK(live.id == requireValue(music::instrument(b)).id);
    CHECK(live.id != requireValue(music::instrument(pane("{}"))).id);
    CHECK(requireValue(music::instrument(pane("{mm={}}"))).id !=
          requireValue(music::instrument(pane("{oh={}}"))).id);
    CHECK(requireValue(music::instrument(pane(R"({mm={["Cold air"]=.2}})"))).id !=
          requireValue(music::instrument(pane(R"({mm={["Cold air"]=.3}})"))).id);
    const auto plain = requireValue(music::renderKey(a, {63, "", .8, .15}));
    for (auto word : {"dùm", "tow-2", "end"}) {
        CAPTURE(word);
        const auto heard = requireValue(music::renderKey(a, {63, "Pane", .8, .15, word}));
        const auto again = requireValue(music::renderKey(copy, {63, "", .8, .15, word}));
        CHECK(heard.channels == again.channels);
        CHECK((heard.channels == plain.channels) == (std::string_view(word) == "end"));
    }
    const auto error = requireError(music::renderKey(copy, {63, "", .8, .15, "cold"}));
    CHECK(error.code == "music.word");
    CHECK(error.path == "/word");
    CHECK(error.hint.find("dùm") != std::string::npos);
}

TEST_CASE("music: a loop and its moving partner travel with a saved voice") {
    Rig r;
    const auto p = r.program(R"(
local speed=knob("Speed",1,-2,2)
local p=travel(stereo(pitch,-pitch)*speed)
local v=instrument("Reel",wrap(p)+wrap(p+.5)-1)
play(v,0,66,.3)
)");
    const auto text = roundTrip(p);
    CHECK(text.find("wrap(") != std::string::npos);
}
}  // namespace

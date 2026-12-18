// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// `delay(signal, seconds [, feedback [, maxSeconds]])` in music code: a
// built-in component with checked, generated text (docs/specs/music-delay.md).
#include <supple/music/music.h>
#include <supple/music/trace.h>

#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "../src/component.h"
#include "../src/delay_pool.h"
#include "../src/signal_delay.h"

using namespace supple;
using music::detail::Component;
using music::detail::DelayNote;
using music::detail::parseComponent;
using music::detail::signalDelayMax;
using music::detail::signalDelayText;

namespace {
struct Rig {
    time::TimeMap tempo;
    music::Context context{tempo, {}, 48000, 0, 4, 1, {}};
    Rig() { context.allowInstrumentOnly = true; }
    Result<music::Program> compile(std::string_view source) const {
        return music::compile(source, context);
    }
    music::Program program(std::string_view source) const {
        return requireValue(music::compile(source, context));
    }
    audio::AudioData render(std::string_view source) const {
        return requireValue(music::render(program(source)));
    }
};

Error refused(const Rig& rig, const std::string& source) {
    auto result = rig.compile(source);
    CAPTURE(source);
    REQUIRE_FALSE(result.ok());
    return result.error();
}

double peak(const audio::AudioData& a) {
    double p = 0;
    for (const auto& channel : a.channels)
        for (float x : channel) p = std::max(p, std::abs(double(x)));
    return p;
}

// 2^16 Hz: a whole number of samples is an exact number of seconds.
constexpr double kRate = 65536;

Component delayComponent(double maxSeconds) {
    auto parsed = parseComponent(signalDelayText(maxSeconds));
    REQUIRE(parsed.ok());
    return std::move(*parsed);
}

// The built-in component stepped over `in` with the offline player's own
// delay memory, `seconds` and `feedback` held constant.
std::vector<double> run(double maxSeconds, const std::vector<double>& in, double seconds,
                        double feedback, double rate = kRate) {
    const auto c = delayComponent(maxSeconds);
    DelayNote note;
    note.prepare(c.delays, rate);
    note.start();
    const Component::DelayLanes lanes{
        &note,
        [](void* context, std::size_t lane, double samples) noexcept {
            return static_cast<DelayNote*>(context)->read(static_cast<int>(lane), samples);
        },
        [](void* context, std::size_t lane, double x) noexcept {
            static_cast<DelayNote*>(context)->push(static_cast<int>(lane), x);
        },
        0};
    std::vector<double> out;
    for (double x : in) {
        const std::array<double, 3> now{x, seconds, feedback};
        out.push_back(c.step({}, now, rate, &lanes));
    }
    return out;
}

std::vector<double> impulse(std::size_t frames) {
    std::vector<double> x(frames, 0.0);
    x[0] = 1;
    return x;
}

// Every sample is 0 except those listed.
void expectOnly(const std::vector<double>& got,
                const std::vector<std::pair<std::size_t, double>>& want) {
    for (std::size_t i = 0; i < got.size(); ++i) {
        double expected = 0;
        for (const auto& [at, value] : want)
            if (at == i) expected = value;
        CAPTURE(i);
        REQUIRE(got[i] == expected);
    }
}
}  // namespace

TEST_CASE("signal delay: the generated text is canonical and holds only the maximum") {
    for (double most : {0.05, 0.25, 0.1 + 0.2 - 0.25, 1e-05, 0.0001, 0.001, 0.125, 1.5, 2.0}) {
        CAPTURE(most);
        const auto text = signalDelayText(most);
        const auto c = delayComponent(most);
        CHECK(c.canonical == text);
        CHECK(c.name == "Delay");
        CHECK(c.inputs == std::vector<std::string>{"signal", "seconds", "feedback"});
        CHECK(c.fields.empty());
        REQUIRE(c.delays.size() == 1);
        CHECK(c.delays[0] == most);
        CHECK(parseComponent(c.canonical)->code == c.code);
    }
    CHECK(signalDelayText(0.05) ==
          "struct Delay : Processor {\n"
          "    double process(double signal, double seconds, double feedback) {\n"
          "        return delay(signal, seconds, 0.05, feedback);\n"
          "    }\n"
          "};\n");
    // A component that delays by the largest allowed span still fits a voice.
    CHECK(music::detail::checkDelayLayout(delayComponent(2.0).delays).ok());
    // Texts the first release wrote (maxima up to 0.25) are unchanged.
    CHECK(signalDelayText(0.25).find("delay(signal, seconds, 0.25, feedback)") !=
          std::string::npos);
}

TEST_CASE("signal delay: the maximum is given, inferred from a constant, or 50 ms") {
    const auto value = [](std::optional<double> s, std::optional<double> m) {
        return requireValue(signalDelayMax(s, m));
    };
    CHECK(value(0.01, std::nullopt) == 0.01);
    CHECK(value(0.25, std::nullopt) == 0.25);
    CHECK(value(2.0, std::nullopt) == 2.0);
    CHECK(value(std::nullopt, 2.0) == 2.0);
    CHECK(value(1.5, 2.0) == 2.0);
    CHECK(value(std::nullopt, std::nullopt) == 0.05);
    CHECK(value(0.0, std::nullopt) == 0.05);
    CHECK(value(-1.0, std::nullopt) == 0.05);
    CHECK(value(std::nullopt, 0.2) == 0.2);
    CHECK(value(0.01, 0.2) == 0.2);
    CHECK(value(0.2, 0.2) == 0.2);
    CHECK(value(-1.0, 0.001) == 0.001);

    const double inf = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    for (double bad : {0.0, -0.0, -0.1, 2.0000001, 2.5, 1e300, inf, -inf, nan}) {
        CAPTURE(bad);
        const auto error = requireError(signalDelayMax(0.01, bad));
        CHECK(error.code == "music.arguments");
        CHECK(error.message.find("maxSeconds must be above 0 and at most 2.0") !=
              std::string::npos);
        CHECK_FALSE(error.hint.empty());
    }
    CHECK(requireError(signalDelayMax(0.1, 0.05)).message.find("longer than its maxSeconds") !=
          std::string::npos);
    CHECK(requireError(signalDelayMax(2.5, std::nullopt)).message.find("longer than 2.0") !=
          std::string::npos);
    CHECK(requireError(signalDelayMax(inf, std::nullopt)).code == "music.arguments");
    CHECK(requireError(signalDelayMax(nan, std::nullopt)).code == "music.arguments");
    CHECK(requireError(signalDelayMax(inf, 0.1)).message.find("finite") != std::string::npos);
    CHECK(requireError(signalDelayMax(nan, 0.1)).code == "music.arguments");
}

TEST_CASE("signal delay: impulses arrive exactly, with feedback halving each echo") {
    const double rate = kRate;
    // Ten samples back: the impulse comes out once, wet only.
    expectOnly(run(0.05, impulse(64), 10 / rate, 0, rate), {{10, 1.0}});
    // Feedback 0.5: echoes at 10, 20, 30, ... each half the last, exactly.
    expectOnly(run(0.05, impulse(64), 10 / rate, 0.5, rate),
               {{10, 1.0}, {20, 0.5}, {30, 0.25}, {40, 0.125}, {50, 0.0625}, {60, 0.03125}});
    // Negative feedback alternates the sign.
    expectOnly(run(0.05, impulse(40), 10 / rate, -0.5, rate), {{10, 1.0}, {20, -0.5}, {30, 0.25}});
    // A fraction of a sample interpolates linearly between its neighbours.
    expectOnly(run(0.05, impulse(16), 2.5 / rate, 0, rate), {{2, 0.5}, {3, 0.5}});
    expectOnly(run(0.05, impulse(16), 3.25 / rate, 0, rate), {{3, 0.75}, {4, 0.25}});
}

TEST_CASE("signal delay: at least one sample, at most the maximum, feedback below one") {
    const double rate = kRate;
    // Zero, negative and non-finite lengths read one sample back.
    expectOnly(run(0.05, impulse(8), 0, 0, rate), {{1, 1.0}});
    expectOnly(run(0.05, impulse(8), -1, 0, rate), {{1, 1.0}});
    expectOnly(run(0.05, impulse(8), std::numeric_limits<double>::quiet_NaN(), 0, rate),
               {{1, 1.0}});
    // A longer delay than the maximum stops at the maximum: 2^-10 s is 64 samples.
    expectOnly(run(0.0009765625, impulse(200), 1.0, 0, rate), {{64, 1.0}});
    // Feedback is clamped to ±0.999, so a loop of gain 5 still decays.
    const auto loud = run(0.05, impulse(64), 10 / rate, 5, rate);
    CHECK(loud[10] == 1.0);
    CHECK(loud[20] == 0.999);
    CHECK(loud[30] == 0.999 * 0.999);
    const auto inverted = run(0.05, impulse(64), 10 / rate, -5, rate);
    CHECK(inverted[20] == -0.999);
    // A non-finite input is stored as 0 and does not poison the line.
    std::vector<double> bad = impulse(32);
    bad[1] = std::numeric_limits<double>::infinity();
    expectOnly(
        run(0.05, bad, 4 / rate, 0.5, rate),
        {{4, 1.0}, {8, 0.5}, {12, 0.25}, {16, 0.125}, {20, 0.0625}, {24, 0.03125}, {28, 0.015625}});
}

TEST_CASE("signal delay: delay() in music code is the built-in component") {
    Rig rig;
    // Same call, same sound as declaring the text by hand.
    const auto builtIn = rig.render("emit(delay(saw(220), .003, .5) * .3, 0, 1)");
    const auto declared = rig.render("local d = component [[" + signalDelayText(0.003) +
                                     "]]\nemit(d(saw(220), .003, .5) * .3, 0, 1)");
    CHECK(peak(builtIn) > .01);
    CHECK(builtIn.channels == declared.channels);
    // Feedback defaults to none and maxSeconds to the constant delay.
    const auto plain = rig.render("emit(delay(saw(220), .003) * .3, 0, 1)");
    const auto zero = rig.render("emit(delay(saw(220), .003, 0, .003) * .3, 0, 1)");
    CHECK(plain.channels == zero.channels);
    CHECK(rig.compile("emit(delay(saw(220), .003, nil, .01), 0, 1)").ok());

    // The trace shows one component stage named Delay, on the calling line.
    const auto program = rig.program("local x = saw(220)\nemit(delay(x, .01, .25), 0, 1)");
    const auto trace = requireValue(music::trace(program, std::size_t{0}));
    const auto stage = std::find_if(trace.stages.begin(), trace.stages.end(),
                                    [](const auto& s) { return s.op == "component"; });
    REQUIRE(stage != trace.stages.end());
    CHECK(stage->label == "Delay");
    CHECK(stage->line == 2);
    REQUIRE(stage->component);
    CHECK(stage->component->inputs == std::vector<std::string>{"signal", "seconds", "feedback"});
    CHECK(stage->component->source == signalDelayText(0.01));
    REQUIRE(stage->inputs.size() == 3);
    CHECK(stage->inputs[0].name == "signal");
}

TEST_CASE("signal delay: a modulated delay gets 50 ms unless it names its maximum") {
    Rig rig;
    const auto source = [&](const std::string& call) {
        const auto program = rig.program("emit(" + call + ", 0, 1)");
        const auto trace = requireValue(music::trace(program, std::size_t{0}));
        const auto stage = std::find_if(trace.stages.begin(), trace.stages.end(),
                                        [](const auto& s) { return s.op == "component"; });
        REQUIRE(stage != trace.stages.end());
        REQUIRE(stage->component);
        return stage->component->source;
    };
    CHECK(source("delay(saw(220), .01 + .005 * sine(2))") == signalDelayText(0.05));
    CHECK(source("delay(saw(220), .01 + .005 * sine(2), .3, .2)") == signalDelayText(0.2));
    CHECK(source("delay(saw(220), 0)") == signalDelayText(0.05));
}

TEST_CASE("signal delay: stereo operands run one delay per side") {
    Rig rig;
    const auto pair =
        rig.render("emit(delay(stereo(saw(220), saw(330)), stereo(.002, .004), .3) * .3, 0, 1)");
    // A signal length gets the 50 ms maximum, so each side is the same component.
    const auto left = rig.render("emit(delay(saw(220), .002, .3, .05) * .3, 0, 1)");
    const auto right = rig.render("emit(delay(saw(330), .004, .3, .05) * .3, 0, 1)");
    REQUIRE(pair.channels.size() == 2);
    CHECK(peak(pair) > .01);
    CHECK(pair.channels[0] == left.channels[0]);
    CHECK(pair.channels[1] == right.channels[1]);
    const auto program = rig.program("emit(delay(stereo(saw(220), saw(330)), .01), 0, 1)");
    const auto trace = requireValue(music::trace(program, std::size_t{0}));
    CHECK(std::count_if(trace.stages.begin(), trace.stages.end(),
                        [](const auto& s) { return s.op == "component"; }) == 1);
}

TEST_CASE("signal delay: bad maxima and operands are refused at the call") {
    Rig rig;
    for (const std::string call :
         {"delay(saw(220), .01, 0, 0)", "delay(saw(220), .01, 0, -.1)",
          "delay(saw(220), .01, 0, 2.5)", "delay(saw(220), .01, 0, 1/0)",
          "delay(saw(220), .01, 0, 0/0)", "delay(saw(220), .1, 0, .05)", "delay(saw(220), 2.5)",
          "delay(saw(220), 1/0)", "delay(saw(220), .01, {max = 2.5})",
          "delay(saw(220), .1, {max = .05})", "delay(saw(220), .01, {max = 'long'})",
          "delay(saw(220), .01, {feedback = 'x'})", "delay(saw(220), .01, {maximum = 1})",
          "delay(saw(220), .01, {max = 1}, 1)", "delay(saw(220), .01, .5, {max = 1})"}) {
        const auto error = refused(rig, "local x = 1\nemit(" + call + ", 0, 1)");
        CAPTURE(call);
        CHECK(error.code == "music.arguments");
        CHECK_FALSE(error.hint.empty());
        REQUIRE(error.loc);
        CHECK(error.loc->line == 2);
    }
    // maxSeconds is a score value, never a signal.
    CHECK(refused(rig, "emit(delay(saw(220), .01, 0, sine(1)), 0, 1)").code == "music.arguments");
    CHECK(refused(rig, "emit(delay(saw(220), .01, 0, 'long'), 0, 1)").code == "music.arguments");
    CHECK(refused(rig, "emit(delay(saw(220)), 0, 1)").code == "music.arguments");
    CHECK(refused(rig, "emit(delay(saw(220), .01, 0, .1, 1), 0, 1)").code == "music.arguments");
    CHECK(refused(rig, "emit(delay('x', .01), 0, 1)").code == "music.arguments");
    // Buffers are data: the delay runs inside a voice.
    time::TimeMap tempo;
    music::Context data{tempo, {}, 48000, 0, 4, 1, {}};
    data.inspectOnly = true;
    const auto buffer = requireError(music::compile("delay(buffer.zeros(4), .01)", data));
    CHECK(buffer.code == "music.buffer");
    CHECK(buffer.message.find("not buffers") != std::string::npos);
    CHECK_FALSE(buffer.hint.empty());
}

TEST_CASE("signal delay: equal maxima share one component, distinct ones are limited") {
    Rig rig;
    std::string same;
    for (int i = 1; i <= 40; ++i)
        same += "local d" + std::to_string(i) + " = delay(saw(220), .001 * " +
                std::to_string(i % 5 + 1) + ", 0, .1)\n";
    CHECK(rig.compile(same + "emit(d1 + d40, 0, 1)").ok());
    std::string distinct;
    for (int i = 1; i <= 17; ++i)
        distinct += "local d" + std::to_string(i) + " = delay(saw(220), " + std::to_string(i) +
                    " / 1000)\n";
    const auto error = refused(rig, distinct + "emit(d1, 0, 1)");
    CHECK(error.code == "music.limit");
    CHECK(error.hint.find("maxSeconds") != std::string::npos);
    // The hint offers shared values a voice can hold and its 8 s in all.
    CHECK(error.hint.find("0.25") == std::string::npos);
    CHECK(error.hint.find("8 s") != std::string::npos);
    CHECK(error.path == "/source");
    REQUIRE(error.loc);
    CHECK(error.loc->line == 17);
}

TEST_CASE("signal delay: a voice's delays add up, per call and per stereo side") {
    Rig rig;
    // Four lines of 2 s fit one voice (8 s, 3072000 samples at 384 kHz).
    CHECK(rig.compile("emit(delay(saw(220), 2) + delay(saw(330), 2) + delay(saw(440), 2) + "
                      "delay(saw(550), 2), 0, 1)")
              .ok());
    CHECK(rig.compile("emit(delay(stereo(saw(220), saw(330)), 2) + "
                      "delay(stereo(saw(221), saw(331)), 2), 0, 1)")
              .ok());
    const auto refusedAt = [&](const std::string& source, int at) {
        const auto error = refused(rig, source);
        CHECK(error.code == "music.limit");
        CHECK(error.path == "/source");
        CHECK(error.message.find("at most 8.0 s fit") != std::string::npos);
        CHECK(error.hint.find("stereo side") != std::string::npos);
        CHECK(error.hint.find("8 s or less") != std::string::npos);
        REQUIRE(error.loc);
        CHECK(error.loc->line == at);
    };
    // Each call is within 2 s; their sum is not. The refusal names the
    // delay that tips the voice over, not the first or the emit.
    refusedAt(
        "local a = delay(saw(220), 2) + delay(saw(221), 2)\n"
        "local b = delay(saw(330), 2) + delay(saw(330), 1.5)\n"
        "local c = delay(saw(440), .6)\n\nemit(a + b + c, 0, 1)",
        3);
    // A stereo operand runs one line per side: four lanes of 2 s, then one more.
    refusedAt(
        "local x = stereo(saw(220), saw(330))\nlocal y = delay(x, 2) + delay(x, 1.9, {max = 2})\n"
        "emit(y + delay(x, .5), 0, 1)",
        3);
    // A voice built by instrument() is refused the same way.
    refusedAt(
        "local a = delay(saw(pitch), 2, {max = 2})\nlocal b = a + delay(saw(pitch), 1.9) + "
        "delay(saw(pitch), 1.95, {max = 2}) + delay(saw(pitch), 1.99, {max = 2})\n"
        "local c = b + delay(saw(pitch), .2)\n"
        "instrument('Too long', c, {gain = .3})",
        3);
    // Too many lanes: 65 calls of one shared maximum.
    std::string many = "local x = saw(220)\nlocal s = 0\n";
    for (int i = 0; i < 65; ++i)
        many += "s = s + delay(x, .00001 * " + std::to_string(i + 1) + ", 0, .001)\n";
    const auto stages = refused(rig, many + "emit(s, 0, 1)");
    CHECK(stages.code == "music.limit");
    CHECK(stages.path == "/source");
    CHECK(stages.message.find("65 delay stages") != std::string::npos);
    CHECK(stages.hint.find("stereo side") != std::string::npos);
    REQUIRE(stages.loc);
    CHECK(stages.loc->line == 67);
}

TEST_CASE("signal delay: a portable voice declares the component and needs no delay()") {
    Rig rig;
    const std::string program =
        "local v = instrument('Echo', delay(saw(pitch), .005, .4) * adsr(.004, .05, .7, .08), "
        "{gain = .3})\n";
    const auto original = rig.program(program);
    const auto live = requireValue(music::instrument(original));
    const auto source = requireValue(music::voiceSource(original));
    CAPTURE(source);
    CHECK(source.find("struct Delay : Processor") != std::string::npos);
    CHECK(source.find("component") < source.find("saw("));
    // The source is self-contained: it rebuilds without the delay() builtin.
    Rig song;
    const auto copy = song.program("delay = nil\n" + source);
    const auto again = requireValue(music::instrument(copy));
    CHECK(again.id == live.id);
    // Pinned: the ID follows the generated Delay text, so a change to that
    // text (or its number spelling) shows up here. The prefix is the
    // product's vendor ID, never spelled out in code.
    const std::string_view pinned = ".music.408dda3e3b40653bc4045b79982b0dd4";
    REQUIRE(live.id.size() > pinned.size());
    CHECK(std::string_view(live.id).substr(live.id.size() - pinned.size()) == pinned);
    CHECK(again.source == live.source);
    CHECK(requireValue(music::voiceSource(copy)) == source);
    const music::KeyPress key{57, "Echo", .8, .3};
    const auto a = requireValue(music::renderKey(original, key));
    const auto b = requireValue(music::renderKey(copy, key));
    CHECK(peak(a) > .01);
    CHECK(a.channels == b.channels);
}

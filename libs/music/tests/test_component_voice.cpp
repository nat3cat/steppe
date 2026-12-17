// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// `component [[...]]` inside music code: declared in Lua, rendered per note,
// written into the live script, carried in a portable voice and traced.
#include <supple/music/music.h>
#include <supple/music/trace.h>

#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../src/component.h"
#include "../src/plan.h"

using namespace supple;

namespace {
const std::string kOnePole =
    "local soft = component [[\n"
    "struct OnePole : Processor {\n"
    "    double y = 0;\n"
    "    double process(double in, double hz) {\n"
    "        const double g = 1 - exp(-6.283185307179586 * clamp(hz, 1, 0.49 * rate) / rate);\n"
    "        y += g * (in - y);\n"
    "        return y;\n"
    "    }\n"
    "};]]\n";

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

double furthest(const audio::AudioData& a, const audio::AudioData& b) {
    REQUIRE(a.channels.size() == b.channels.size());
    double error = 0;
    for (std::size_t c = 0; c < a.channels.size(); ++c) {
        REQUIRE(a.channels[c].size() == b.channels[c].size());
        for (std::size_t i = 0; i < a.channels[c].size(); ++i) {
            const double d = std::abs(double(a.channels[c][i]) - double(b.channels[c][i]));
            if (!std::isfinite(d)) return std::numeric_limits<double>::infinity();
            error = std::max(error, d);
        }
    }
    return error;
}
double peak(const audio::AudioData& a) {
    double p = 0;
    for (const auto& channel : a.channels)
        for (float x : channel) p = std::max(p, std::abs(double(x)));
    return p;
}

// Programs that only compute and report data.
struct DataRig {
    time::TimeMap tempo;
    music::Context context{tempo, {}, 48000, 0, 4, 1, {}};
    DataRig() { context.inspectOnly = true; }
    music::Program program(std::string_view source, const std::function<bool()>& stop = {}) const {
        return requireValue(music::compile(source, context, stop));
    }
    Error error(std::string_view source, const std::function<bool()>& stop = {}) const {
        return requireError(music::compile(source, context, stop));
    }
};
double number(const json::Value& v) { return v.isInt() ? double(v.asInt()) : v.asDouble(); }
std::vector<double> reported(const music::Program& program, std::string_view key) {
    const auto* v = program.score().report.find(key);
    REQUIRE(v);
    std::vector<double> out;
    for (std::size_t i = 0; i < v->size(); ++i) out.push_back(number(v->at(i)));
    return out;
}
std::string componentText(const std::string& declaration) {
    const auto from = declaration.find("[[") + 2;
    return declaration.substr(from, declaration.find("]]") - from);
}

Error refused(const Rig& rig, const std::string& source) {
    auto result = rig.compile(source);
    CAPTURE(source);
    REQUIRE_FALSE(result.ok());
    return result.error();
}
}  // namespace

TEST_CASE("music component: a one-pole component sounds like the built-in lowpass") {
    Rig rig;
    const auto mine = rig.render(kOnePole + "emit(soft(saw(220), 800) * .3, 0, 1)");
    const auto builtIn = rig.render("emit(lowpass(saw(220), 800) * .3, 0, 1)");
    CHECK(peak(mine) > .02);
    CHECK(furthest(mine, builtIn) < 1e-6);
    // A number operand is a constant signal, as for any operation.
    const auto dark = rig.render(kOnePole + "emit(soft(saw(220), 80) * .3, 0, 1)");
    CHECK(furthest(dark, mine) > .01);
}

TEST_CASE("music component: stereo operands run the processor once per side") {
    Rig rig;
    const auto pair = rig.render(
        kOnePole + "emit(soft(stereo(saw(220), saw(330)), stereo(500, 3000)) * .3, 0, 1)");
    const auto left = rig.render(kOnePole + "emit(soft(saw(220), 500) * .3, 0, 1)");
    const auto right = rig.render(kOnePole + "emit(soft(saw(330), 3000) * .3, 0, 1)");
    REQUIRE(pair.channels.size() == 2);
    CHECK(peak(pair) > .02);
    CHECK(pair.channels[0] == left.channels[0]);
    CHECK(pair.channels[1] == right.channels[1]);
    // The pair is one traced stage with its two sides.
    const auto program =
        rig.program(kOnePole + "emit(soft(stereo(saw(220), saw(330)), 900), 0, 1)");
    const auto trace = requireValue(music::trace(program, std::size_t{0}));
    const auto stage = std::find_if(trace.stages.begin(), trace.stages.end(),
                                    [](const auto& s) { return s.op == "component"; });
    REQUIRE(stage != trace.stages.end());
    CHECK(stage->stereo);
    CHECK(std::count_if(trace.stages.begin(), trace.stages.end(),
                        [](const auto& s) { return s.op == "component"; }) == 1);
}

TEST_CASE("music component: every note starts its own state, even when notes overlap") {
    Rig rig;
    // A counter: any state shared between notes would change the second note.
    const std::string count =
        "local count = component [[struct Count : Processor { double k = 0; double process(double "
        "in) { k += 1; return in * k / 48000; } };]]\n"
        "local v = instrument('Count', count(sine(pitch)) * .3)\n";
    const auto program = rig.program(count + "play(v, 0, 60, 1) play(v, .5, 60, 1)");
    REQUIRE(program.score().events.size() == 2);
    const auto first = requireValue(music::renderEvent(program, 0));
    const auto second = requireValue(music::renderEvent(program, 1));
    CHECK(peak(first) > .01);
    CHECK(first.channels == second.channels);
    // The score mixes both, each from its own start.
    const auto alone = rig.render(count + "play(v, 0, 60, 1)");
    const auto both = requireValue(music::render(program));
    const auto offset = static_cast<std::size_t>(program.score().events[1].start);
    for (std::size_t i = 0; i < offset; i += 97) CHECK(both.channels[0][i] == alone.channels[0][i]);
    // A key press starts from the declared state too.
    const auto key = requireValue(music::renderKey(program, {60, "Count", 1, .2}));
    const auto again = requireValue(music::renderKey(program, {60, "Count", 1, .2}));
    CHECK(key.channels == again.channels);
    CHECK(peak(key) > .01);
}

TEST_CASE("music component: work counts instructions and state, within the limits") {
    Rig rig;
    const auto plain = rig.program("emit(saw(220), 0, 1)");
    const auto shaped = rig.program(kOnePole + "emit(soft(saw(220), 800), 0, 1)");
    REQUIRE(plain.score().costs.size() == 1);
    REQUIRE(shaped.score().costs.size() == 1);
    // Saw and its frequency, then the component, its cutoff and its extra work.
    CHECK(plain.score().costs[0].nodes == 2);
    CHECK(shaped.score().costs[0].nodes > 4);
    CHECK(shaped.score().work > plain.score().work * 2);

    // A declaration repeated in a loop is one component.
    const std::string loop = "for i = 1, 2000 do " + kOnePole.substr(6) + " end\n" + kOnePole +
                             "emit(soft(saw(220), 800), 0, 1)";
    CHECK(rig.compile(loop).ok());

    // Rewording the text on every pass is refused before it grows slow.
    // Comments make each text new while the component stays the same.
    const auto reworded = refused(
        rig,
        "local f\nfor i = 1, 4000 do f = component('/* ' .. i .. ' */ struct C : Processor { "
        "double process(double in) { return in; } };') end\nemit(f(1), 0, 1)");
    CHECK(reworded.code == "music.limit");
    CHECK(reworded.message.find("KiB") != std::string::npos);
    REQUIRE(reworded.loc);
    CHECK(reworded.loc->line == 2);

    // At most 16 distinct components.
    std::string many;
    for (int i = 1; i <= 17; ++i)
        many += "component [[struct C : Processor { double process(double in) { return in * " +
                std::to_string(i) + "; } };]]\n";
    const auto tooMany = refused(rig, many + "emit(saw(220), 0, 1)");
    CHECK(tooMany.code == "music.limit");
    REQUIRE(tooMany.loc);
    CHECK(tooMany.loc->line == 17);
    // Sixteen is fine, and equal canonical texts are one component.
    std::string sixteen;
    for (int i = 1; i <= 16; ++i)
        sixteen += "component [[struct C : Processor { double process(double in) { return in * " +
                   std::to_string(i) + "; } };]]\n";
    sixteen += "component [[struct C : Processor {double process(double in){return in*1;}};]]\n";
    CHECK(rig.compile(sixteen + "emit(saw(220), 0, 1)").ok());

    // The call matches process().
    const auto arity = refused(rig, kOnePole + "emit(soft(saw(220)), 0, 1)");
    CHECK(arity.code == "music.arguments");
    CHECK(arity.message.find("OnePole takes 2 inputs") != std::string::npos);
    CHECK(arity.hint.find("in hz") != std::string::npos);
    CHECK(refused(rig, kOnePole + "emit(soft(saw(220), 1, 2), 0, 1)").code == "music.arguments");
    CHECK(refused(rig, kOnePole + "emit(soft(saw(220), 'x'), 0, 1)").code == "music.arguments");
    CHECK(refused(rig, "component(1)").code == "music.arguments");
    CHECK(refused(rig, "component()").code == "music.arguments");
}

TEST_CASE("music component: syntax errors point into the program") {
    Rig rig;
    // Line 3 of the program is line 2 of the component text.
    auto error = refused(rig,
                         "-- a bad filter\n"
                         "local f = component [[\n"
                         "struct Bad : Processor {\n"
                         "    double y = 0;\n"
                         "    double process(double in) { if (in) y = in; return y; }\n"
                         "};]]\n"
                         "emit(f(saw(220)), 0, 1)\n");
    INFO(error.toString());
    CHECK(error.code == "music.component");
    CHECK(error.path == "/source");
    CHECK_FALSE(error.hint.empty());
    REQUIRE(error.loc);
    CHECK(error.loc->line == 5);
    CHECK(error.loc->column == 33);
    // On the declaring line the column counts from the start of the program line.
    error = refused(rig, "local f = component [[struct Bad : Processor { int y = 0; }; ]]\n");
    REQUIRE(error.loc);
    CHECK(error.loc->line == 1);
    CHECK(error.loc->column == 48);
    // Computed text names the place inside it and points at the call.
    error = refused(rig,
                    "local text = 'struct Bad : Processor { int y = 0; };'\n"
                    "local f = component(text)\n");
    CHECK(error.code == "music.component");
    REQUIRE(error.loc);
    CHECK(error.loc->line == 2);
    CHECK(error.message.find("component text line 1, column 26") != std::string::npos);
}

TEST_CASE("music component: the live script holds only generated names and resets each strike") {
    Rig rig;
    const std::string voice =
        "local zq = component [[struct Zqlag : Processor { double zqy = 0.5; double zqz = -0.25;"
        " double process(double zqin, double zqhz) { const double zqg = zqhz / (zqhz + rate);"
        " zqy += zqg * (zqin - zqy); zqz = zqy; return zqy + zqz; } };]]\n"
        "local v = instrument('Lag', zq(saw(pitch), 300 + 2000 * velocity) * .3)\n";
    const auto program = rig.program(voice);
    const auto live = requireValue(music::instrument(program));
    CAPTURE(live.source);
    CHECK(live.source.find("zq") == std::string::npos);
    CHECK(live.source.find("Zq") == std::string::npos);
    CHECK(live.source.find("Processor") == std::string::npos);
    // Fields start, and restart on every strike, from their declared values.
    const auto start = live.source.find("void startVoice");
    REQUIRE(start != std::string::npos);
    const auto restart = live.source.substr(start, live.source.find("}", start) - start);
    CHECK(restart.find("= 0.5;") != std::string::npos);
    CHECK(restart.find("= -0.25;") != std::string::npos);
    CHECK(live.source.find("isFinite(") != std::string::npos);

    // Spelling, comments and unused components don't change the instrument.
    const auto respelled = rig.program(
        "-- notes\nlocal unused = component [[struct Spare : Processor { double process(double "
        "in) { return in; } };]]\n"
        "local zq = component [[struct Zqlag:Processor{double zqy=.5;double zqz=-.25;/* tweak */"
        "double process(double zqin,double zqhz){const double zqg=zqhz/(zqhz+rate);"
        "zqy+=zqg*(zqin-zqy);zqz=zqy;return zqy+zqz;}};]]\n"
        "local v = instrument('Lag', zq(saw(pitch), 300 + 2000 * velocity) * .3)\n");
    CHECK(requireValue(music::instrument(respelled)).id == live.id);
    // Names are part of the definition: a renamed input is another instrument.
    auto renamed = voice;
    for (auto at = renamed.find("zqin"); at != std::string::npos; at = renamed.find("zqin"))
        renamed.replace(at, 4, "zqsignal");
    CHECK(requireValue(music::instrument(rig.program(renamed))).id != live.id);
    // Another initial value is another instrument.
    auto changed = voice;
    changed.replace(changed.find("0.5"), 3, "0.4");
    CHECK(requireValue(music::instrument(rig.program(changed))).id != live.id);
}

TEST_CASE("music component: a voice without one keeps its instrument ID") {
    Rig rig;
    const std::string plain = "local v = instrument('Plain', lowpass(saw(pitch), 900) * .3)\n";
    const auto before = requireValue(music::instrument(rig.program(plain)));
    const auto after = requireValue(music::instrument(rig.program(kOnePole + plain)));
    CHECK(after.id == before.id);
    CHECK(after.source == before.source);
    const auto source = requireValue(music::voiceSource(rig.program(kOnePole + plain)));
    CHECK(source.find("component") == std::string::npos);
}

TEST_CASE("music component: a portable voice declares only what it runs and rebuilds the same") {
    Rig rig;
    const std::string program =
        kOnePole +
        "local spare = component [[struct Spare : Processor { double process(double in) { "
        "return -in; } };]]\n"
        "local wide = component [[struct Wide : Processor { double a = 1; double b = 2; double "
        "process(double l, double r, double amount, double hz) { const double t = a; a = b; b = t; "
        "return lerp(l, r, amount) * t / 2 + 0 * hz; } };]]\n"
        "local bright = knob('Bright', 2000, 200, 6000)\n"
        "local s = soft(stereo(saw(pitch), saw(pitch * 1.01)), 300 + bright * velocity)\n"
        "local v = instrument('Velvet', wide(s, soft(saw(pitch), 400), .5, pitch) * "
        "adsr(.004, .05, .7, .08), {gain = .3})\n";
    const auto original = rig.program(program);
    const auto live = requireValue(music::instrument(original));
    const auto source = requireValue(music::voiceSource(original));
    CAPTURE(source);
    CHECK(source.find("Spare") == std::string::npos);
    CHECK(source.find("OnePole") != std::string::npos);
    CHECK(source.find("Wide") != std::string::npos);
    // Each definition appears once, before the signals use it.
    CHECK(source.find("OnePole") == source.rfind("OnePole"));
    CHECK(source.find("component") < source.find("saw("));

    Rig song;
    const auto copy = song.program(source);
    const auto again = requireValue(music::instrument(copy));
    CHECK(again.id == live.id);
    CHECK(again.source == live.source);
    CHECK(requireValue(music::voiceSource(copy)) == source);
    // Both play the same key the same way.
    const music::KeyPress key{57, "Velvet", .8, .3};
    const auto a = requireValue(music::renderKey(original, key));
    const auto b = requireValue(music::renderKey(copy, key));
    CHECK(peak(a) > .01);
    CHECK(a.channels == b.channels);
}

TEST_CASE("music component: 4096 bytes of canonical text survive a voice round trip") {
    // Canonical text of exactly `size` bytes (head, locals, tail), and a
    // compact spelling of the same component that is much shorter.
    const auto declaration = [](std::size_t size) {
        const std::string head = "struct Long : Processor {\n    double process(double in) {\n";
        const std::string tail = "        return in;\n    }\n};\n";
        const std::string open = "        const double ", close = " = in;\n";
        std::string full = head, compact = "struct Long:Processor{double process(double in){";
        std::size_t room = size - head.size() - tail.size();
        const std::size_t fixed = open.size() + close.size();
        for (int i = 0; room > 0; ++i) {
            std::size_t len = std::min<std::size_t>(63, room - fixed);
            if (room - (fixed + len) > 0 && room - (fixed + len) < fixed + 8)
                len = (room - 2 * fixed) / 2;
            std::string local = "q" + std::to_string(i);
            local += std::string(len - local.size(), 'x');
            full += open + local + close;
            compact += "const double " + local + "=in;";
            room -= fixed + len;
        }
        return std::pair{full + tail, compact + "return in;}};"};
    };
    const auto [full, compact] = declaration(4096);
    REQUIRE(full.size() == 4096);
    REQUIRE(compact.size() < 4096);
    const std::string voice = "local v = instrument('Long', long(saw(pitch)) * .3)\n";
    Rig rig;
    // The full text read straight from the program is a 4096-byte Lua string.
    const auto direct = rig.program("local long = component [[" + full + "]]\n" + voice);
    const auto compactProgram = rig.program("local long = component [[" + compact + "]]\n" + voice);
    const auto live = requireValue(music::instrument(compactProgram));
    CHECK(requireValue(music::instrument(direct)).id == live.id);
    // voiceSource writes the 4096-byte canonical text as one quoted literal.
    const auto source = requireValue(music::voiceSource(compactProgram));
    CAPTURE(source);
    CHECK(source.find("q0") != std::string::npos);
    Rig song;
    const auto copy = song.program(source);
    const auto again = requireValue(music::instrument(copy));
    CHECK(again.id == live.id);
    CHECK(again.source == live.source);
    CHECK(requireValue(music::voiceSource(copy)) == source);
    // One canonical byte more is refused by the component checker, and a
    // 4097-byte Lua string by the compiler, whatever builds it.
    const auto [over, overCompact] = declaration(4097);
    REQUIRE(overCompact.size() < 4096);
    const auto grows = refused(rig, "local long = component [[" + overCompact + "]]\n" + voice);
    CHECK(grows.code == "music.component");
    CHECK(grows.message.find("4096-byte limit") != std::string::npos);
    const auto big = refused(rig, "local long = component('" + std::string(4097, ' ') + "')\n");
    CHECK(big.code == "music.memory");
    CHECK(big.message == "a Lua string would exceed 4096 bytes");
}

TEST_CASE("music component: the trace names the processor, its inlets and its sound") {
    Rig rig;
    const auto program =
        rig.program(kOnePole +
                    "local v = instrument('Soft', soft(saw(pitch), 300 + 2000 * velocity) * .3)\n"
                    "play(v, 0, 57, 1)");
    const auto trace = requireValue(music::trace(program, std::size_t{0}));
    const auto stage = std::find_if(trace.stages.begin(), trace.stages.end(),
                                    [](const auto& s) { return s.op == "component"; });
    REQUIRE(stage != trace.stages.end());
    CHECK(stage->label == "OnePole");
    CHECK(stage->line == 10);
    CHECK(stage->alternatives.empty());
    REQUIRE(stage->component);
    const auto& c = *stage->component;
    CHECK(c.name == "OnePole");
    CHECK(c.inputs == std::vector<std::string>{"in", "hz"});
    CHECK(c.states == 1);
    CHECK(c.instructions > 0);
    CHECK(c.cost == 1 + (c.instructions + c.states + 3) / 4);
    CHECK(c.source.find("y += g * (in - y);") != std::string::npos);
    REQUIRE(stage->inputs.size() == 2);
    CHECK(stage->inputs[0].name == "in");
    CHECK(stage->inputs[1].name == "hz");
    CHECK(stage->sound);
    CHECK(stage->listen);
    CHECK_FALSE(stage->bypass);
    const auto heard =
        requireValue(music::compare(program, std::size_t{0}, music::Listen::Tap, stage->id));
    CHECK(peak(heard.audio) > .01);
}

TEST_CASE("music component: over buffers it steps the processor exactly, once per frame") {
    DataRig rig;
    const auto program = rig.program(kOnePole + R"(
        local x = buffer.array({1, -0.5, 0.25, 0, 0.75, -1, 0.5}):with_rate(8000)
        local hz = buffer.array({100, 400, 1600, 3000, 3900, 50, 0.5}):with_rate(8000)
        report("both", soft(x, hz):table())
        report("scalar", soft(x, 700):table())
        report("again", soft(x, 700):table())
        report("first", soft(300, hz):table())
        local y = soft(x, 700)
        report("shape", #y, y:rate())
    )");
    const auto c = requireValue(music::detail::parseComponent(componentText(kOnePole)));
    const std::vector<double> x{1, -.5, .25, 0, .75, -1, .5};
    const std::vector<double> hz{100, 400, 1600, 3000, 3900, 50, .5};
    // The same Component::step a voice runs, from the declared state, at the
    // buffers' rate rather than the project's.
    auto expect = [&](auto in, auto cutoff) {
        std::vector<double> state(c.fields.size());
        c.reset(state);
        std::vector<double> out;
        for (std::size_t i = 0; i < x.size(); ++i) {
            const double operands[] = {in(i), cutoff(i)};
            out.push_back(c.step(state, operands, 8000));
        }
        return out;
    };
    CHECK(reported(program, "both") ==
          expect([&](std::size_t i) { return x[i]; }, [&](std::size_t i) { return hz[i]; }));
    const auto scalar =
        expect([&](std::size_t i) { return x[i]; }, [](std::size_t) { return 700.; });
    CHECK(reported(program, "scalar") == scalar);
    // Every call starts from the declared field values.
    CHECK(reported(program, "again") == scalar);
    CHECK(reported(program, "first") ==
          expect([](std::size_t) { return 300.; }, [&](std::size_t i) { return hz[i]; }));
    CHECK(reported(program, "shape") == std::vector<double>{7, 8000});
    CHECK(music::detail::liveBufferBytes() == 0);
}

TEST_CASE("music component: a recurrence over a buffer matches cumsum and costs its steps") {
    DataRig rig;
    const std::string sum =
        "local sum = component [[struct Sum : Processor { double s = 0; double process(double "
        "x, double k) { s += x * k; return s; } };]]\n"
        "local x = buffer.linspace(-1, 1, 4097)\n";
    const auto program = rig.program(sum + R"(
        local y = sum(x, 2)
        local d = y - (x * 2):cumsum()
        report("error", d:abs():max(), #y)
    )");
    const auto error = reported(program, "error");
    CHECK(error[0] < 1e-12);
    CHECK(error[1] == 4097);
    // Work per frame counts every instruction, every field, every input
    // and the output, charged once before the run.
    const auto before = rig.program(sum + "report('n', #x)").score().bufferStats.work;
    const auto after =
        rig.program(sum + "local y = sum(x, 2) report('n', #y)").score().bufferStats.work;
    const auto c = requireValue(music::detail::parseComponent(componentText(sum)));
    const auto perFrame = c.instructionCount() + c.fields.size() + c.inputs.size() + 1;
    CHECK(after - before == perFrame * 4097 + 16);
    // A component over a buffer adds no node to any voice.
    CHECK(program.score().events.empty());
}

TEST_CASE("music component: buffer operands must match and be real data") {
    DataRig rig;
    auto refusedWith = [&](const std::string& body, std::string_view code,
                           std::string_view message) {
        const auto e = rig.error(kOnePole + body);
        CAPTURE(body);
        CHECK(e.code == code);
        CHECK(e.message.find(message) != std::string::npos);
        CHECK_FALSE(e.hint.empty());
        CHECK(music::detail::liveBufferBytes() == 0);
        return e;
    };
    refusedWith("soft(buffer.zeros(4), buffer.zeros(5))", "music.buffer",
                "OnePole needs buffers of the same length");
    refusedWith("soft(buffer.zeros(4), buffer.zeros(4):with_rate(44100))", "music.buffer",
                "OnePole needs buffers with the same sample rate");
    refusedWith("soft(buffer.zeros(4), saw(220))", "music.buffer",
                "OnePole over buffers takes buffers and numbers, not a signal");
    refusedWith("soft(saw(220), buffer.zeros(4))", "music.buffer",
                "OnePole over buffers takes buffers and numbers, not a signal");
    refusedWith("soft(buffer.fft(buffer.zeros(4)), 100)", "music.buffer", "real buffer");
    const auto count =
        refusedWith("soft(buffer.zeros(4))", "music.arguments", "OnePole takes 2 inputs");
    CHECK(count.hint == "pass one buffer or number for each of in hz");
    // Without a buffer the call still builds a signal, with its own hint.
    CHECK(refused(Rig{}, kOnePole + "soft(saw(220))").hint ==
          "pass one signal or number for each of in hz");
}

TEST_CASE("music component: a long run over a buffer can be cancelled") {
    DataRig rig;
    constexpr std::int64_t kFrames = 200000;
    // Cancel only while the input and the result are both alive: admission
    // passes with just the input, so the stop must come from inside the run.
    const std::function<bool()> stop = [] {
        return music::detail::liveBufferBytes() >= 2 * 8 * kFrames;
    };
    const auto e = rig.error(kOnePole +
                                 "local x = buffer.ones(200000)\n"
                                 "report('n', #soft(x, 500))",
                             stop);
    CHECK(e.code == "job.cancelled");
    // The run's own check, not the interpreter's after the call returns.
    CHECK(e.message.find("music buffer work cancelled") != std::string::npos);
    CHECK(music::detail::liveBufferBytes() == 0);
}

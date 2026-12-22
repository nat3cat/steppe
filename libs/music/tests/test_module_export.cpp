// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// module(name, component, ports) in music code and the rack module source
// written from it (docs/specs/music-components.md#exported-modules). That the source
// compiles and plays as a rack module is tested in the engine
// (host/engine/tests/music/test_music_module.cpp).
#include <supple/music/music.h>
#include <supple/music/rack_module.h>

#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <string>
#include <string_view>

#include "../src/observer.h"

using namespace supple;

namespace {

const std::string kClay =
    "local clay = component [[\n"
    "struct Clay : Processor {\n"
    "    double y = 0;\n"
    "    double process(double x, double heat) {\n"
    "        y += 0.1 * (tanh((1 + 4 * heat) * x) - y);\n"
    "        return y;\n"
    "    }\n"
    "};]]\n";

const std::string kExport =
    "module('Clay', clay, {inputs = {x = 'audio', heat = 'cv'}, output = 'audio'})\n";

struct Rig {
    time::TimeMap tempo;
    music::Context context{tempo, {}, 48000, 0, 4, 1, {}};
    Rig() { context.allowInstrumentOnly = true; }
    music::Program program(std::string_view source) const {
        return requireValue(music::compile(source, context));
    }
    Error error(std::string_view source) const {
        return requireError(music::compile(source, context));
    }
};

const music::detail::Plan& planOf(const music::Program& p) {
    return music::detail::Inspector::plan(p);
}

bool contains(std::string_view text, std::string_view part) {
    return text.find(part) != std::string_view::npos;
}

}  // namespace

TEST_CASE("module() records an export and changes nothing else") {
    Rig rig;
    const std::string play = "play(clay(saw(pitch), 0.5), 0, 'C4', 1)\n";
    const auto without = rig.program(kClay + play);
    // After the play, so every node keeps its line.
    const auto with = rig.program(kClay + play + kExport);
    CHECK(music::moduleExports(without).empty());
    const auto exports = music::moduleExports(with);
    REQUIRE(exports.size() == 1);
    CHECK(exports[0].name == "Clay");
    CHECK(exports[0].slug == "clay");
    CHECK(exports[0].component == "Clay");
    CHECK(exports[0].line == 10);
    CHECK(exports[0].states == 1);
    CHECK(exports[0].delays == 0);
    // The performance, voices and sound are the same with and without it.
    const auto& a = planOf(without);
    const auto& b = planOf(with);
    CHECK(music::detail::sameArrangement(a, b));
    CHECK(a.voices == b.voices);
    CHECK(a.score.events.size() == b.score.events.size());
    const auto x = requireValue(music::render(without));
    const auto y = requireValue(music::render(with));
    CHECK(x.channels == y.channels);
}

TEST_CASE("module() returns nothing and an export-only program needs allowInstrumentOnly") {
    Rig rig;
    const auto p = rig.program(kClay +
                               "assert(module('Clay', clay, {inputs = {x = 'audio', "
                               "heat = 'cv'}}) == nil)\n");
    REQUIRE(music::moduleExports(p).size() == 1);
    CHECK(music::moduleExports(p)[0].output == music::PortKind::Audio);  // the default
    rig.context.allowInstrumentOnly = false;
    CHECK(rig.error(kClay + kExport).code == "music.empty");
}

TEST_CASE("ports follow process() order, with snake_case keys, kinds, normals and help") {
    Rig rig;
    const auto p = rig.program(
        "local f = component [[struct Mix : Processor {\n"
        "    double process(double out, double inHz, double gate) { return out * inHz + gate; }\n"
        "};]]\n"
        "module('Mix 2', f, {inputs = {gate = {kind = 'gate', normal = 1, help = 'Say \"go\".'},"
        " inHz = 'pitch', out = {kind = 'unipolar'}},"
        " output = {kind = 'cv', help = 'The sum.'}, description = 'Adds things.'})\n");
    const auto e = music::moduleExports(p).at(0);
    REQUIRE(e.inputs.size() == 3);
    CHECK(e.inputs[0].input == "out");
    CHECK(e.inputs[0].key == "out");
    CHECK(e.inputs[0].kind == music::PortKind::Unipolar);
    CHECK(e.inputs[1].input == "inHz");
    CHECK(e.inputs[1].key == "in_hz");
    CHECK(e.inputs[1].kind == music::PortKind::Pitch);
    CHECK(e.inputs[2].kind == music::PortKind::Gate);
    CHECK(e.inputs[2].normal == 1);
    CHECK(e.inputs[2].help == "Say \"go\".");
    CHECK(e.output == music::PortKind::Cv);
    CHECK(e.outputKey == "output");  // an input took "out"
    CHECK(e.outputHelp == "The sum.");
    CHECK(e.description == "Adds things.");
    CHECK(e.slug == "mix-2");

    const auto m = requireValue(music::rackModule(p));
    CHECK(m.id == music::defaultRackModuleId("mix-2"));
    CHECK(contains(m.source, "Input in0 = unipolarIn(\"out\").withKey(\"out\")"));
    CHECK(contains(m.source, "Input in1 = pitchIn(\"inHz\").withKey(\"in_hz\")"));
    CHECK(contains(m.source,
                   "Input in2 = gateIn(\"gate\").withKey(\"gate\").normal(1.0)"
                   ".help(\"Say \\\"go\\\".\");"));
    CHECK(contains(m.source,
                   "Output out = cvOut(\"Output\").withKey(\"output\")"
                   ".help(\"The sum.\");"));
    CHECK(contains(m.source, ".description = \"Adds things.\""));
    // No fields: no per-channel state.
    CHECK(!contains(m.source, "struct ChannelState"));
}

TEST_CASE("the module source is pure: same export, same bytes; comments do not count") {
    Rig rig;
    const auto first = requireValue(music::rackModule(rig.program(kClay + kExport)));
    const auto again = requireValue(music::rackModule(rig.program(kClay + kExport)));
    CHECK(first.source == again.source);
    const std::string spaced =
        "local clay = component [[\n"
        "struct Clay : Processor {  // a saturating lag\n"
        "    double y = 0;\n"
        "    double process(double x, double heat) { y += 0.1*(tanh((1+4*heat)*x)-y); return y; }\n"
        "};]]\n";
    const auto other = requireValue(music::rackModule(rig.program(spaced + kExport)));
    CHECK(other.source == first.source);
    // The checked component is shown, its state is per channel, and every
    // channel runs it.
    const auto& s = first.source;
    CHECK(s.starts_with("#include <supple/script.h>\n"));
    CHECK(contains(s, "//   struct Clay : Processor {\n"));
    CHECK(contains(s, "struct MusicModule : Module {"));
    CHECK(contains(s, ".name = \"Clay\""));
    CHECK(contains(s, ".id = \"" + music::defaultRackModuleId("clay") + "\""));
    CHECK(contains(s, "Input in0 = audioIn(\"x\").withKey(\"x\")"));
    CHECK(contains(s, "Input in1 = cvIn(\"heat\").withKey(\"heat\")"));
    CHECK(contains(s, "Output out = audioOut(\"Out\").withKey(\"out\")"));
    CHECK(contains(s, "        double s0 = 0.0;\n"));
    CHECK(contains(s, "Array<ChannelState, 16> lanes;"));
    CHECK(contains(s, "for (int c = 0; c < channels(); ++c) {"));
    CHECK(contains(s, "ChannelState& s = lanes[c];"));
    CHECK(contains(s, "out[c][i] = m_out;"));
    CHECK(!contains(s, "DelayPool"));
}

TEST_CASE("a component with delays gets lanes per channel") {
    Rig rig;
    const auto p = rig.program(
        "local echo = component [[struct Echo : Processor {\n"
        "    double process(double in, double t) { return in + 0.5 * delay(in, t, 0.1, 0.4); }\n"
        "};]]\n"
        "module('Echo', echo, {inputs = {['in'] = 'audio', t = {kind = 'cv', normal = 0.05}}})\n");
    const auto m = requireValue(music::rackModule(p));
    CHECK(m.exported.delays == 1);
    CHECK(contains(m.source, "struct DelayPool {"));
    CHECK(contains(m.source, "for (int v = 0; v < 16; ++v) {"));
    CHECK(contains(m.source, "Array<DelayLane, 16> lanes;"));
    CHECK(contains(m.source, "Array<ScratchBuffer<double>, 16> memory;"));
    CHECK(contains(m.source, "delays.prepare(sampleRate());"));
    CHECK(contains(m.source, "delays.read(c, 0, "));
    CHECK(contains(m.source, ".normal(0.05)"));
}

TEST_CASE("choosing an export and its id") {
    Rig rig;
    const auto none = rig.program(kClay + "play(clay(saw(pitch), 0), 0, 'C4', 1)\n");
    auto e = requireError(music::rackModule(none));
    CHECK(e.code == "music.module");
    CHECK(e.path == "/export");

    const auto two = rig.program(
        kClay + kExport + "module('Clay Hot', clay, {inputs = {x = 'audio', heat = 'cv'}})\n");
    e = requireError(music::rackModule(two));
    CHECK(e.message == "the score exports several modules");
    CHECK(e.hint == "choose one with export: Clay, Clay Hot");
    CHECK(requireValue(music::rackModule(two, "Clay Hot")).exported.slug == "clay-hot");
    e = requireError(music::rackModule(two, "Brick"));
    CHECK(e.hint == "it exports Clay, Clay Hot");

    const auto one = rig.program(kClay + kExport);
    const auto mine = requireValue(music::rackModule(one, "", {"com.me.clay"}));
    CHECK(mine.id == "com.me.clay");
    CHECK(contains(mine.source, ".id = \"com.me.clay\""));
    for (const char* bad : {"clay", "com..clay", "com.me.clay!", ".com.me", "com.me."}) {
        e = requireError(music::rackModule(one, "", {bad}));
        CHECK(e.path == "/id");
    }
}

TEST_CASE("module() refuses what it cannot export, clearly") {
    Rig rig;
    struct Case {
        std::string program, code, message;
    };
    const std::string ports = "{inputs = {x = 'audio', heat = 'cv'}}";
    const Case cases[] = {
        {"module('Clay', clay(saw(pitch), 0), " + ports + ")", "music.module",
         "module() exports a component, not a signal"},
        {"module('Clay', function(x, h) return clay(x, h) end, " + ports + ")", "music.module",
         "module() exports a component, not a Lua function or built-in signal"},
        {"module('Clay', lowpass, " + ports + ")", "music.module",
         "module() exports a component, not a Lua function or built-in signal"},
        {"module('Clay', 3, " + ports + ")", "music.module",
         "module() exports a component made with component [[...]]"},
        {"module(clay, clay, " + ports + ")", "music.arguments",
         "module() needs a name for the module first"},
        {"module('Clay', clay)", "music.arguments", ""},
        {"module('Clay', clay, 'audio')", "music.arguments",
         "module() needs a table of ports third"},
        {"module('9 lives', clay, " + ports + ")", "music.module",
         "'9 lives' is not a module name"},
        {"module('Clay', clay, {inputs = {x = 'audio'}})", "music.module",
         "inputs does not give a kind for heat"},
        {"module('Clay', clay, {inputs = {x = 'audio', heat = 'cv', y = 'cv'}})", "music.module",
         "Clay has no input 'y'"},
        {"module('Clay', clay, {inputs = {x = 'audio', heat = 'voltage'}})", "music.module",
         "input heat has no kind 'voltage'"},
        {"module('Clay', clay, {inputs = {x = 'audio', heat = 3}})", "music.module",
         "input heat needs a kind"},
        {"module('Clay', clay, {inputs = {x = 'audio', heat = {normal = 1}}})", "music.module",
         "input heat needs a kind"},
        {"module('Clay', clay, {inputs = {x = 'audio', heat = 'cv'}, ['\\1\\255'] = 1})",
         "music.module", "module() does not take '?\?'"},
        {"module('Clay', clay, {inputs = {x = 'audio', heat = {kind = 'cv', normal = 0/0}}})",
         "music.module", "input heat's normal is not a finite number"},
        {"module('Clay', clay, {inputs = {x = 'audio', heat = {kind = 'cv', range = 1}}})",
         "music.module", "input heat does not take 'range'"},
        {"module('Clay', clay, {inputs = {x = 'audio', heat = {kind = 'cv', help = 'a\\nb'}}})",
         "music.module", "input heat's help is not a short line of plain text"},
        {"module('Clay', clay, {inputs = {'audio', 'cv'}})", "music.module",
         "module()'s ports are named by strings"},
        {"module('Clay', clay, {inputs = 'audio'})", "music.module",
         "inputs is a table of process() parameters and their kinds"},
        {"module('Clay', clay, {inputs = {x = 'audio', heat = 'cv'}, outputs = {'audio'}})",
         "music.module", "module() does not take 'outputs'"},
        {"module('Clay', clay, {inputs = {x = 'audio', heat = 'cv'}, params = {}})", "music.module",
         "module() does not take 'params'"},
        {"module('Clay', clay, {inputs = {x = 'audio', heat = 'cv'}, stereo = true})",
         "music.module", "module() does not take 'stereo'"},
        {"module('Clay', clay, {inputs = {x = 'audio', heat = 'cv'}, output = 'midi'})",
         "music.module", "output has no kind 'midi'"},
        {"module('Clay', clay, {inputs = {x = 'audio', heat = 'cv'}, description = 4})",
         "music.module", "description is a sentence in quotes"},
        {"module('Clay', clay, " + ports + ")\nmodule('Clay', clay, " + ports + ")", "music.module",
         "module 'Clay' is already exported (line 9)"},
        {"module('Clay', clay, " + ports + ")\nmodule('clay', clay, " + ports + ")", "music.module",
         "modules 'Clay' and 'clay' would share the library name clay"},
    };
    for (const auto& c : cases) {
        CAPTURE(c.program);
        const auto e = rig.error(kClay + c.program + "\n");
        CHECK(e.code == c.code);
        if (!c.message.empty()) CHECK(e.message.find(c.message) != std::string::npos);
        CHECK(!e.hint.empty());
        REQUIRE(e.loc.has_value());
        CHECK(e.loc->line >= 9);
    }
    // The hints name what to do.
    auto e = rig.error(kClay +
                       "module('Clay', clay, {inputs = {x = 'audio', heat = 'cv'}, "
                       "params = {}})\n");
    CHECK(e.hint.find("patch a knob or cable into that port") != std::string::npos);
    e = rig.error(kClay +
                  "module('Clay', clay, {inputs = {x = 'audio', heat = 'cv', y = 'cv'}})\n");
    CHECK(e.hint == "inputs are named after its process() parameters: x, heat");
    e = rig.error(kClay + "module('Clay', clay(saw(pitch), 0), {inputs = {}})\n");
    CHECK(e.hint.find("not a signal made by calling it") != std::string::npos);
}

TEST_CASE("a parameter without a port key and too many exports are refused") {
    Rig rig;
    auto e = rig.error(
        "local f = component [[struct F : Processor { double process(double _x) { return _x; } "
        "};]]\nmodule('F', f, {inputs = {_x = 'audio'}})\n");
    CHECK(e.message == "input _x makes no port key");
    e = rig.error(
        "local f = component [[struct F : Processor { double process(double aB, double a_b) "
        "{ return aB + a_b; } };]]\nmodule('F', f, {inputs = {aB = 'audio', a_b = 'cv'}})\n");
    CHECK(e.message == "inputs aB and a_b make the same port key a_b");
    std::string many = kClay;
    for (int i = 1; i <= 17; ++i)
        many += "module('Clay " + std::to_string(i) +
                "', clay, {inputs = {x = 'audio', heat = "
                "'cv'}})\n";
    e = rig.error(many);
    CHECK(e.message == "use at most 16 module exports");
    CHECK(e.loc->line == 9 + 16);
}

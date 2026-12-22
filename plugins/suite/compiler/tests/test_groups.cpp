// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Group<T, N> and Params<N> in plug-ins: the same parameters and the same
// sound compiled either way and as C++, and what the compiler refuses.
#include <doctest/doctest.h>

#include <fstream>
#include <sstream>
#include <string>
#include <tuple>

#include "runner.h"
#include "supple/script_native.h"

namespace supple::script::group_test {
#include "groups.h"
}  // namespace supple::script::group_test

using namespace supple;
using script::group_test::Band;
using script::group_test::Groups;
using scripttest::Audio;

namespace {

std::string groupsSource() {
    const std::string file = __FILE__;
    std::ifstream in(file.substr(0, file.find_last_of("/\\") + 1) + "groups.h");
    REQUIRE(in);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

script::detail::NamedMembers membersOf(const Groups& g) {
    script::detail::NamedMembers all{{&g.trim, "trim"}, {&g.steps, "steps"}};
    const auto band = [&](const Band& b, const std::string& stem) {
        const std::pair<const script::Param*, const char*> members[] = {
            {&b.on, "on"}, {&b.shape, "shape"}, {&b.freq, "freq"}, {&b.gain, "gain"}, {&b.q, "q"}};
        for (const auto& [member, key] : members)
            all.emplace_back(member, (stem + "." + key).c_str());
    };
    for (int k = 0; k < g.bands.size(); ++k) {
        band(g.bands[k], "band" + std::to_string(k + 1));
        band(g.fine[k], "fb" + std::to_string(k + 1));
    }
    return all;
}

auto description(const script::detail::ParamModel& p) {
    return std::tie(p.key, p.id, p.kind, p.name, p.min, p.max, p.def, p.unit, p.curve, p.curveK,
                    p.choices, p.choiceKeys, p.group, p.description, p.smoothingMs, p.modulatable,
                    p.activeWhen);
}

// The first error of a plug-in with these declarations before it and members
// in it; "" when it compiles.
std::string refusal(const std::string& before, const std::string& members,
                    const std::string& body = "") {
    const auto r =
        scriptc::compile("#include <supple/script.h>\n" + before +
                         "\nstruct P : Effect { static constexpr Info info = {.name = \"P\", .id = "
                         "\"com.example.p\"};\n" +
                         members + "\nvoid process(Block& io) { " + body + " } };");
    for (const auto& m : r.diagnostics)
        if (m.error) {
            CHECK_MESSAGE(!m.hint.empty(), m.code << ": " << m.message);
            return m.code;
        }
    return "";
}

}  // namespace

TEST_CASE("a group's parameters are described the same as C++ and as a script") {
    const script::detail::NativeCode<Groups> native(membersOf);
    const auto r = scriptc::compile(groupsSource());
    REQUIRE_MESSAGE(r.program, scriptc::toText(r.diagnostics));
    const auto& jit = *r.program;
    REQUIRE(jit.params().size() == 35);
    REQUIRE(native.params().size() == 35);
    for (std::size_t i = 0; i < 35; ++i) {
        CAPTURE(jit.params()[i].member);
        CHECK(description(jit.params()[i]) == description(native.params()[i]));
    }
    CHECK(jit.factoryPatches() == native.factoryPatches());

    const auto& level = jit.params()[4];
    CHECK(level.member == "bands[0].gain");
    CHECK(level.name == "Band 1 Gain");
    CHECK(level.group == "Band 1");
    CHECK(level.key == "band1.level");  // withKey() in the struct
    CHECK(level.activeWhen.at(0).param == 1);
    CHECK(jit.params()[3].def == 100);  // each element's own default
    CHECK(jit.params()[8].def == 1000);
    CHECK(jit.params()[11].def == 0);
    CHECK(jit.params()[5].group == "Band 1/Fine");
    CHECK(jit.params()[16].key == "fb1.on");
    CHECK(jit.params()[34].key == "steps_4");
    CHECK(jit.params()[34].def == 12);
}

TEST_CASE("a group sounds the same as C++ and as a script, past its end too") {
    const auto play = [](auto& runner) {
        Audio audio(2, 64);
        for (std::size_t c = 0; c < 2; ++c)
            for (std::size_t i = 0; i < 64; ++i)
                audio.data[c][i] = 0.01 * double(i) - 0.2 * double(c);
        runner.prepare();
        runner.update();
        runner.process(audio, 16);
        for (std::size_t p = 0; p < 35; ++p) runner.set(p, 0.25 * double(p % 5));
        runner.update();
        runner.process(audio, 16);
        return std::pair(audio, runner.instance.status.outOfRange.load());
    };
    scripttest::NativeRunner<Groups> native;
    const auto [expected, spares] = play(native);
    CHECK(spares == 6);  // bands[9], bands[-1] and steps[4], in both updates
    for (const bool interpret : {false, true}) {
        CAPTURE(interpret);
        const auto r = scriptc::compile(groupsSource(), {.interpret = interpret});
        REQUIRE(r.program);
        scripttest::JitRunner jit(r.program);
        const auto [audio, outOfRange] = play(jit);
        CHECK(audio == expected);
        CHECK(outOfRange == spares);
    }
}

TEST_CASE("what a group cannot hold or be is refused with a reason") {
    const std::string pad = "struct Pad { Param level = decibels(\"Level\", -48, 6, 0); };";
    CHECK(refusal(pad, "Group<Pad, 4> pads = group(\"Pad\");", "io[0][0] = pads[3].level;") == "");
    // The declaration.
    CHECK(refusal(pad, "Group<Pad, 65> pads = group(\"Pad\");") == "script.group.size");
    CHECK(refusal(pad, "Group<Pad, 0> pads = group(\"Pad\");") == "script.group.size");
    CHECK(refusal(pad, "Group<double, 4> pads = group(\"Pad\");") == "script.group.element");
    CHECK(refusal("struct S { double x = 0; };", "Group<S, 4> pads = group(\"Pad\");") ==
          "script.group.element");
    CHECK(refusal(pad, "Group<Pad, 4> pads;") == "script.group.declaration");
    CHECK(refusal(pad, "Group<Pad, 4> pads = group(\"\");") == "script.group.declaration");
    CHECK(refusal(pad, "Group<Pad, 4> pads = group(\"Pad\", \"4 pads\");") ==
          "script.group.declaration");
    CHECK(refusal(pad + " struct Both { Group<Pad, 4> pads = group(\"Pad\"); };", "Both both;") ==
          "script.param.location");
    // The struct.
    CHECK(refusal("struct Pad { Param level = percent(\"Level\", 50); double peak = 0; };",
                  "Group<Pad, 4> pads = group(\"Pad\");") == "script.group.member");
    CHECK(refusal("struct Pad { Param level = percent(\"Level\", 50).withId(7); };",
                  "Group<Pad, 4> pads = group(\"Pad\");") == "script.param.id");
    CHECK(refusal("struct Pad { Param level = percent(\"Level\", 50).defaults({1, 2, 3}); };",
                  "Group<Pad, 2> pads = group(\"Pad\");") == "script.param.defaults");
    CHECK(refusal("struct Pad { Param level = percent(\"Level\", 50).defaults({1, 200}); };",
                  "Group<Pad, 2> pads = group(\"Pad\");") == "script.param.defaults");
    CHECK(refusal(pad, "Pad pad;") == "script.param.location");
    // Use.
    const std::string pads = "Group<Pad, 4> pads = group(\"Pad\");";
    CHECK(refusal(pad, pads, "auto one = pads[1];") == "script.local.param_copy");
    CHECK(refusal(pad, pads, "pads[1].level = 3;") == "script.param.read_only");
    CHECK(refusal(pad, pads + " void louder(Pad p) {}", "louder(pads[1]);") ==
          "script.param.location");
    CHECK(refusal("", "Param level = percent(\"Level\", 50).defaults({1, 2});") ==
          "script.param.defaults");
    // A script of its own `Group` and group() means those.
    CHECK(refusal("struct Group { double x = 1; }; double group(double x) { return x; }",
                  "Group g;", "io[0][0] = group(g.x);") == "");
}

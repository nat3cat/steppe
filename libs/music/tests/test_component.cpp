// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>
#include "../src/component.h"

using supple::music::detail::Component;
using supple::music::detail::parseComponent;

namespace {
constexpr const char* kOnePole =
    "struct OnePole : Processor { double y = 0; double process(double in, double hz) { const "
    "double g = 1 - exp(-6.283185307179586 * clamp(hz, 1, 0.49 * rate) / rate); y += g * (in - "
    "y); return y; } };";

Component parse(std::string_view text) {
    auto r = parseComponent(text);
    INFO(text);
    if (!r) INFO(r.error().toString());
    REQUIRE(r.ok());
    return std::move(r).value();
}

struct Failure {
    int line, column;
    std::string message, hint;
};
Failure reject(std::string_view text) {
    auto r = parseComponent(text);
    INFO(text);
    REQUIRE_FALSE(r.ok());
    const auto& e = r.error();
    CHECK(e.code == "music.component");
    REQUIRE(e.loc.has_value());
    CHECK_FALSE(e.hint.empty());
    return {e.loc->line, e.loc->column, e.message, e.hint};
}

std::string wrap(std::string_view body, std::string_view fields = "",
                 std::string_view params = "double in") {
    return "struct C : Processor { " + std::string(fields) + " double process(" +
           std::string(params) + ") { " + std::string(body) + " } };";
}

// The same arithmetic, in the same order, as the musician's OnePole.
struct ReferencePole {
    double y = 0;
    double process(double in, double hz, double rate) {
        const double c = hz < 1 ? 1 : (0.49 * rate < hz ? 0.49 * rate : hz);
        const double g = 1 - std::exp(-6.283185307179586 * c / rate);
        y += g * (in - y);
        if (std::abs(y) < 1e-30) y = 0;
        return y;
    }
};
}  // namespace

TEST_CASE("component: the one-pole example parses to canonical text and instructions") {
    const auto c = parse(kOnePole);
    CHECK(c.name == "OnePole");
    CHECK(c.inputs == std::vector<std::string>{"in", "hz"});
    CHECK(c.fields == std::vector<std::string>{"y"});
    CHECK(c.init == std::vector<double>{0.0});
    CHECK(c.canonical ==
          "struct OnePole : Processor {\n"
          "    double y = 0.0;\n"
          "    double process(double in, double hz) {\n"
          "        const double g = 1.0 - exp(-6.283185307179586 * clamp(hz, 1.0, 0.49 * rate) / "
          "rate);\n"
          "        y += g * (in - y);\n"
          "        return y;\n"
          "    }\n"
          "};\n");
    CHECK(c.instructionCount() > 0);
    CHECK(c.instructionCount() <= 16);
    const auto again = parse(c.canonical);
    CHECK(again == c);
    CHECK(again.code == c.code);
    CHECK(again.next == c.next);
    CHECK(again.result == c.result);
}

TEST_CASE("component: interpreter matches a hand-written one-pole sample for sample") {
    const auto c = parse(kOnePole);
    ReferencePole ref;
    std::array<double, 1> state{};
    c.reset(state);
    const double rate = 48000;
    double phase = 0;
    for (int i = 0; i < 20000; ++i) {
        phase += 220.0 / rate;
        phase -= std::floor(phase);
        const double saw = 2 * phase - 1;
        const double hz = 300 + 2000 * (i % 5000) / 5000.0 + (i > 15000 ? 1e6 : 0);
        const std::array<double, 2> in{saw, hz};
        const double got = c.step(state, in, rate);
        const double want = ref.process(saw, hz, rate);
        REQUIRE(got == want);
        REQUIRE(state[0] == ref.y);
    }
    // A filter settles at zero rather than in denormals.
    for (int i = 0; i < 200000; ++i) c.step(state, std::array<double, 2>{0.0, 300.0}, rate);
    CHECK(state[0] == 0.0);
}

TEST_CASE("component: canonical text strips comments and keeps names, constants and order") {
    const auto c = parse(
        "// leading\r\nstruct Shape/*x*/:Processor{\n double a=-0.25;double b=1e-3;\n"
        "double process(const double x,double drive){ /* gain */\n"
        "const double k=+drive*(x-a)/(b*2)-(-x);\n a=a-(b-k); b*=-k;// tail\n return "
        "tanh(k)+-pi+twoPi*2; }};\n// trailing");
    CHECK(c.canonical ==
          "struct Shape : Processor {\n"
          "    double a = -0.25;\n"
          "    double b = 0.001;\n"
          "    double process(double x, double drive) {\n"
          "        const double k = drive * (x - a) / (b * 2.0) - -x;\n"
          "        a = a - (b - k);\n"
          "        b *= -k;\n"
          "        return tanh(k) + -pi + twoPi * 2.0;\n"
          "    }\n"
          "};\n");
    CHECK(parse(c.canonical).canonical == c.canonical);
    // Grouping that changes floating-point results survives.
    const auto grouped = parse(wrap("return (in + 1) + (in + 2) - (in - (in - 3));"));
    CHECK(grouped.canonical.find("in + 1.0 + (in + 2.0) - (in - (in - 3.0))") != std::string::npos);
    const auto negs = parse(wrap("return - -in * -(in + 1);"));
    CHECK(negs.canonical.find("return -(-in) * -(in + 1.0);") != std::string::npos);
    CHECK(parse(negs.canonical) == negs);
    // Exact constants: shortest round-trip spelling of the parsed double.
    const auto exact =
        parse(wrap("return in * 0.1000000000000000055511151231257827 + 1e300 + "
                   "4.9406564584124654e-300;"));
    const auto reparsed = parse(exact.canonical);
    CHECK(reparsed.code == exact.code);
    CHECK(exact.canonical.find("0.1 + 1e+300 + 4.9406564584124654e-300") != std::string::npos);
}

TEST_CASE("component: equality follows canonical meaning") {
    CHECK(parse(wrap("return in*2;")) == parse(wrap(" return in * 2.0 ; /* twice */")));
    CHECK_FALSE(parse(wrap("return in*2;")) == parse(wrap("return in*3;")));
    CHECK_FALSE(parse(wrap("return in*2;")) == parse(wrap("return (in*2);", "double z = 0;")));
    CHECK_FALSE(parse(wrap("return x*2;", "", "double x")) == parse(wrap("return in*2;")));
}

TEST_CASE("component: state writes land together and later reads see new values") {
    const auto c = parse(wrap("const double t = a; a = b; b = t; return a * 10 + in;",
                              "double a = 1; double b = 2;"));
    std::array<double, 2> s{};
    c.reset(s);
    CHECK(c.step(s, std::array<double, 1>{0.5}, 48000) == 20.5);
    CHECK(s == std::array<double, 2>{2, 1});
    CHECK(c.step(s, std::array<double, 1>{0.0}, 48000) == 10.0);
    CHECK(s == std::array<double, 2>{1, 2});
}

TEST_CASE("component: non-finite results reset state and tiny state settles") {
    const auto c = parse(wrap("y += in; return y;", "double y = 0.5;"));
    std::array<double, 1> s{0.5};
    CHECK(c.step(s, std::array<double, 1>{1.0}, 48000) == 1.5);
    CHECK(c.step(s, std::array<double, 1>{std::numeric_limits<double>::infinity()}, 48000) == 0.0);
    CHECK(s[0] == 0.5);
    CHECK(c.step(s, std::array<double, 1>{std::numeric_limits<double>::quiet_NaN()}, 48000) == 0.0);
    CHECK(s[0] == 0.5);
    // Output alone going non-finite resets too.
    const auto d = parse(wrap("y = y + 1; return in / 0;", "double y = 0;"));
    std::array<double, 1> t{3};
    CHECK(d.step(t, std::array<double, 1>{1.0}, 48000) == 0.0);
    CHECK(t[0] == 0.0);
    const auto tiny = parse(wrap("y *= 1e-20; return y + in;", "double y = 1e-15;"));
    std::array<double, 1> u{1e-15};
    CHECK(tiny.step(u, std::array<double, 1>{0.0}, 48000) == doctest::Approx(1e-35));
    CHECK(u[0] == 0.0);
}

TEST_CASE("component: every function runs as Script Player defines it") {
    struct Case {
        const char* call;
        double want;
    };
    // Read at run time so the compiler cannot fold the reference with a
    // more exact library than the one the component calls.
    volatile double vx = 0.3, vy = 0.7, vz = -0.2;
    const double x = vx, y = vy, z = vz;
    const Case cases[] = {{"sin(a)", std::sin(x)},
                          {"cos(a)", std::cos(x)},
                          {"tan(a)", std::tan(x)},
                          {"asin(a)", std::asin(x)},
                          {"acos(a)", std::acos(x)},
                          {"atan(a)", std::atan(x)},
                          {"atan2(a, b)", std::atan2(x, y)},
                          {"sinh(a)", std::sinh(x)},
                          {"cosh(a)", std::cosh(x)},
                          {"tanh(a)", std::tanh(x)},
                          {"exp(a)", std::exp(x)},
                          {"exp2(a)", std::exp2(x)},
                          {"log(a)", std::log(x)},
                          {"log2(a)", std::log2(x)},
                          {"log10(a)", std::log10(x)},
                          {"pow(a, b)", std::pow(x, y)},
                          {"sqrt(a)", std::sqrt(x)},
                          {"cbrt(a)", std::cbrt(x)},
                          {"floor(c)", std::floor(z)},
                          {"ceil(c)", std::ceil(z)},
                          {"trunc(c)", std::trunc(z)},
                          {"round(c)", std::round(z)},
                          {"fmod(b, a)", std::fmod(y, x)},
                          {"hypot(a, b)", std::hypot(x, y)},
                          {"abs(c)", 0.2},
                          {"min(a, b)", x},
                          {"max(a, b)", y},
                          {"clamp(c, a, b)", x},
                          {"lerp(a, b, c)", x + (y - x) * z},
                          {"sign(c)", -1.0},
                          {"mtof(a * 100)", 440.0 * std::exp2((x * 100 - 69.0) / 12.0)},
                          {"ftom(b * 1000)", 69.0 + 12.0 * std::log2(y * 1000 / 440.0)}};
    for (const auto& k : cases) {
        INFO(std::string(k.call));
        const auto c =
            parse(wrap(std::string("return ") + k.call + ";", "", "double a, double b, double c"));
        std::array<double, 0> s{};
        CHECK(c.step(s, std::array<double, 3>{x, y, z}, 48000) == k.want);
    }
    // abs keeps the sign of zero as Script Player's does; clamp passes NaN.
    const auto a = parse(wrap("return abs(in);"));
    std::array<double, 0> none{};
    CHECK(std::signbit(a.step(none, std::array<double, 1>{-0.0}, 48000)));
}

TEST_CASE("component: limits are enforced") {
    std::string body;
    for (int i = 0; i < 64; ++i) body += "y += in * " + std::to_string(i + 1) + ";";
    CHECK(reject(wrap(body + " return y;", "double y = 0;")).message.find("too long to run") !=
          std::string::npos);
    std::string fine;
    for (int i = 0; i < Component::kMaxInstructions; ++i) fine += "y = y + in;";
    CHECK(parse(wrap(fine + " return y;", "double y = 0;")).instructionCount() == 128);
    CHECK(reject(wrap(fine + " return y + in;", "double y = 0;")).message.find("too long") !=
          std::string::npos);

    std::string fields;
    for (int i = 0; i < 16; ++i) fields += "double f" + std::to_string(i) + " = 0;";
    CHECK(parse(wrap("return in;", fields)).fields.size() == 16);
    CHECK(reject(wrap("return in;", fields + "double f16 = 0;")).message ==
          "too many state fields");
    CHECK(parse(wrap("return a+b+c+d;", "", "double a, double b, double c, double d"))
              .inputs.size() == 4);
    CHECK(
        reject(wrap("return a;", "", "double a, double b, double c, double d, double e")).message ==
        "too many inputs");

    std::string deep = "in";
    for (int i = 0; i < 31; ++i) deep = "(" + deep + ")";
    CHECK(parse(wrap("return " + deep + ";")).instructionCount() == 0);
    std::string deeper = "in";
    for (int i = 0; i < 40; ++i) deeper = "(" + deeper + ")";
    CHECK(reject(wrap("return " + deeper + ";")).message == "expression nests too deeply");
    std::string signs(200, '-');
    CHECK(reject(wrap("return " + signs.replace(0, 0, "") + "in;")).message.find("increment") !=
          std::string::npos);
    std::string spaced;
    for (int i = 0; i < 40; ++i) spaced += "- ";
    CHECK(reject(wrap("return " + spaced + "in;")).message == "expression nests too deeply");
    std::string calls = "in";
    for (int i = 0; i < 40; ++i) calls = "abs(" + calls + ")";
    CHECK(reject(wrap("return " + calls + ";")).message == "expression nests too deeply");

    std::string big = wrap("return in;");
    big += std::string(Component::kMaxSource - big.size(), ' ');
    CHECK(parse(big).inputs.size() == 1);
    big += ' ';
    const auto f = reject(big);
    CHECK(f.message.find("4096-byte limit") != std::string::npos);
    CHECK(f.line == 1);
}

TEST_CASE("component: everything outside the subset is rejected with a place and a hint") {
    struct Case {
        std::string text;
        int line, column;
        const char* needle;
    };
    const std::string head =
        "struct C : Processor {\n  double y = 0;\n  double process(double in) {\n";
    const auto in = [&](std::string body) { return head + "    " + body + "\n  }\n};"; };
    const Case cases[] = {
        {in("if (in > 0) y = in; return y;"), 4, 5, "'if' is not supported"},
        {in("for (;;) {} return y;"), 4, 5, "'for' is not supported"},
        {in("while (1) {} return y;"), 4, 5, "'while' is not supported"},
        {in("return in > 0 ? in : 0;"), 4, 15, "'>' is not supported"},
        {in("return in % 2;"), 4, 15, "'%' is not supported"},
        {in("return y[0];"), 4, 13, "arrays are not supported"},
        {in("return *in;"), 4, 12, "expected a value"},
        {in("return &in;"), 4, 12, "'&' is not supported"},
        {in("return in.x;"), 4, 14, "member access"},
        {in("in = 1; return in;"), 4, 5, "input 'in' is read-only"},
        {in("double g = 1; return g;"), 4, 5, "locals must be const"},
        {in("const double g = 1; g = 2; return g;"), 4, 25, "local 'g' is const"},
        {in("z = 1; return in;"), 4, 5, "'z' is not a state field"},
        {in("return q;"), 4, 12, "unknown name 'q'"},
        {in("return foo(in);"), 4, 12, "unknown function 'foo'"},
        {in("return sin(in, in);"), 4, 20, "sin takes 1 argument"},
        {in("return pow(in);"), 4, 18, "pow takes 2 arguments, not 1"},
        {in("return exp;"), 4, 12, "'exp' is a function"},
        {in("return in; y = 1;"), 4, 16, "nothing may follow return"},
        {in("y = in;"), 5, 3, "process must end with return"},
        {in("y++; return y;"), 4, 6, "increment"},
        {in("return 1.0f;"), 4, 12, "suffix"},
        {in("return 0x10;"), 4, 12, "suffix"},
        {in("return 1e999;"), 4, 12, "too large"},
        {in("return 1e;"), 4, 12, "incomplete exponent"},
        {in("return \"a\";"), 4, 12, "text literals"},
        {in("return isFinite(in);"), 4, 12, "isFinite is not available"},
        {in("return in; /* open"), 4, 16, "never closed"},
        {in("return caf\xc3\xa9;"), 4, 15, "ASCII"},
        {in("return in;  // caf\xc3\xa9 is fine in a comment\n  #"), 5, 3, "preprocessor"},
        {in("y = sin(in)\n    return y;"), 5, 5, "expected ';'"},
        {"struct C : Processor { double rate = 0; double process(double in) { return in; } };", 1,
         31, "'rate' is reserved"},
        {"struct C : Processor { double y = 0; double process(double y) { return y; } };", 1, 60,
         "'y' is already declared"},
        {"struct C : Processor { double y; double process(double in) { return in; } };", 1, 32,
         "expected '='"},
        {"struct C : Processor { double y = in; double process(double in) { return in; } };", 1, 35,
         "number literal"},
        {"struct C : Processor { double process() { return 0; } };", 1, 39,
         "expected a double input"},
        {"struct C : Processor { float y = 0; double process(double in) { return in; } };", 1, 24,
         "'float' is not supported"},
        {"struct C : Processor { double f(double x) { return x; } };", 1, 31,
         "only process() may be declared"},
        {"struct C { double process(double in) { return in; } };", 1, 10, "expected ':'"},
        {"struct C : Base { double process(double in) { return in; } };", 1, 12,
         "expected 'Processor'"},
        {"class C : Processor {};", 1, 1, "expected 'struct'"},
        {"struct C : Processor { double process(double in) { return in; } }; return", 1, 68,
         "unexpected text after"},
        {"struct C : Processor { double process(double in) { return in; } }", 1, 66,
         "expected ';'"},
        {"struct C : Processor { double process(double* in) { return in; } };", 1, 45,
         "expected a input name"},
        {"#include <cmath>\nstruct C : Processor {};", 1, 1, "preprocessor"},
        {"", 1, 1, "expected 'struct'"},
    };
    for (const auto& k : cases) {
        INFO(k.text);
        const auto f = reject(k.text);
        CHECK(f.message.find(k.needle) != std::string::npos);
        CHECK(f.line == k.line);
        CHECK(f.column == k.column);
    }
    // CRLF and lone CR count as one line break each.
    CHECK(reject("struct C : Processor {\r\n\r\n  ?").line == 3);
    CHECK(reject("struct C : Processor {\r\r  ?").line == 3);
}

TEST_CASE("component: the Script Player body uses only generated names") {
    const auto c = parse(
        "struct Zqname : Processor { double zqstate = 0.25; double zqother = 0;"
        " double process(double zqin, double zqhz) {"
        " const double zqlocal = 1 - exp(-twoPi * clamp(zqhz, 1, 0.49 * rate) / rate);"
        " zqstate += zqlocal * (zqin - zqstate); return zqstate + zqother; } };");
    Component::Names names;
    names.inputs = {"n4", "(200.0 + 2000.0 * velocity)"};
    names.state = {"s.c1_0", "s.c1_1"};
    names.prefix = "c1_";
    names.output = "n7";
    const auto body = c.writeBody(names, "            ");
    REQUIRE(body.ok());
    auto n = names;
    const std::string& text = body.value();
    CHECK(text.find("zq") == std::string::npos);
    CHECK(text.find("Zq") == std::string::npos);
    CHECK(text.find("const double c1_in0 = (n4);") != std::string::npos);
    n = names;
    n.inputs[0] = "io[c][i]";
    CHECK(c.writeBody(n).ok());
    CHECK(text.find("const double c1_in1 = ((200.0 + 2000.0 * velocity));") != std::string::npos);
    CHECK(text.find("const double c1_rate = (rate);") != std::string::npos);
    CHECK(text.find("const double n7 = c1_ok ? ") != std::string::npos);
    CHECK(text.find("s.c1_0 = c1_ok ? ") != std::string::npos);
    CHECK(text.find(" : (0.25);") != std::string::npos);
    CHECK(text.find("s.c1_0 = abs(s.c1_0) < 1e-30 ? 0.0 : s.c1_0;") != std::string::npos);
    CHECK(text.find("6.283185307179586") != std::string::npos);
    std::size_t lines = 0;
    for (std::size_t at = 0; (at = text.find('\n', at)) != std::string::npos; ++at) {
        ++lines;
        CHECK(text.compare(at - 1, 1, ";") == 0);
    }
    CHECK(lines >= c.instructionCount() / 2);
    for (std::size_t at = 0; at < text.size(); at = text.find('\n', at) + 1)
        CHECK(text.compare(at, 12, "            ") == 0);

    const auto refuse = [&](const Component::Names& wrong) {
        const auto r = c.writeBody(wrong);
        REQUIRE_FALSE(r.ok());
        CHECK(r.error().code == "music.component");
    };
    n = names;
    n.inputs.pop_back();
    refuse(n);
    n = names;
    n.state = {"s.c1_0"};
    refuse(n);
    for (const char* bad : {"x; os.exit()", "a\nb", "\"s\"", "f(", "a)", "a // b", "a[0)", "(a]",
                            "a/*b*/", "a{}", "a?b:c", ""}) {
        n = names;
        n.inputs[0] = bad;
        refuse(n);
        n = names;
        n.rate = bad;
        refuse(n);
    }
    for (const char* bad : {"s[0]", "s.", ".s", "1s", "s-1", "s .a"}) {
        n = names;
        n.state[0] = bad;
        refuse(n);
    }
    n = names;
    n.prefix = "c 1";
    refuse(n);
    n = names;
    n.output = "n7;";
    refuse(n);
    CHECK_FALSE(c.writeBody(names, "  x").ok());
}

TEST_CASE("component: the written body matches the one-pole formula") {
    const auto c = parse(kOnePole);
    Component::Names names{{"x", "f"}, {"s.y"}, "rate", "k_", "out"};
    const auto body = c.writeBody(names);
    REQUIRE(body.ok());
    // Operations appear in instruction order; constants inline.
    const std::string& text = body.value();
    const auto pos = [&](const char* s) {
        const auto at = text.find(s);
        INFO(s);
        CHECK(at != std::string::npos);
        return at;
    };
    const auto clampAt = pos("clamp(k_in1, 1.0, k_");
    const auto mulAt = pos("0.49 * k_rate");
    const auto negAt = pos("-(6.283185307179586)");
    const auto expAt = pos("exp(k_");
    CHECK(mulAt < clampAt);
    CHECK(negAt < expAt);
    pos("const bool k_ok = isFinite(");
    pos("const double out = k_ok ? ");
    pos("s.y = k_ok ? k_");
    pos(" : (0.0);");
}

TEST_CASE("component: canonical text embeds as a quoted Lua string") {
    const auto c = parse(kOnePole);
    const auto lua = c.luaLiteral();
    CHECK(lua.front() == '"');
    CHECK(lua.back() == '"');
    CHECK(lua.find('\n') == std::string::npos);
    std::string back;
    for (std::size_t i = 1; i + 1 < lua.size(); ++i) {
        if (lua[i] == '\\') {
            ++i;
            back += lua[i] == 'n' ? '\n' : lua[i];
        } else {
            CHECK(lua[i] != '"');
            back += lua[i];
        }
    }
    CHECK(back == c.canonical);
}

TEST_CASE("component: randomized malformed text never escapes the parser") {
    std::uint64_t seed = 0x5eed1234abcdULL;
    const auto next = [&]() {
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        return seed;
    };
    const std::string alphabet =
        "abcdefghijklmnopqrstuvwxyzABCXYZ_0123456789 \t\r\n{}()[];:,.=+-*/%<>?!&|#\"'\\~^@$`\x01"
        "\x7f\xc3\xa9";
    const std::string words[] = {"struct", "Processor", "double", "const", "process", "return",
                                 "rate",   "pi",        "twoPi",  "clamp", "exp",     "y",
                                 "in",     "if",        "for",    "1e9",   "0.5",     "/*",
                                 "*/",     "//",        "+=",     "("};
    int accepted = 0;
    for (int round = 0; round < 6000; ++round) {
        std::string text = kOnePole;
        const int edits = 1 + static_cast<int>(next() % 6);
        for (int e = 0; e < edits && !text.empty(); ++e) {
            const auto at = static_cast<std::size_t>(next() % (text.size() + 1));
            switch (next() % 5) {
                case 0:
                    text.erase(std::min(at, text.size() - 1), 1 + next() % 8);
                    break;
                case 1:
                    text.insert(at, 1, alphabet[next() % alphabet.size()]);
                    break;
                case 2:
                    if (at < text.size()) text[at] = alphabet[next() % alphabet.size()];
                    break;
                case 3:
                    text.insert(at, words[next() % std::size(words)]);
                    break;
                default:
                    text.resize(at);
                    break;
            }
        }
        if (round % 7 == 0) {  // token soup
            text.clear();
            const int n = static_cast<int>(next() % 60);
            for (int i = 0; i < n; ++i) text += words[next() % std::size(words)] + " ";
        }
        INFO(text);
        const auto r = parseComponent(text);
        if (!r) {
            const auto& e = r.error();
            REQUIRE(e.code == "music.component");
            REQUIRE(e.loc.has_value());
            int lines = 1;
            for (std::size_t i = 0; i < text.size(); ++i)
                if (text[i] == '\n' ||
                    (text[i] == '\r' && (i + 1 >= text.size() || text[i + 1] != '\n')))
                    ++lines;
            CHECK(e.loc->line >= 1);
            CHECK(e.loc->line <= lines);
            CHECK(e.loc->column >= 1);
            CHECK(!e.message.empty());
            CHECK(!e.hint.empty());
            continue;
        }
        ++accepted;
        const auto& c = r.value();
        const auto again = parseComponent(c.canonical);
        REQUIRE(again.ok());
        CHECK(again.value() == c);
        CHECK(again.value().code == c.code);
        CHECK(c.instructionCount() <= static_cast<std::size_t>(Component::kMaxInstructions));
        std::array<double, Component::kMaxState> state{};
        std::array<double, Component::kMaxInputs> in{0.25, 900, -1, 3};
        c.reset(state);
        for (int i = 0; i < 4; ++i) {
            const double out = c.step(std::span(state).first(c.fields.size()),
                                      std::span<const double>(in).first(c.inputs.size()), 44100);
            CHECK(std::isfinite(out));
        }
        Component::Names names;
        for (std::size_t i = 0; i < c.inputs.size(); ++i)
            names.inputs.push_back("i" + std::to_string(i));
        for (std::size_t i = 0; i < c.fields.size(); ++i)
            names.state.push_back("s.f" + std::to_string(i));
        names.prefix = "t_";
        names.output = "o";
        CHECK(c.writeBody(names).ok());
    }
    CHECK(accepted > 0);
}

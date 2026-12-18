// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/script_scalar.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <ostream>
#include <string>
#include <string_view>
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

// Every state lvalue is read before any is stored: once the first store
// line appears, only stores follow and none reads a state lvalue. Names
// must not be substrings of one another.
void checkStoresLast(const std::string& body, const std::vector<std::string>& state) {
    bool storing = false;
    std::size_t stores = 0;
    for (std::size_t at = 0; at < body.size();) {
        const auto end = body.find('\n', at);
        std::string line = body.substr(at, end - at);
        at = end + 1;
        line.erase(0, line.find_first_not_of(" \t"));
        INFO(line);
        bool store = false;
        for (const auto& s : state)
            if (line.rfind(s + " = ", 0) == 0) {
                store = true;
                const auto rhs = line.substr(s.size() + 3);
                for (const auto& other : state) CHECK(rhs.find(other) == std::string::npos);
            }
        if (store) {
            storing = true;
            ++stores;
        } else {
            CHECK_FALSE(storing);
        }
    }
    CHECK(stores == state.size());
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

namespace {
// Fake delay memory: one history per lane, read with linear interpolation
// `samples` back from the newest pushed value, before the push. Records
// every call so tests can check lanes, order and values.
struct FakeLanes {
    struct Call {
        bool push;
        std::size_t lane;
        double value;  // samples for a read, the value for a push
    };
    std::vector<std::vector<double>> history = std::vector<std::vector<double>>(64);
    std::vector<Call> calls;

    static double readAt(const std::vector<double>& h, double samples) {
        const auto at = [&](std::size_t back) {
            return back < h.size() ? h[h.size() - 1 - back] : 0.0;
        };
        const double whole = std::floor(samples);
        const double frac = samples - whole;
        const auto i = static_cast<std::size_t>(whole);
        return at(i) + frac * (at(i + 1) - at(i));
    }
    static double read(void* context, std::size_t lane, double samples) noexcept {
        auto& self = *static_cast<FakeLanes*>(context);
        self.calls.push_back({false, lane, samples});
        return readAt(self.history[lane], samples);
    }
    static void push(void* context, std::size_t lane, double value) noexcept {
        auto& self = *static_cast<FakeLanes*>(context);
        self.calls.push_back({true, lane, value});
        self.history[lane].push_back(value);
    }
    Component::DelayLanes lanes(std::size_t base = 0) {
        return {this, &FakeLanes::read, &FakeLanes::push, base};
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

// The component takes abs, min, max, clamp, lerp, sign, mtof and ftom from
// <supple/script_scalar.h>, the header Script Player's runtime uses too.
// Hold every edge (signed zeros, infinities, NaN, crossed bounds) to the bit,
// after step()'s own rule that a non-finite result reads as 0.
TEST_CASE("component: shared scalar functions match Script Player's header to the bit") {
    namespace scalar = supple::scalar;
    constexpr double inf = std::numeric_limits<double>::infinity();
    constexpr double nan = std::numeric_limits<double>::quiet_NaN();
    const double values[] = {-inf, -2.5, -0.0, 0.0, 0.5, 3.0, 69.0, 440.0, inf, nan};
    const auto exp2 = [](double v) { return std::exp2(v); };
    const auto log2 = [](double v) { return std::log2(v); };
    const auto shown = [](double v) { return v - v == 0.0 ? v : 0.0; };
    struct Fn {
        const char* call;
        std::function<double(double, double, double)> want;
    };
    const Fn fns[] = {
        {"abs(a)", [](double a, double, double) { return scalar::abs(a); }},
        {"min(a, b)", [](double a, double b, double) { return scalar::min(a, b); }},
        {"max(a, b)", [](double a, double b, double) { return scalar::max(a, b); }},
        {"clamp(a, b, c)", [](double a, double b, double c) { return scalar::clamp(a, b, c); }},
        {"lerp(a, b, c)", [](double a, double b, double c) { return scalar::lerp(a, b, c); }},
        {"sign(a)", [](double a, double, double) { return scalar::sign(a); }},
        {"mtof(a)", [&](double a, double, double) { return scalar::mtof(a, exp2); }},
        {"ftom(a)", [&](double a, double, double) { return scalar::ftom(a, log2); }}};
    std::array<double, 0> none{};
    for (const auto& f : fns) {
        const auto comp =
            parse(wrap(std::string("return ") + f.call + ";", "", "double a, double b, double c"));
        for (double a : values)
            for (double b : values)
                for (double c : values) {
                    INFO(f.call << " a=" << a << " b=" << b << " c=" << c);
                    const double got = comp.step(none, std::array<double, 3>{a, b, c}, 48000);
                    CHECK(std::bit_cast<std::uint64_t>(got) ==
                          std::bit_cast<std::uint64_t>(shown(f.want(a, b, c))));
                }
    }
    // The pinned edges themselves, so a change to the header is a choice.
    CHECK(scalar::min(nan, 1.0) != scalar::min(nan, 1.0));  // a when either is NaN
    CHECK(scalar::min(1.0, nan) == 1.0);
    CHECK(std::signbit(scalar::min(-0.0, 0.0)));  // a when equal
    CHECK(scalar::clamp(0.0, 3.0, 1.0) == 3.0);   // crossed bounds: below lo gives lo,
    CHECK(scalar::clamp(5.0, 3.0, 1.0) == 1.0);   // above hi gives hi
    CHECK(scalar::clamp(nan, 0.0, 1.0) != scalar::clamp(nan, 0.0, 1.0));  // NaN passes
    CHECK(scalar::sign(nan) == 0.0);
    CHECK(!std::signbit(scalar::sign(-0.0)));
    CHECK(std::signbit(scalar::abs(-0.0)));
    CHECK(scalar::lerp(1.0, 3.0, 0.5) == 2.0);
    CHECK(scalar::mtof(69.0, exp2) == 440.0);
    CHECK(scalar::ftom(440.0, log2) == 69.0);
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
    CHECK(text.find("const double c1_s0 = c1_ok ? ") != std::string::npos);
    CHECK(text.find(" : (0.25);") != std::string::npos);
    CHECK(text.find("s.c1_0 = abs(c1_s0) < 1e-30 ? 0.0 : c1_s0;") != std::string::npos);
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
    Component::Names names{.inputs = {"x", "f"}, .state = {"s.y"}, .prefix = "k_", .output = "out"};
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
    pos("const double k_s0 = k_ok ? k_");
    pos(" : (0.0);");
    pos("s.y = abs(k_s0) < 1e-30 ? 0.0 : k_s0;");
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
    const std::string words[] = {
        "struct", "Processor", "double", "const", "process", "return", "rate", "pi",     "twoPi",
        "clamp",  "exp",       "y",      "in",    "if",      "for",    "1e9",  "0.5",    "/*",
        "*/",     "//",        "+=",     "(",     "delay(",  ", 0.1)", ",",    ", 0.5)", "delay"};
    int accepted = 0, withDelay = 0;
    for (int round = 0; round < 6000; ++round) {
        std::string text = round % 2 ? kOnePole
                                     : "struct Comb : Processor { double y = 0; double "
                                       "process(double in, double t) { y = in + 0.5 * delay(y, "
                                       "t, 0.1); return delay(y, 0.001, 0.25, -t); } };";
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
        if (!c.delays.empty()) ++withDelay;
        const auto again = parseComponent(c.canonical);
        REQUIRE(again.ok());
        CHECK(again.value() == c);
        CHECK(again.value().code == c.code);
        CHECK(c.instructionCount() <= static_cast<std::size_t>(Component::kMaxInstructions));
        std::array<double, Component::kMaxState> state{};
        std::array<double, Component::kMaxInputs> in{0.25, 900, -1, 3};
        c.reset(state);
        FakeLanes fake;
        const auto lanes = fake.lanes(round % 3);
        for (int i = 0; i < 4; ++i) {
            const double out =
                c.step(std::span(state).first(c.fields.size()),
                       std::span<const double>(in).first(c.inputs.size()), 44100, &lanes);
            CHECK(std::isfinite(out));
        }
        Component::Names names;
        for (std::size_t i = 0; i < c.inputs.size(); ++i)
            names.inputs.push_back("i" + std::to_string(i));
        for (std::size_t i = 0; i < c.fields.size(); ++i)
            names.state.push_back("s.f" + std::to_string(i) + "z");
        names.prefix = "t_";
        names.output = "o";
        names.delays = "dl";
        const auto body = c.writeBody(names);
        REQUIRE(body.ok());
        checkStoresLast(body.value(), names.state);
    }
    CHECK(accepted > 0);
    CHECK(withDelay > 0);
}

TEST_CASE("component: the written body stores state only after reading every new value") {
    // Each field's new value may be another field's value from before the
    // sample; a body that stored fields one by one would read the new one.
    const auto swap = parse(wrap("const double t = a; a = b; b = t; return a * 10 + in;",
                                 "double a = 1; double b = 2;"));
    Component::Names names{
        .inputs = {"x"}, .state = {"s.a", "s.b"}, .prefix = "k_", .output = "out"};
    auto body = swap.writeBody(names);
    REQUIRE(body.ok());
    const std::string& text = body.value();
    INFO(text);
    CHECK(text.find("const double k_s0 = k_ok ? s.b : (1.0);") != std::string::npos);
    CHECK(text.find("const double k_s1 = k_ok ? s.a : (2.0);") != std::string::npos);
    CHECK(text.find("const double k_s1") < text.find("s.a = abs(k_s0)"));
    CHECK(text.find("s.a = abs(k_s0)") < text.find("s.b = abs(k_s1)"));
    checkStoresLast(text, names.state);

    // Rotations, a delay line and a biquad-style history, each checked.
    const std::pair<const char*, const char*> cases[] = {
        {"const double t = a; a = b; b = c; c = t; return a + in;",
         "double a = 1; double b = 2; double c = 3;"},
        {"const double t = c; c = b; b = a; a = t; return a + in;",
         "double a = 1; double b = 2; double c = 3;"},
        {"const double o = d3; d3 = d2; d2 = d1; d1 = d0; d0 = in; return o;",
         "double d0 = 0; double d1 = 0; double d2 = 0; double d3 = 0;"},
        {"const double o = in - 0.5 * y1 + 0.25 * y2; y2 = y1; y1 = o; return o;",
         "double y1 = 0; double y2 = 0;"},
    };
    for (const auto& [code, fields] : cases) {
        const auto c = parse(wrap(code, fields));
        Component::Names n;
        n.inputs = {"x"};
        for (std::size_t i = 0; i < c.fields.size(); ++i)
            n.state.push_back("v.q" + std::to_string(i) + "z");
        n.prefix = "k_";
        n.output = "out";
        const auto b = c.writeBody(n);
        REQUIRE(b.ok());
        checkStoresLast(b.value(), n.state);
    }
}

TEST_CASE("component: canonical text never outgrows the source limit") {
    // Compact text whose canonical form is longer: a long field name
    // assigned to itself repeatedly, and constants that gain ".0".
    const std::string name(63, 'n');
    const auto selfAssign = [&](int count) {
        std::string body;
        for (int i = 0; i < count; ++i) body += name + "=" + name + ";";
        return "struct C:Processor{double " + name + "=0;double process(double in){" + body +
               "return in;}};";
    };
    const auto addOne = [](int count) {
        std::string body;
        for (int i = 0; i < count; ++i) body += "y=1;";
        return "struct C:Processor{double y=0;double process(double in){" + body + "return in;}};";
    };
    for (const auto& make :
         {std::function<std::string(int)>(selfAssign), std::function<std::string(int)>(addOne)}) {
        int accepted = 0, refused = 0;
        for (int count = 1;; ++count) {
            const auto text = make(count);
            if (text.size() > Component::kMaxSource) break;
            const auto r = parseComponent(text);
            INFO(count);
            if (r) {
                CHECK(refused == 0);  // once too long, longer stays too long
                ++accepted;
                const auto& c = r.value();
                REQUIRE(c.canonical.size() <= Component::kMaxSource);
                const auto again = parse(c.canonical);
                CHECK(again == c);
                CHECK(again.code == c.code);
                continue;
            }
            ++refused;
            const auto& e = r.error();
            CHECK(e.code == "music.component");
            CHECK(e.message.find("4096-byte limit") != std::string::npos);
            CHECK(e.message.find("checked text") != std::string::npos);
            CHECK_FALSE(e.hint.empty());
            REQUIRE(e.loc.has_value());
            CHECK(e.loc->line == 1);
            CHECK(e.loc->column > 1);
        }
        CHECK(accepted > 0);
        CHECK(refused > 0);
    }
    // Canonical text may end exactly at the limit; one byte more is refused
    // even when the musician's compact spelling is far shorter.
    const auto exact = [](std::size_t extra) {
        const std::string head = "struct C : Processor {\n    double process(double in) {\n";
        const std::string tail = "        return in;\n    }\n};\n";
        const std::string open = "        const double ", close = " = in;\n";
        std::string text = head, compact = "struct C:Processor{double process(double in){";
        std::size_t room = Component::kMaxSource + extra - head.size() - tail.size();
        const std::size_t fixed = open.size() + close.size();
        for (int i = 0; room > 0; ++i) {
            std::size_t len = std::min<std::size_t>(Component::kMaxName, room - fixed);
            if (room - (fixed + len) > 0 && room - (fixed + len) < fixed + 8)
                len = (room - 2 * fixed) / 2;
            std::string local = "q" + std::to_string(i);
            local += std::string(len - local.size(), 'x');
            text += open + local + close;
            compact += "const double " + local + "=in;";
            room -= fixed + len;
        }
        return std::pair{text + tail, compact + "return in;}};"};
    };
    const auto [full, compact] = exact(0);
    REQUIRE(full.size() == Component::kMaxSource);
    CHECK(parse(full).canonical == full);
    CHECK(parse(compact).canonical == full);
    const auto [over, overCompact] = exact(1);
    REQUIRE(over.size() == Component::kMaxSource + 1);
    REQUIRE(overCompact.size() < Component::kMaxSource);
    CHECK(reject(overCompact).message.find("checked text grows past") != std::string::npos);
}

TEST_CASE("component: canonical text reads back within the nesting limit") {
    // - - x is written -(-x), one level deeper per pair.
    for (int signs = 1; signs < Component::kMaxDepth; ++signs) {
        std::string text = "return ";
        for (int i = 0; i < signs; ++i) text += "- ";
        const auto r = parseComponent(wrap(text + "in;"));
        INFO(signs);
        if (signs <= 16) {
            REQUIRE(r.ok());
            const auto again = parse(r.value().canonical);
            CHECK(again == r.value());
            CHECK(again.code == r.value().code);
        } else {
            REQUIRE_FALSE(r.ok());
            CHECK(r.error().message == "expression nests too deeply once written out");
            CHECK(r.error().loc->column == 60);  // the start of the returned expression
        }
    }
    // Random grouping near the limit: whatever is accepted reads back the same.
    std::uint64_t seed = 0x1234deadbeefULL;
    const auto next = [&]() {
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        return seed;
    };
    int accepted = 0, refused = 0;
    for (int round = 0; round < 4000; ++round) {
        std::string e = "in";
        const int levels = 8 + static_cast<int>(next() % 30);
        for (int i = 0; i < levels; ++i) switch (next() % 8) {
                case 0:
                    e = "- " + e;
                    break;
                case 1:
                    e = "-(" + e + ")";
                    break;
                case 2:
                    e = "+ " + e;
                    break;
                case 3:
                    e = "abs(" + e + ")";
                    break;
                case 4:
                    e = "(" + e + ") * in";
                    break;
                case 5:
                    e = "in - (" + e + ")";
                    break;
                case 6:
                    e = "min(in, - " + e + ")";
                    break;
                default:
                    e = "(" + e + ")";
                    break;
            }
        const auto text = wrap("return " + e + ";");
        INFO(text);
        const auto r = parseComponent(text);
        if (!r) {
            ++refused;
            INFO(r.error().message);
            CHECK(r.error().message.find("nests too deeply") != std::string::npos);
            continue;
        }
        ++accepted;
        const auto again = parseComponent(r.value().canonical);
        REQUIRE(again.ok());
        CHECK(again.value() == r.value());
        CHECK(again.value().code == r.value().code);
    }
    CHECK(accepted > 0);
    CHECK(refused > 0);
}

TEST_CASE("component: delay parses to one lane per call with canonical text") {
    const auto c = parse(
        "struct Echo : Processor { double y = 0; double process(double in, double t) {"
        " const double a = delay(in + 0.5 * y, t, 0.25); const double b = delay(in, 1e-3, .1);"
        " y = a; return a + b; } };");
    REQUIRE(c.delays.size() == 2);
    CHECK(c.delays[0] == 0.25);
    CHECK(c.delays[1] == 0.1);
    CHECK(c.canonical.find("delay(in + 0.5 * y, t, 0.25)") != std::string::npos);
    CHECK(c.canonical.find("delay(in, 0.001, 0.1)") != std::string::npos);
    const auto again = parse(c.canonical);
    CHECK(again == c);
    CHECK(again.code == c.code);
    CHECK(again.delays == c.delays);
    int lanes = 0;
    for (const auto& in : c.code)
        if (in.fn == Component::Fn::Delay) CHECK(in.c == lanes++);
    CHECK(lanes == 2);
    // Two calls with identical arguments are still two lanes.
    const auto twice = parse(wrap("return delay(in, 0.01, 0.1) + delay(in, 0.01, 0.1);"));
    CHECK(twice.delays.size() == 2);
    // No delay, no lanes.
    CHECK(parse(kOnePole).delays.empty());
}

TEST_CASE("component: delay's arguments and limits are checked") {
    struct Case {
        std::string text;
        const char* needle;
    };
    std::string nine;
    for (int i = 0; i < 9; ++i) nine += "delay(in, 0.01, 0.1) + ";
    const Case cases[] = {
        {wrap("return delay(in, 0.1, 0);"), "above 0 and at most 2"},
        {wrap("return delay(in, 0.1, 0.0);"), "above 0 and at most 2"},
        {wrap("return delay(in, 0.1, 2.0000001);"), "above 0 and at most 2"},
        {wrap("return delay(in, 0.1, 2.5);"), "above 0 and at most 2"},
        {wrap("return delay(in, 0.1, 1e300);"), "above 0 and at most 2"},
        {wrap("return delay(in, 0.1, -0.1);"), "number literal"},
        {wrap("return delay(in, 0.1, in);"), "number literal"},
        {wrap("return delay(in, 0.1, 0.1 + 0.1);"), "expected ')'"},
        {wrap("return delay(in, 0.1, (0.1));"), "number literal"},
        {wrap("return delay(in, 0.1);"), "takes 3 or 4 arguments, not 2"},
        {wrap("return delay(in);"), "takes 3 or 4 arguments, not 1"},
        {wrap("return delay();"), "takes 3 or 4 arguments, not 0"},
        {wrap("return delay(in, 0.1, 0.1, 1, 2);"), "takes 3 or 4 arguments, not 5"},
        {wrap("return delay(in, 0.1, 0.1, );"), "expected a value"},
        {wrap("return delay;"), "unknown name 'delay'"},
        {wrap("return " + nine + "in;"), "too many delays"},
    };
    for (const auto& k : cases) {
        const auto f = reject(k.text);
        INFO(f.message);
        CHECK(f.message.find(k.needle) != std::string::npos);
    }
    std::string eight;
    for (int i = 0; i < 8; ++i) eight += "delay(in, 0.01, 0.25) + ";
    CHECK(parse(wrap("return " + eight + "in;")).delays.size() == 8);
    CHECK(parse(wrap("return delay(in, 0.1, 2.5e-1);")).delays[0] == 0.25);
    // Up to 2 s per line, all eight at once in one component.
    std::string longest;
    for (int i = 0; i < 8; ++i) longest += "delay(in, 1.5, 2.0) + ";
    const auto c = parse(wrap("return " + longest + "in;"));
    CHECK(c.delays == std::vector<double>(8, 2.0));
    CHECK(c.canonical.find("delay(in, 1.5, 2.0)") != std::string::npos);
    CHECK(parse(c.canonical) == c);
}

TEST_CASE("component: delay counts against the instruction budget") {
    // 8 delays plus 120 sums of fresh inputs fill the budget exactly.
    std::string body = "const double z = in";
    for (int i = 0; i < 8; ++i) body += " + delay(in, 0.01, 0.1)";
    body += "; return z";
    // Each delay is 1 instruction, its 2 constants are shared, and each + is 1.
    const auto base = parse(wrap(body + ";"));
    const int used = static_cast<int>(base.instructionCount());
    std::string fill;
    for (int i = used; i < Component::kMaxInstructions; ++i) fill += " + in";
    CHECK(parse(wrap(body + fill + ";")).instructionCount() ==
          static_cast<std::size_t>(Component::kMaxInstructions));
    CHECK(reject(wrap(body + fill + " + in;")).message.find("too long") != std::string::npos);
}

TEST_CASE("component: delay reads before it pushes, one lane per call from the base") {
    const auto c = parse(wrap("return delay(in, 2 / rate, 0.1) - delay(in * 2, 0, 0.1);"));
    FakeLanes fake;
    const auto lanes = fake.lanes(5);
    std::vector<double> outs;
    for (double x : {1.0, 2.0, 3.0, 4.0}) {
        const double in[] = {x};
        outs.push_back(c.step({}, in, 1000.0, &lanes));
    }
    // Lane 5 is 2 samples back; lane 6 is 0 samples back: the newest
    // pushed value, from the sample before.
    CHECK(outs == std::vector<double>{0.0 - 0.0, 0.0 - 2.0, 0.0 - 4.0, 1.0 - 6.0});
    REQUIRE(fake.calls.size() == 16);
    for (std::size_t s = 0; s < 4; ++s) {
        const auto* k = &fake.calls[s * 4];
        CHECK((!k[0].push && k[0].lane == 5 && k[0].value == 2.0));
        CHECK((k[1].push && k[1].lane == 5));
        CHECK((!k[2].push && k[2].lane == 6 && k[2].value == 0.0));
        CHECK((k[3].push && k[3].lane == 6));
    }
}

TEST_CASE("component: delay feedback through a state field matches a hand-written comb") {
    // y[n] = in[n] + 0.5 * y[n - 1 - D], D fractional, through a field.
    const auto c = parse(
        "struct Comb : Processor { double y = 0; double process(double in, double ms) {"
        " y = in + 0.5 * delay(y, ms / 1000, 0.25); return y; } };");
    const double rate = 48000;
    const double ms = 0.2604;  // 12.4992 samples: fractional
    FakeLanes fake;
    const auto lanes = fake.lanes();
    double state[] = {0.0};
    std::vector<double> ref;
    double y = 0;
    const double samples = ms / 1000 * rate;
    REQUIRE(samples != std::floor(samples));
    for (int n = 0; n < 400; ++n) {
        const double x = n == 0 ? 1.0 : 0.0;
        // Reference: the field's old value is pushed after reading.
        const double back = FakeLanes::readAt(ref, std::max(std::min(samples, 0.25 * rate), 0.0));
        ref.push_back(y);
        y = x + 0.5 * back;
        if (std::abs(y) < 1e-30) y = 0;
        const double in[] = {x, ms};
        const double out = c.step(state, in, rate, &lanes);
        REQUIRE(out == y);
        REQUIRE(state[0] == y);
    }
    CHECK(fake.calls[0].value == ms / 1000 * rate);
    CHECK(fake.history[0] == ref);
    // The first echo, split over two samples by the fraction, arrives near 15.
    double peak = 0;
    for (int n = 10; n < 20; ++n) peak = std::max(peak, std::abs(fake.history[0][n]));
    CHECK(peak > 0.2);
    CHECK(peak < 0.5);
}

TEST_CASE("component: delay lengths are bounded and non-finite values never reach memory") {
    const auto c = parse(wrap("return delay(in, t, 0.01);", "", "double in, double t"));
    FakeLanes fake;
    const auto lanes = fake.lanes();
    const double inf = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const auto run = [&](double x, double t, double rate = 1000.0) {
        const double in[] = {x, t};
        fake.calls.clear();
        const double out = c.step({}, in, rate, &lanes);
        REQUIRE(fake.calls.size() == 2);
        return std::pair{out, std::pair{fake.calls[0].value, fake.calls[1].value}};
    };
    CHECK(run(1, 0.005).second == std::pair{5.0, 1.0});
    CHECK(run(1, 0.5).second.first == 10.0);  // longer than maxSeconds: maxSeconds
    CHECK(run(1, -1).second.first == 0.0);    // negative: 0
    CHECK(run(1, nan).second.first == 0.0);   // not finite: 0
    CHECK(run(1, inf).second.first == 10.0);
    CHECK(run(1, 0.005, nan).second.first == 0.0);
    CHECK(run(1, 0.005, inf).second.first == 0.0);
    CHECK(run(1, 0.005, -1000).second.first == 0.0);
    CHECK(run(inf, 0.005).second.second == 0.0);
    CHECK(run(-inf, 0.005).second.second == 0.0);
    CHECK(run(nan, 0.005).second.second == 0.0);
    for (const auto& h : fake.history)
        for (double v : h) CHECK(std::isfinite(v));
    // A non-finite output still resets state and outputs 0; memory stays finite.
    const auto blow = parse(wrap("y = delay(in, 0, 0.1) + in; return y;", "double y = 3;"));
    FakeLanes other;
    const auto more = other.lanes();
    double state[] = {7.0};
    const double in[] = {inf};
    CHECK(blow.step(state, in, 1000.0, &more) == 0.0);
    CHECK(state[0] == 3.0);
    CHECK(other.history[0] == std::vector<double>{0.0});
}

TEST_CASE("component: a component with delays fails closed without delay memory") {
    const auto c = parse(wrap("y = in + delay(y, 0.001, 0.1); return y + 1;", "double y = 2;"));
    double state[] = {9.0};
    const double in[] = {1.0};
    CHECK(c.step(state, in, 48000.0) == 0.0);
    CHECK(state[0] == 2.0);
    FakeLanes fake;
    for (auto broken : {Component::DelayLanes{&fake, nullptr, &FakeLanes::push, 0},
                        Component::DelayLanes{&fake, &FakeLanes::read, nullptr, 0}}) {
        state[0] = 9.0;
        CHECK(c.step(state, in, 48000.0, &broken) == 0.0);
        CHECK(state[0] == 2.0);
    }
    CHECK(fake.calls.empty());
    // Without delays, lanes are never touched.
    const auto plain = parse(kOnePole);
    const auto lanes = fake.lanes();
    double y[] = {0.0};
    const double xs[] = {1.0, 500.0};
    double z[] = {0.0};
    CHECK(plain.step(y, xs, 48000.0, &lanes) == plain.step(z, xs, 48000.0));
    CHECK(fake.calls.empty());
}

TEST_CASE("component: the written body calls delay memory with numbered lanes") {
    const auto c = parse(
        "struct Zqecho : Processor { double zqy = 0; double process(double zqin, double zqt) {"
        " const double zqa = delay(zqin + 0.5 * zqy, zqt, 0.25); zqy = zqa;"
        " return zqa + delay(zqin, 0.001, 0.125); } };");
    Component::Names names{.inputs = {"x", "t"}, .state = {"s.y"}, .prefix = "k_", .output = "out"};
    CHECK_FALSE(c.writeBody(names).ok());  // no delay memory named: refused
    names.delays = "delays";
    names.delayBase = 3;
    const auto body = c.writeBody(names);
    REQUIRE(body.ok());
    const std::string& text = body.value();
    INFO(text);
    CHECK(text.find("zq") == std::string::npos);
    CHECK(text.find("Zq") == std::string::npos);
    const auto pos = [&](const std::string& s) {
        const auto at = text.find(s);
        INFO(s);
        CHECK(at != std::string::npos);
        return at;
    };
    const auto d0 = pos("const double k_d0 = max(min(k_in1 * k_rate, 0.25 * k_rate), 0.0);");
    const auto r0 = pos("= delays.read(v, 3, isFinite(k_d0) ? k_d0 : 0.0);");
    const auto p0 = pos("delays.push(v, 3, isFinite(k_");
    const auto d1 = pos("const double k_d1 = max(min(0.001 * k_rate, 0.125 * k_rate), 0.0);");
    const auto r1 = pos("= delays.read(v, 4, isFinite(k_d1) ? k_d1 : 0.0);");
    const auto p1 = pos("delays.push(v, 4, isFinite(k_in0) ? k_in0 : 0.0);");
    CHECK(d0 < r0);
    CHECK(r0 < p0);
    CHECK(p0 < d1);
    CHECK(d1 < r1);
    CHECK(r1 < p1);
    CHECK(p1 < pos("const bool k_ok"));
    checkStoresLast(text, names.state);

    auto n = names;
    n.delays = "pool.lines";
    n.voice = "voice.slot";
    n.delayBase = 0;
    const auto dotted = c.writeBody(n);
    REQUIRE(dotted.ok());
    CHECK(dotted.value().find("pool.lines.read(voice.slot, 0, ") != std::string::npos);
    CHECK(dotted.value().find("pool.lines.push(voice.slot, 1, ") != std::string::npos);
    for (const char* bad : {"d;x", "d(", "1d", "d.", "a b", "d[0]"}) {
        n = names;
        n.delays = bad;
        CHECK_FALSE(c.writeBody(n).ok());
        n = names;
        n.voice = bad;
        CHECK_FALSE(c.writeBody(n).ok());
    }
    n = names;
    n.delayBase = std::size_t{1} << 31;
    CHECK_FALSE(c.writeBody(n).ok());
}

TEST_CASE("component: delay names leave a body without delays unchanged") {
    const auto c = parse(kOnePole);
    Component::Names names{.inputs = {"x", "f"}, .state = {"s.y"}, .prefix = "k_", .output = "out"};
    const auto plain = c.writeBody(names);
    REQUIRE(plain.ok());
    names.delays = "not valid;";
    names.voice = "(";
    names.delayBase = 99;
    const auto with = c.writeBody(names);
    REQUIRE(with.ok());
    CHECK(with.value() == plain.value());
    CHECK(plain.value().find("delay") == std::string::npos);
}

TEST_CASE("component: delay is an ordinary name unless it is called") {
    // Names that were valid before delay() existed stay valid, and a call
    // still means the function even when a name `delay` is in scope.
    const char* texts[] = {
        "struct delay : Processor { double process(double in) { return in; } };",
        "struct C : Processor { double delay = 0.5; double process(double in) {"
        " delay = delay * 0.5 + in; return delay; } };",
        "struct C : Processor { double process(double delay) { return delay * 2; } };",
        "struct C : Processor { double process(double in) { const double delay = in * 3;"
        " return delay; } };",
        "struct C : Processor { double delay = 0; double process(double in) {"
        " delay = in + 0.5 * delay(delay, 0.001, 0.1); return delay; } };",
        "struct C : Processor { double process(double delay) {"
        " return delay(delay(delay, 0.002, 0.1, 0.25), 0.001, 0.1, delay); } };",
    };
    for (const char* text : texts) {
        INFO(text);
        const auto c = parse(text);
        const auto again = parse(c.canonical);
        CHECK(again == c);
        CHECK(again.code == c.code);
        CHECK(again.delays == c.delays);
    }
    CHECK(parse(texts[0]).name == "delay");
    CHECK(parse(texts[1]).fields == std::vector<std::string>{"delay"});
    CHECK(parse(texts[2]).inputs == std::vector<std::string>{"delay"});
    CHECK(parse(texts[3]).delays.empty());
    CHECK(parse(texts[4]).delays.size() == 1);
    const auto nested = parse(texts[5]);
    REQUIRE(nested.delays.size() == 2);
    CHECK(nested.canonical.find("delay(delay(delay, 0.002, 0.1, 0.25), 0.001, 0.1, delay)") !=
          std::string::npos);
    // The inner call takes lane 0, the outer lane 1; the outer feedback is
    // the input register.
    std::vector<const Component::Instruction*> calls;
    for (const auto& in : nested.code)
        if (in.fn == Component::Fn::Delay) calls.push_back(&in);
    REQUIRE(calls.size() == 2);
    CHECK(calls[0]->c == 0);
    CHECK(calls[1]->c == 1);
    CHECK(calls[1]->feedback == Component::kInputBase);
    CHECK(calls[0]->feedback >= Component::kTempBase);
    // A plain field named delay steps as it always did, with no lanes.
    const auto field = parse(texts[1]);
    double state[] = {0.5};
    const double in[] = {1.0};
    CHECK(field.step(state, in, 48000.0) == 1.25);
    CHECK(state[0] == 1.25);
}

TEST_CASE("component: delay's fourth argument feeds the read value back into its lane") {
    // Each call reads d first, then pushes in + clamp(feedback) * d and
    // returns d: echoes repeat every period with no extra sample per trip.
    const auto c =
        parse(wrap("return delay(in, t, 0.25, g);", "", "double in, double t, double g"));
    REQUIRE(c.delays.size() == 1);
    CHECK(c.canonical.find("delay(in, t, 0.25, g)") != std::string::npos);
    CHECK(parse(c.canonical).code == c.code);
    const double rate = 1000;
    for (const double g : {0.5, -0.25, 1.0, -3.0, 0.999}) {
        INFO(g);
        const double kept = std::clamp(g, -0.999, 0.999);
        // The fake reads 0 as the newest pushed value, so the period is
        // samples + 1.
        const double samples = 4;
        const int period = 5;
        FakeLanes fake;
        const auto lanes = fake.lanes();
        double echo = 1.0;
        for (int n = 0; n < 40; ++n) {
            const double in[] = {n == 0 ? 1.0 : 0.0, samples / rate, g};
            const double out = c.step({}, in, rate, &lanes);
            double want = 0.0;
            if (n > 0 && n % period == 0) {
                want = echo;
                echo *= kept;
            }
            REQUIRE(out == want);
        }
        // Read, then push, once per sample: nothing extra.
        REQUIRE(fake.calls.size() == 80);
        for (std::size_t k = 0; k < fake.calls.size(); ++k) CHECK(fake.calls[k].push == (k % 2));
    }
    // A fractional length matches a hand-written feedback delay sample for sample.
    const double samples = 3.37;
    for (const double g : {0.6, 1.0}) {
        FakeLanes fake;
        const auto lanes = fake.lanes();
        std::vector<double> ref;
        for (int n = 0; n < 200; ++n) {
            const double x = n == 0 ? 1.0 : 0.0;
            const double d = FakeLanes::readAt(ref, samples);
            ref.push_back(x + std::clamp(g, -0.999, 0.999) * d);
            const double in[] = {x, samples / rate, g};
            REQUIRE(c.step({}, in, rate, &lanes) == d);
        }
        CHECK(fake.history[0] == ref);
    }
}

TEST_CASE("component: delay feedback never writes a non-finite value") {
    const auto c = parse(wrap("return delay(in, 0, 0.1, g);", "", "double in, double g"));
    const double inf = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    FakeLanes fake;
    const auto lanes = fake.lanes();
    const auto push = [&](double x, double g) {
        const double in[] = {x, g};
        fake.calls.clear();
        c.step({}, in, 1000.0, &lanes);
        REQUIRE(fake.calls.size() == 2);
        return fake.calls[1].value;
    };
    CHECK(push(2.0, 0.5) == 2.0);    // d = 0: in alone
    CHECK(push(0.0, 0.5) == 1.0);    // 0 + 0.5 * 2
    CHECK(push(0.0, inf) == 0.999);  // clamped to 0.999
    CHECK(push(0.0, -inf) == -0.999 * 0.999);
    CHECK(push(1.0, nan) == 0.0);  // feedback not finite: 0 is stored
    CHECK(push(inf, 0.5) == 0.0);  // input not finite: 0 is stored
    CHECK(push(nan, 0.0) == 0.0);
    for (double v : fake.history[0]) CHECK(std::isfinite(v));
}

TEST_CASE("component: the written feedback delay prints step's arithmetic") {
    const auto c = parse(
        "struct Zqfb : Processor { double process(double zqin, double zqt, double zqg) {"
        " return delay(zqin, zqt, 0.25, zqg) + delay(zqin, zqt, 0.1, 1); } };");
    Component::Names names{.inputs = {"x", "t", "g"}, .state = {}, .prefix = "k_", .output = "out"};
    names.delays = "delays";
    names.delayBase = 2;
    const auto body = c.writeBody(names);
    REQUIRE(body.ok());
    const std::string& text = body.value();
    INFO(text);
    CHECK(text.find("zq") == std::string::npos);
    const auto pos = [&](const std::string& s) {
        const auto at = text.find(s);
        INFO(s);
        CHECK(at != std::string::npos);
        return at;
    };
    std::vector<int> regs;
    for (std::size_t i = 0; i < c.code.size(); ++i)
        if (c.code[i].fn == Component::Fn::Delay) regs.push_back(static_cast<int>(i));
    REQUIRE(regs.size() == 2);
    const std::string o0 = "k_" + std::to_string(regs[0]), o1 = "k_" + std::to_string(regs[1]);
    const auto r0 =
        pos("const double " + o0 + " = delays.read(v, 2, isFinite(k_d0) ? k_d0 : 0.0);");
    const auto w0 = pos("const double k_w0 = k_in0 + clamp(k_in2, -0.999, 0.999) * " + o0 + ";");
    const auto p0 = pos("delays.push(v, 2, isFinite(k_w0) ? k_w0 : 0.0);");
    const auto r1 =
        pos("const double " + o1 + " = delays.read(v, 3, isFinite(k_d1) ? k_d1 : 0.0);");
    const auto w1 = pos("const double k_w1 = k_in0 + clamp(1.0, -0.999, 0.999) * " + o1 + ";");
    const auto p1 = pos("delays.push(v, 3, isFinite(k_w1) ? k_w1 : 0.0);");
    CHECK(r0 < w0);
    CHECK(w0 < p0);
    CHECK(p0 < r1);
    CHECK(r1 < w1);
    CHECK(w1 < p1);
    // Three arguments print exactly as before: no feedback temporary.
    const auto plain = parse(wrap("return delay(in, 0.001, 0.1);"));
    Component::Names n{.inputs = {"x"}, .state = {}, .prefix = "k_", .output = "out"};
    n.delays = "delays";
    const auto old = plain.writeBody(n);
    REQUIRE(old.ok());
    CHECK(old.value().find("k_w") == std::string::npos);
    CHECK(old.value().find("delays.push(v, 0, isFinite(k_in0) ? k_in0 : 0.0);") !=
          std::string::npos);
}

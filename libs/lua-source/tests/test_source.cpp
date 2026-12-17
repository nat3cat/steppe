// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/lua/decimal.h>
#include <supple/lua/source.h>

#include <ostream>
#include <string>

using namespace supple::lua::source;

namespace {
struct Expected {
    Kind kind;
    std::string_view text;
    int line = 0, column = 0;
};

void check(std::string_view text, std::initializer_list<Expected> cases) {
    Scanner scanner(text);
    for (const auto& e : cases) {
        CAPTURE(e.text);
        const auto token = scanner.next();
        REQUIRE(token);
        CHECK(token->kind == e.kind);
        CHECK(text.substr(token->begin, token->end - token->begin) == e.text);
        if (e.line) CHECK(token->loc.line == e.line);
        if (e.column) CHECK(token->loc.column == e.column);
    }
    CHECK_FALSE(scanner.next());
}
}  // namespace

TEST_CASE("Lua text: names, number runs and unfinished tokens") {
    check("  écho2(.45e-3,0x1.Fp+7) ..5 ... 3abc 0x1e-3", {{Kind::Name, "écho2", 1, 3},
                                                           {Kind::Symbol, "(", 1, 9},
                                                           {Kind::Number, ".45e-3"},
                                                           {Kind::Symbol, ","},
                                                           {Kind::Number, "0x1.Fp+7"},
                                                           {Kind::Symbol, ")"},
                                                           {Kind::Symbol, ".."},
                                                           {Kind::Number, "5"},
                                                           {Kind::Symbol, "..."},
                                                           {Kind::Number, "3abc"},
                                                           {Kind::Number, "0x1e"},
                                                           {Kind::Symbol, "-"},
                                                           {Kind::Number, "3"}});
    check(
        "[=x [[end",
        {{Kind::Symbol, "["}, {Kind::Symbol, "="}, {Kind::Name, "x"}, {Kind::LongString, "[[end"}});
    check(std::string_view("a\0b", 3),
          {{Kind::Name, "a"}, {Kind::Symbol, std::string_view("\0", 1)}, {Kind::Name, "b"}});
}

TEST_CASE("Lua text: comments, long brackets and Lua newlines") {
    check("-- hello\r\n [==[a]=]\n\rb]==] --[=[\n-- @example\r]=]\nnext",
          {{Kind::Comment, "-- hello", 1, 1},
           {Kind::LongString, "[==[a]=]\n\rb]==]", 2, 2},
           {Kind::LongComment, "--[=[\n-- @example\r]=]", 3, 7},
           {Kind::Name, "next", 6, 1}});
    check("--[[never\nend", {{Kind::LongComment, "--[[never\nend"}});
    check("'a\\'b\\z \r\n  \nc' \"\\\ncontinued\" 'incomplete\nb",
          {{Kind::String, "'a\\'b\\z \r\n  \nc'", 1, 1},
           {Kind::String, "\"\\\ncontinued\"", 3, 4},
           {Kind::String, "'incomplete", 4, 12},
           {Kind::Name, "b", 5, 1}});
}

TEST_CASE("Lua text: a long delimiter is matched exactly") {
    const auto equals = std::string(8000, '=');
    const auto text = "[" + equals + "[ ]====]" + equals + "]";
    check(text, {{Kind::LongString, text}});
}

TEST_CASE("dragging a Lua digit preserves the chosen place and spelling") {
    const std::string code = "α = 2.02 * pitch - .50";
    const auto x = code.find("2.02");
    auto d = decimalAt(code, x + 3);
    REQUIRE(d);
    CHECK(d->begin() == x);
    CHECK(d->end() == x + 4);
    CHECK(d->shifted(12) == "2.14");
    CHECK(d->shifted(-1, true) == "2.019");
    CHECK(d->shifted(0, true) == "2.02");
    CHECK(decimalAt(code, x)->shifted(-3) == "0.00");
    CHECK(decimalAt(code, x + 1)->shifted(2) == "2.22");
    CHECK(decimalAt(code, x + 2)->shifted(2, true) == "2.04");
    d = decimalAt(code, code.size() - 3);
    REQUIRE(d);
    CHECK(d->shifted(1) == ".60");
    CHECK(d->shifted(5) == "1.00");
    CHECK(d->shifted(-50) == ".00");
    CHECK(decimalAt("100", 2)->shifted(-1) == "99");
    CHECK(decimalAt("201", 1)->shifted(-15) == "51");
    CHECK(decimalAt("440", 0)->shifted(1) == "540");
    CHECK(decimalAt("440", 2)->shifted(3, true) == "440.3");
    CHECK(decimalAt("001.1", 2)->shifted(9) == "010.1");
    CHECK(decimalAt("2.", 0)->shifted(-1) == "1.");
    CHECK(decimalAt("2.", 1)->shifted(-1) == "1.9");
    CHECK(decimalAt("2.", 1)->shifted(1, true) == "2.01");
    CHECK(decimalAt("-0", 1)->shifted(-1, true) == "0");
    CHECK(decimalAt("999999999999999", 0)->shifted(10001) == "1000999999999999999");
    CHECK(decimalAt("999999999999999.", 15)->shifted(1, true) == "999999999999999.01");
}

TEST_CASE("decimals are never offered on strings, comments, names or other numeric forms") {
    for (const std::string s :
         {"", "phase2", "-- 3.5", "--[=[ 456 ]=]", "[[2.02]]", "'x42'", "\"A4\"", "0xff", "0x1p3",
          "2e-3", "4E6", "2.2.2", ".", "5oops", "1234567891234567"})
        for (std::size_t i = 0; i <= s.size(); ++i) {
            CAPTURE(s);
            CAPTURE(i);
            CHECK_FALSE(decimalAt(s, i));
        }
    CHECK_FALSE(decimalAt("v=-2.02", 2));
    CHECK_FALSE(decimalAt("1+2", 1));
    CHECK(decimalAt(std::string("1--2"), 0)->shifted(1) == "2");
}

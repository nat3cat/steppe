// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/lua/source.h>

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

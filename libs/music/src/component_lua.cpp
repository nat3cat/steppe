// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// `component [[struct Name : Processor { ... };]]` in music code
// (docs/specs/music-components.md). The text is checked once and the call
// returns a function that wires the processor into a voice like any other
// signal operation.
#include "compiler.h"

#include <algorithm>
#include <optional>

namespace supple::music::detail {
namespace {
// The bytes of distinct component text one program may check. A loop that
// keeps rewording a declaration cannot make compilation slow.
constexpr std::size_t kComponentBytes = 64 * Component::kMaxSource;

// The line of a byte in the program, from 1.
int lineAt(const Builder& b, std::size_t at) {
    return static_cast<int>(std::upper_bound(b.lineStarts.begin(), b.lineStarts.end(), at) -
                            b.lineStarts.begin());
}

// Where the declared text begins in the program, when it is written there
// as a literal. Lua reports a call on the line where its arguments end, so
// the literal spans the call's line, or ends just before it on a long
// bracket's skipped first newline.
std::optional<std::size_t> written(const Builder& b, std::string_view text, int callLine) {
    if (text.empty() || callLine < 1 || static_cast<std::size_t>(callLine) > b.lineStarts.size())
        return std::nullopt;
    const auto line = b.lineStarts[static_cast<std::size_t>(callLine - 1)];
    const auto from = line > text.size() + 2 ? line - text.size() - 2 : 0;
    const auto last = static_cast<std::size_t>(callLine) < b.lineStarts.size()
                          ? b.lineStarts[static_cast<std::size_t>(callLine)]
                          : b.source.size();
    for (auto at = b.source.find(text, from); at != std::string_view::npos && at < last;
         at = b.source.find(text, at + 1))
        if (lineAt(b, at) - 1 <= callLine && callLine <= lineAt(b, at + text.size())) return at;
    return std::nullopt;
}

// Place a parser error, counted inside the component text, in the program.
Error locate(const Builder& b, Error error, std::string_view text, int callLine) {
    error.path = "/source";
    const auto inside = error.loc.value_or(SourceLoc{1, 1});
    const auto at = written(b, text, callLine);
    if (!at) {
        // Computed text: name the place inside it and point at the call.
        error.message += " (component text line " + std::to_string(inside.line) + ", column " +
                         std::to_string(inside.column) + ")";
        error.loc = SourceLoc{callLine, 1};
        return error;
    }
    const auto line = lineAt(b, *at);
    const auto column =
        static_cast<int>(*at - b.lineStarts[static_cast<std::size_t>(line - 1)]) + 1;
    error.loc = SourceLoc{line + inside.line - 1,
                          inside.line == 1 ? column + inside.column - 1 : inside.column};
    return error;
}

// Check and record a declaration. Returns the index in Plan::components,
// or -1 with b.sourceError set. Raises no Lua error, so every C++ object
// here is destroyed before the caller unwinds.
int admit(Builder& b, std::string_view text, int callLine) {
    if (const auto seen = b.componentTexts.find(text); seen != b.componentTexts.end())
        return seen->second;
    b.componentBytes += text.size();
    if (b.componentBytes > kComponentBytes) {
        b.sourceError = Error("music.limit",
                              "components ask to check more than " +
                                  std::to_string(kComponentBytes / 1024) + " KiB of text",
                              "/source", "declare each component once, outside loops")
                            .withLoc({callLine, 1});
        return -1;
    }
    auto parsed = parseComponent(text);
    if (!parsed) {
        b.sourceError = locate(b, std::move(parsed).error(), text, callLine);
        return -1;
    }
    auto& all = b.plan.components;
    auto index = static_cast<int>(std::find(all.begin(), all.end(), *parsed) - all.begin());
    if (index == static_cast<int>(all.size())) {
        if (all.size() >= kMaxComponents) {
            b.sourceError =
                Error("music.limit",
                      "use at most " + std::to_string(kMaxComponents) + " distinct components",
                      "/source", "reuse one component for several voices or notes")
                    .withLoc({callLine, 1});
            return -1;
        }
        all.push_back(std::move(*parsed));
    }
    b.componentTexts.emplace(std::string(text), index);
    return index;
}

// The function a declaration returns: one operand per process() input.
int process(lua_State* L) {
    const auto index = static_cast<std::size_t>(lua_tointeger(L, lua_upvalueindex(1)));
    auto& b = builder(L);
    const auto& c = b.plan.components[index];
    const int count = static_cast<int>(c.inputs.size());
    if (lua_gettop(L) != count) {
        b.errorCode = "music.arguments";
        b.errorHint = "pass one signal or number for each of";
        for (const auto& input : c.inputs) b.errorHint += " " + input;
        return luaL_error(L, "%s takes %d input%s, like its process()", c.name.c_str(), count,
                          count == 1 ? "" : "s");
    }
    Node n{Op::Component};
    for (int k = 0; k < count; ++k) {
        const int id = signal(L, k + 1);
        (k == 0 ? n.a : k == 1 ? n.b : k == 2 ? n.c : n.d) = id;
    }
    n.x = static_cast<double>(index);
    n.y = componentWork(c);
    return pushOperation(L, n);
}

int declare(lua_State* L) {
    arity(L, 1, 1, "use local f = component [[struct Name : Processor { ... };]]");
    if (lua_type(L, 1) != LUA_TSTRING)
        return luaL_argerror(L, 1, "expected component text, e.g. component [[struct ...]]");
    std::size_t size = 0;
    const char* bytes = lua_tolstring(L, 1, &size);
    const int index = admit(builder(L), {bytes, size}, line(L));
    if (index < 0) {
        lua_pushliteral(L, "music source error");
        return lua_error(L);
    }
    lua_pushinteger(L, index);
    lua_pushcclosure(L, process, 1);
    return 1;
}
}  // namespace

void bindComponents(lua_State* L) { lua_register(L, "component", declare); }
}  // namespace supple::music::detail

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// An observation from a score is inert data. Snapshot it at the call site,
// with no evaluation of user conversions, metatables or callbacks.
#include "compiler.h"

#include <supple/json/utf8.h>
#include <cmath>

namespace supple::music::detail {
namespace {
using json::Value;

void account(lua_State* L, std::size_t bytes) {
    auto& b = builder(L);
    b.reportBytes += bytes;
    if (b.reportBytes > 32768)
        fail(L, "music.limit", "use at most 32 KiB of text in reports, including keys");
}
Value snapshot(lua_State* L, int index, int depth) {
    auto& b = builder(L);
    if (++b.reportEntries > 4096)
        fail(L, "music.limit", "report at most 4096 values including tables");
    if (b.reportEntries % 128 == 0 && b.cancelled && b.cancelled())
        fail(L, "job.cancelled", "music report cancelled");
    switch (lua_type(L, index)) {
        case LUA_TBOOLEAN:
            return lua_toboolean(L, index) != 0;
        case LUA_TNUMBER:
            if (lua_isinteger(L, index)) return static_cast<std::int64_t>(lua_tointeger(L, index));
            if (!std::isfinite(lua_tonumber(L, index)))
                fail(L, "music.report", "report only finite numbers");
            return lua_tonumber(L, index);
        case LUA_TSTRING: {
            std::size_t n = 0;
            const char* text = lua_tolstring(L, index, &n);
            const std::string_view view{text, n};
            if (n > 256 || view.find('\0') != view.npos ||
                json::firstInvalidUtf8(view) != view.npos)
                fail(L, "music.report", "report text needs at most 256 UTF-8 bytes without NUL");
            account(L, n);
            return view;
        }
        case LUA_TTABLE:
            break;
        default:
            fail(L, "music.report", "report numbers, text, booleans, lists or named fields");
            return {};
    }
    if (depth >= 4)
        fail(L, "music.limit", "use at most four levels of tables in reports and avoid cycles");
    // lua_next has no defined traversal order. Validate every key and put
    // integer entries back in order. Sort named fields before publication.
    index = lua_absindex(L, index);
    const auto size = lua_rawlen(L, index);
    if (size > 4096 - b.reportEntries) fail(L, "music.limit", "use a shorter list in report()");
    auto value = size ? Value(json::Array(size)) : Value::object();
    std::size_t fields = 0;
    chargeTable(L, index);
    lua_pushnil(L);
    while (lua_next(L, index)) {
        ++fields;
        if (!size && lua_type(L, -2) == LUA_TSTRING) {
            const auto key = name(L, -2);
            account(L, key.size());
            value[key] = snapshot(L, -1, depth + 1);
        } else if (size && lua_isinteger(L, -2) && lua_tointeger(L, -2) >= 1 &&
                   static_cast<std::size_t>(lua_tointeger(L, -2)) <= size) {
            const auto i = static_cast<std::size_t>(lua_tointeger(L, -2)) - 1;
            value.asArray()[i] = snapshot(L, -1, depth + 1);
        } else {
            fail(L, "music.report", "use a list starting at 1 without gaps, or only named fields");
        }
        lua_pop(L, 1);
    }
    if (!fields) return Value::array();
    if (size && fields != size) fail(L, "music.report", "report lists cannot have gaps");
    if (!size) value.asObject().sortKeys();
    return value;
}

int report(lua_State* L) {
    arity(L, 2, 33, "use report(name, value) or report(name, first, second, ...)");
    const auto key = name(L, 1);
    auto& values = builder(L).plan.score.report;
    if (values.find(key))
        return fail(L, "music.report", "use a different name for each report or collect a list");
    if (values.size() >= 32)
        return fail(L, "music.limit", "use at most 32 named reports per score");
    account(L, key.size());
    if (lua_gettop(L) == 2) {
        values[key] = snapshot(L, 2, 0);
    } else {
        auto list = Value::array();
        for (int i = 2; i <= lua_gettop(L); ++i) list.push_back(snapshot(L, i, 0));
        values[key] = std::move(list);
    }
    return 0;
}
}  // namespace

void bindReport(lua_State* L) { lua_register(L, "report", report); }
}  // namespace supple::music::detail

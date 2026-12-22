// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The parts of Lua's standard library a music program reaches for first,
// rewritten for the sandbox (docs/specs/music-code.md#lua). Each is deterministic
// across platforms, locales and runs: pairs visits keys in a defined order,
// sort is a stable merge sort, numbers print without the C locale, and
// random numbers come from the score's seeded stream. Nothing prints an
// address. Native loops charge their work to the instruction budget, and
// every string they make is subject to the same 4096-byte cap as `..`.
#include "compiler.h"

#include <supple/json/utf8.h>
#include <algorithm>
#include <bit>
#include <charconv>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace supple::music::detail {
namespace {

constexpr std::size_t kTextUnit = 64;  // bytes of produced text per work unit

std::size_t log2Ceil(std::size_t n) { return n < 2 ? 1 : std::bit_width(n - 1); }

// Push `text`. Longer than kLuaStringBytes, the allocator refuses it and the
// program stops with the same music.memory error as an over-long `..`.
void pushText(lua_State* L, std::string& text) {
    if (text.size() > kLuaStringBytes) text.resize(kLuaStringBytes + 1);
    lua_pushlstring(L, text.data(), text.size());
}

void table(lua_State* L, int index) {
    if (lua_type(L, index) != LUA_TTABLE) argumentError(L, index, "expected a table");
}

lua_Integer whole(lua_State* L, int index) {
    int ok = 0;
    const auto n = lua_tointegerx(L, index, &ok);
    if (!ok || lua_type(L, index) != LUA_TNUMBER)
        argumentError(L, index,
                      lua_type(L, index) == LUA_TNUMBER ? "number has no integer representation"
                                                        : "expected a whole number");
    return n;
}
lua_Integer whole(lua_State* L, int index, lua_Integer fallback) {
    return lua_isnoneornil(L, index) ? fallback : whole(L, index);
}

// Numbers as Lua's tostring writes them in the C locale: integers in
// decimal, floats as %.14g with ".0" added when they look like integers.
void appendNumber(lua_State* L, int index, std::string& out) {
    char text[64];
    if (lua_isinteger(L, index)) {
        const auto r = std::to_chars(text, text + sizeof text, lua_tointeger(L, index));
        out.append(text, r.ptr);
        return;
    }
    const double v = lua_tonumber(L, index);
    if (std::isnan(v)) {
        out += "nan";
        return;
    }
    if (std::isinf(v)) {
        out += v < 0 ? "-inf" : "inf";
        return;
    }
    const auto r = std::to_chars(text, text + sizeof text, v, std::chars_format::general, 14);
    const std::string_view written(text, static_cast<std::size_t>(r.ptr - text));
    out += written;
    if (written.find_first_not_of("-0123456789") == written.npos) out += ".0";
}

// What tostring, print and %s show. Values without a printable form show
// their kind and never an address.
void appendText(lua_State* L, int index, std::string& out) {
    switch (lua_type(L, index)) {
        case LUA_TNIL:
            out += "nil";
            return;
        case LUA_TBOOLEAN:
            out += lua_toboolean(L, index) ? "true" : "false";
            return;
        case LUA_TNUMBER:
            appendNumber(L, index, out);
            return;
        case LUA_TSTRING: {
            std::size_t n = 0;
            const char* s = lua_tolstring(L, index, &n);
            out.append(s, std::min(n, kLuaStringBytes + 1));
            return;
        }
        case LUA_TUSERDATA:
            if (luaL_testudata(L, index, kSignal)) {
                out += "signal";
                return;
            }
            if (luaL_testudata(L, index, kBufferType)) {
                out += "buffer";
                return;
            }
            out += "userdata";
            return;
        default:
            out += lua_typename(L, lua_type(L, index));
            return;
    }
}

int toString(lua_State* L) {
    arity(L, 1, 1, "use tostring(value)");
    std::string text;
    appendText(L, 1, text);
    chargeWork(L, 1 + text.size() / kTextUnit);
    pushText(L, text);
    return 1;
}

// One report line per print, as text. Invalid UTF-8 or NUL bytes become
// '?', and a line keeps at most 256 bytes, like any report text.
int print(lua_State* L) {
    std::string line;
    for (int i = 1; i <= lua_gettop(L) && line.size() <= 256; ++i) {
        if (i > 1) line += '\t';
        appendText(L, i, line);
    }
    for (std::size_t at = 0;;) {
        const auto bad = json::firstInvalidUtf8(std::string_view(line).substr(at));
        if (bad == std::string_view::npos) break;
        at += bad;
        line[at++] = '?';
    }
    std::replace(line.begin(), line.end(), '\0', '?');
    if (line.size() > 256) {
        std::size_t keep = 253;
        while (keep && (static_cast<unsigned char>(line[keep]) & 0xC0) == 0x80) --keep;
        line.resize(keep);
        line += "...";
    }
    chargeWork(L, 1 + line.size() / kTextUnit);
    auto& b = builder(L);
    auto& report = b.plan.score.report;
    if (!b.printReport) {
        if (report.find("print"))
            return fail(L, "music.report", "print() writes the report named 'print'; rename yours");
        if (report.size() >= 32)
            return fail(L, "music.limit", "use at most 32 named reports per score");
        report["print"] = json::Value::array();
        b.printReport = true;
        b.reportBytes += 5;
        ++b.reportEntries;
    }
    if (++b.reportEntries > 4096)
        return fail(L, "music.limit", "report at most 4096 values including printed lines");
    if ((b.reportBytes += line.size()) > 32768)
        return fail(L, "music.limit", "use at most 32 KiB of text in reports and printed lines");
    report["print"].push_back(json::Value(line));
    return 0;
}

// ---- table ----------------------------------------------------------------

int tableInsert(lua_State* L) {
    arity(L, 2, 3, "use table.insert(list, value) or table.insert(list, position, value)");
    table(L, 1);
    const auto n = static_cast<lua_Integer>(lua_rawlen(L, 1));
    if (lua_gettop(L) == 2) {
        chargeWork(L, 1);
        lua_rawseti(L, 1, n + 1);
        return 0;
    }
    const auto at = whole(L, 2);
    if (at < 1 || at > n + 1) argumentError(L, 2, "position out of bounds");
    chargeWork(L, static_cast<std::size_t>(n - at + 2));
    for (auto i = n; i >= at; --i) {
        lua_rawgeti(L, 1, i);
        lua_rawseti(L, 1, i + 1);
    }
    lua_rawseti(L, 1, at);
    return 0;
}

int tableRemove(lua_State* L) {
    arity(L, 1, 2, "use table.remove(list) or table.remove(list, position)");
    table(L, 1);
    const auto n = static_cast<lua_Integer>(lua_rawlen(L, 1));
    auto at = whole(L, 2, n);
    // As in Lua: any position 1..n+1, and also 0 or n for an empty list.
    if (at != n && (at < 1 || at > n + 1)) argumentError(L, 2, "position out of bounds");
    chargeWork(L, static_cast<std::size_t>(std::max<lua_Integer>(1, n - at + 1)));
    lua_rawgeti(L, 1, at);
    for (; at < n; ++at) {
        lua_rawgeti(L, 1, at + 1);
        lua_rawseti(L, 1, at);
    }
    lua_pushnil(L);
    lua_rawseti(L, 1, at);
    return 1;
}

int tableConcat(lua_State* L) {
    arity(L, 1, 4, "use table.concat(list [, separator [, first [, last]]])");
    table(L, 1);
    std::size_t gap = 0;
    const char* separator = "";
    if (!lua_isnoneornil(L, 2)) {
        if (lua_type(L, 2) != LUA_TSTRING) argumentError(L, 2, "expected a separator string");
        separator = lua_tolstring(L, 2, &gap);
    }
    const auto first = whole(L, 3, 1);
    const auto last = whole(L, 4, static_cast<lua_Integer>(lua_rawlen(L, 1)));
    std::string out;
    if (first <= last) {
        const auto count = static_cast<std::uint64_t>(last) - static_cast<std::uint64_t>(first);
        chargeWork(L, count < kLuaStringBytes * 16 ? count + 1 : SIZE_MAX);
        for (auto i = first;; ++i) {
            const auto type = lua_rawgeti(L, 1, i);
            if (type != LUA_TSTRING && type != LUA_TNUMBER) {
                const std::string message = "table.concat needs strings or numbers; entry " +
                                            std::to_string(i) + " is " + lua_typename(L, type);
                fail(L, "music.arguments", message.c_str());
            }
            appendText(L, -1, out);
            lua_pop(L, 1);
            if (i == last || out.size() > kLuaStringBytes) break;
            out.append(separator, gap);
        }
    }
    chargeWork(L, out.size() / kTextUnit);
    pushText(L, out);
    return 1;
}

int tableUnpack(lua_State* L) {
    arity(L, 1, 3, "use table.unpack(list [, first [, last]])");
    table(L, 1);
    const auto first = whole(L, 2, 1);
    const auto last = whole(L, 3, static_cast<lua_Integer>(lua_rawlen(L, 1)));
    if (first > last) return 0;
    const auto count = static_cast<std::uint64_t>(last) - static_cast<std::uint64_t>(first);
    if (count >= 1000000 || !lua_checkstack(L, static_cast<int>(count) + 1))
        return fail(L, "music.limit", "too many results to unpack; index the list instead");
    chargeWork(L, count + 1);
    for (auto i = first;; ++i) {
        lua_rawgeti(L, 1, i);
        if (i == last) break;
    }
    return static_cast<int>(count + 1);
}

// Strings compare byte by byte, independent of the C locale.
bool lessStrings(lua_State* L, int a, int b) {
    std::size_t na = 0, nb = 0;
    const char* sa = lua_tolstring(L, a, &na);
    const char* sb = lua_tolstring(L, b, &nb);
    const int c = std::memcmp(sa, sb, std::min(na, nb));
    return c < 0 || (c == 0 && na < nb);
}

// pairs order: numbers ascending, then strings byte-wise, then false, true.
int keyRank(lua_State* L, int index) {
    switch (lua_type(L, index)) {
        case LUA_TNUMBER:
            return 0;
        case LUA_TSTRING:
            return 1;
        case LUA_TBOOLEAN:
            return 2 + lua_toboolean(L, index);
        default:
            return -1;
    }
}
bool lessKeys(lua_State* L, int a, int b) {
    const int ra = keyRank(L, a), rb = keyRank(L, b);
    if (ra != rb) return ra < rb;
    if (ra == 0) return lua_compare(L, a, b, LUA_OPLT);
    if (ra == 1) return lessStrings(L, a, b);
    return false;
}

// Is the value at `b` ordered before the one at `a`? A comparator, if
// any, is at `comparator`, called as comparator(b, a) like Lua's own sort.
bool before(lua_State* L, int b, int a, int comparator, bool keys) {
    if (keys) return lessKeys(L, b, a);
    if (comparator) {
        lua_pushvalue(L, comparator);
        lua_pushvalue(L, b);
        lua_pushvalue(L, a);
        lua_call(L, 2, 1);
        const bool result = lua_toboolean(L, -1);
        lua_pop(L, 1);
        return result;
    }
    const int ta = lua_type(L, a), tb = lua_type(L, b);
    if (ta == LUA_TNUMBER && tb == LUA_TNUMBER) return lua_compare(L, b, a, LUA_OPLT);
    if (ta == LUA_TSTRING && tb == LUA_TSTRING) return lessStrings(L, b, a);
    builder(L).errorHint =
        "sort numbers or strings, or pass table.sort(list, function(a, b) ... end)";
    return fail(L, "music.arguments",
                "table.sort compares numbers with numbers and strings with strings");
}

// Stable bottom-up merge sort of list[1..n], using a scratch table of the
// same length. Equal elements keep their order, so the result never
// depends on the algorithm's internals.
void mergeSort(lua_State* L, int list, lua_Integer n, int comparator, bool keys) {
    chargeWork(L, static_cast<std::size_t>(n) * (log2Ceil(static_cast<std::size_t>(n)) + 1));
    luaL_checkstack(L, 8, "sorting");
    lua_createtable(L, static_cast<int>(std::min<lua_Integer>(n, INT_MAX)), 0);
    int from = list, to = lua_gettop(L);
    for (lua_Integer width = 1; width < n; width *= 2) {
        for (lua_Integer lo = 1; lo <= n; lo += 2 * width) {
            const auto mid = std::min(lo + width, n + 1), hi = std::min(lo + 2 * width, n + 1);
            auto i = lo, j = mid, k = lo;
            while (i < mid && j < hi) {
                lua_rawgeti(L, from, i);
                lua_rawgeti(L, from, j);
                const int a = lua_gettop(L) - 1, b = a + 1;
                const bool right = before(L, b, a, comparator, keys);
                lua_pushvalue(L, right ? b : a);
                lua_rawseti(L, to, k++);
                lua_pop(L, 2);
                ++(right ? j : i);
            }
            for (; i < mid; ++i) {
                lua_rawgeti(L, from, i);
                lua_rawseti(L, to, k++);
            }
            for (; j < hi; ++j) {
                lua_rawgeti(L, from, j);
                lua_rawseti(L, to, k++);
            }
        }
        std::swap(from, to);
    }
    if (from != list)
        for (lua_Integer i = 1; i <= n; ++i) {
            lua_rawgeti(L, from, i);
            lua_rawseti(L, list, i);
        }
    lua_pop(L, 1);
}

int tableSort(lua_State* L) {
    arity(L, 1, 2, "use table.sort(list [, function(a, b) return a < b end])");
    table(L, 1);
    if (!lua_isnoneornil(L, 2) && lua_type(L, 2) != LUA_TFUNCTION)
        argumentError(L, 2, "expected a comparison function");
    const bool custom = !lua_isnoneornil(L, 2);
    lua_settop(L, 2);
    const auto n = static_cast<lua_Integer>(lua_rawlen(L, 1));
    if (n > 1) mergeSort(L, 1, n, custom ? 2 : 0, false);
    return 0;
}

// ---- pairs ----------------------------------------------------------------

int nextPair(lua_State* L) {
    auto at = lua_tointeger(L, lua_upvalueindex(3));
    for (;;) {
        if (lua_rawgeti(L, lua_upvalueindex(2), ++at) == LUA_TNIL) return 1;
        lua_pushvalue(L, -1);
        if (lua_rawget(L, lua_upvalueindex(1)) != LUA_TNIL) break;
        lua_pop(L, 2);  // removed since pairs() was called
    }
    lua_pushinteger(L, at);
    lua_replace(L, lua_upvalueindex(3));
    return 2;
}

// Keys are collected and sorted when pairs is called. Assigning to an
// existing key or removing one during the loop is fine; a key added during
// the loop is not visited. Values are read as the loop reaches them.
int sortedPairs(lua_State* L) {
    arity(L, 1, 1, "use for key, value in pairs(t) do ... end");
    table(L, 1);
    chargeTable(L, 1);
    lua_newtable(L);
    lua_Integer count = 0;
    lua_pushnil(L);
    while (lua_next(L, 1)) {
        lua_pop(L, 1);
        if (keyRank(L, -1) < 0) {
            builder(L).errorHint =
                "use numbers, strings or booleans as keys of a table you pairs()";
            return fail(L, "music.arguments", "pairs orders number, string and boolean keys only");
        }
        lua_pushvalue(L, -1);
        lua_rawseti(L, 2, ++count);
    }
    if (count > 1)
        mergeSort(L, 2, count, 0, true);
    else
        chargeWork(L, 1);
    lua_pushinteger(L, 0);
    lua_pushcclosure(L, nextPair, 3);
    lua_pushnil(L);
    lua_pushnil(L);
    return 3;
}

// ---- string ---------------------------------------------------------------

std::string_view text(lua_State* L, int index) {
    if (lua_type(L, index) != LUA_TSTRING) argumentError(L, index, "expected a string");
    std::size_t n = 0;
    const char* s = lua_tolstring(L, index, &n);
    return {s, n};
}

int stringLength(lua_State* L) {
    arity(L, 1, 1, "use string.len(s) or #s");
    lua_pushinteger(L, static_cast<lua_Integer>(text(L, 1).size()));
    return 1;
}

// Lua's string.sub: 1-based, negative positions count from the end.
int stringSub(lua_State* L) {
    arity(L, 2, 3, "use string.sub(s, first [, last])");
    const auto s = text(L, 1);
    const auto size = static_cast<lua_Integer>(s.size());
    const auto position = [&](lua_Integer p) { return p >= 0 ? p : p < -size ? 0 : size + p + 1; };
    auto first = position(whole(L, 2));
    auto last = position(whole(L, 3, -1));
    first = std::max<lua_Integer>(first, 1);
    last = std::min(last, size);
    if (first > last) {
        lua_pushliteral(L, "");
        return 1;
    }
    chargeWork(L, 1 + static_cast<std::size_t>(last - first + 1) / kTextUnit);
    lua_pushlstring(L, s.data() + first - 1, static_cast<std::size_t>(last - first + 1));
    return 1;
}

// ASCII only, so the result never depends on the C locale.
int stringCase(lua_State* L) {
    const bool upper = lua_toboolean(L, lua_upvalueindex(1));
    arity(L, 1, 1, upper ? "use string.upper(s)" : "use string.lower(s)");
    std::string s(text(L, 1));
    for (auto& c : s)
        if (upper ? (c >= 'a' && c <= 'z') : (c >= 'A' && c <= 'Z')) c ^= 0x20;
    chargeWork(L, 1 + s.size() / kTextUnit);
    pushText(L, s);
    return 1;
}

int stringRepeat(lua_State* L) {
    arity(L, 2, 3, "use string.rep(s, count [, separator])");
    const auto s = text(L, 1);
    const auto count = whole(L, 2);
    const auto separator = lua_isnoneornil(L, 3) ? std::string_view{} : text(L, 3);
    std::string out;
    // Each repetition after the first adds at least one byte unless both
    // strings are empty, so the loop stops within the cap; an empty result
    // is known at once, however large the count.
    if (count > 0 && !(s.empty() && separator.empty()))
        for (lua_Integer i = 0; i < count && out.size() <= kLuaStringBytes; ++i) {
            if (i) out += separator;
            out += s;
        }
    chargeWork(L, 1 + out.size() / kTextUnit);
    pushText(L, out);
    return 1;
}

// string.format with the conversions of C's printf that have one exact,
// locale-free meaning: %d %i %x %X %o %c %f %F %e %E %g %G %s and %%,
// with flags - + space 0, and a width and precision of at most two digits.
struct Spec {
    bool left = false, plus = false, space = false, zero = false;
    int width = 0, precision = -1;
    char conversion = 0;
};

void pad(std::string& out, std::string_view sign, std::string_view body, const Spec& f,
         bool zeros) {
    const auto used = sign.size() + body.size();
    const auto fill = f.width > static_cast<int>(used) ? f.width - used : 0;
    if (f.left) {
        out.append(sign).append(body).append(fill, ' ');
    } else if (zeros && f.zero) {
        out.append(sign).append(fill, '0').append(body);
    } else {
        out.append(fill, ' ').append(sign).append(body);
    }
}

void formatInteger(lua_State* L, int arg, const Spec& f, std::string& out) {
    const auto value = whole(L, arg);
    char digits[80];
    std::string_view sign;
    std::to_chars_result r{};
    const auto magnitude = static_cast<std::uint64_t>(value);
    switch (f.conversion) {
        case 'x':
        case 'X':
            r = std::to_chars(digits, digits + sizeof digits, magnitude, 16);
            break;
        case 'o':
            r = std::to_chars(digits, digits + sizeof digits, magnitude, 8);
            break;
        default:
            r = std::to_chars(digits, digits + sizeof digits,
                              value < 0 ? 0 - magnitude : magnitude);
            sign = value < 0 ? "-" : f.plus ? "+" : f.space ? " " : "";
            break;
    }
    std::string body(digits, r.ptr);
    if (f.conversion == 'X')
        for (auto& c : body)
            if (c >= 'a' && c <= 'f') c ^= 0x20;
    if (f.precision >= 0) {
        if (f.precision == 0 && value == 0) body.clear();
        if (static_cast<int>(body.size()) < f.precision)
            body.insert(0, static_cast<std::size_t>(f.precision) - body.size(), '0');
    }
    pad(out, sign, body, f, f.precision < 0);
}

void formatFloat(lua_State* L, int arg, const Spec& f, std::string& out) {
    if (lua_type(L, arg) != LUA_TNUMBER) argumentError(L, arg, "expected a number");
    const double value = lua_tonumber(L, arg);
    const bool upper = f.conversion == 'F' || f.conversion == 'E' || f.conversion == 'G';
    const std::string_view sign = std::signbit(value) ? "-" : f.plus ? "+" : f.space ? " " : "";
    std::string body;
    if (!std::isfinite(value)) {
        body = std::isnan(value) ? "nan" : "inf";
    } else {
        char digits[512];
        const auto format = f.conversion == 'f' || f.conversion == 'F' ? std::chars_format::fixed
                            : f.conversion == 'e' || f.conversion == 'E'
                                ? std::chars_format::scientific
                                : std::chars_format::general;
        const auto r = std::to_chars(digits, digits + sizeof digits, std::abs(value), format,
                                     f.precision < 0 ? 6 : f.precision);
        body.assign(digits, r.ptr);
    }
    if (upper)
        for (auto& c : body)
            if (c >= 'a' && c <= 'z') c ^= 0x20;
    pad(out, std::isnan(value) ? std::string_view{} : sign, body, f, std::isfinite(value));
}

int stringFormat(lua_State* L) {
    const auto pattern = text(L, 1);
    std::string out;
    int arg = 1;
    for (std::size_t i = 0; i < pattern.size() && out.size() <= kLuaStringBytes; ++i) {
        if (pattern[i] != '%') {
            out += pattern[i];
            continue;
        }
        const auto start = i++;
        if (i < pattern.size() && pattern[i] == '%') {
            out += '%';
            continue;
        }
        Spec f;
        for (; i < pattern.size(); ++i) {
            const char c = pattern[i];
            if (c == '-')
                f.left = true;
            else if (c == '+')
                f.plus = true;
            else if (c == ' ')
                f.space = true;
            else if (c == '0')
                f.zero = true;
            else
                break;
        }
        const auto digits = [&](int& into) {
            int n = 0;
            for (; i < pattern.size() && n < 3 && pattern[i] >= '0' && pattern[i] <= '9'; ++i, ++n)
                into = into * 10 + (pattern[i] - '0');
            return n;
        };
        bool valid = digits(f.width) <= 2;
        if (valid && i < pattern.size() && pattern[i] == '.') {
            ++i;
            f.precision = 0;
            valid = digits(f.precision) <= 2;
        }
        f.conversion = i < pattern.size() ? pattern[i] : 0;
        if (!valid || !f.conversion || !std::strchr("diouxXcfFeEgGs", f.conversion) ||
            f.conversion == 'u') {
            auto& b = builder(L);
            b.errorHint =
                "string.format supports %d %i %x %X %o %c %f %F %e %E %g %G %s and %%, with "
                "flags - + space 0 and at most two-digit width and precision";
            const auto shown = pattern.substr(start, std::min<std::size_t>(i - start + 1, 16));
            const auto message = "invalid conversion '" + std::string(shown) + "' to 'format'";
            return fail(L, "music.arguments", message.c_str());
        }
        if (++arg > lua_gettop(L)) argumentError(L, arg, "no value");
        switch (f.conversion) {
            case 'c': {
                const auto c = whole(L, arg);
                if (c < 0 || c > 255) argumentError(L, arg, "expected a byte 0..255");
                pad(out, {}, std::string(1, static_cast<char>(c)), f, false);
                break;
            }
            case 's': {
                std::string s;
                appendText(L, arg, s);
                if (f.precision >= 0 && static_cast<int>(s.size()) > f.precision) {
                    auto keep = static_cast<std::size_t>(f.precision);
                    while (keep && (static_cast<unsigned char>(s[keep]) & 0xC0) == 0x80) --keep;
                    s.resize(keep);
                }
                pad(out, {}, s, f, false);
                break;
            }
            case 'd':
            case 'i':
            case 'o':
            case 'x':
            case 'X':
                formatInteger(L, arg, f, out);
                break;
            default:
                formatFloat(L, arg, f, out);
                break;
        }
    }
    chargeWork(L, 1 + (pattern.size() + out.size()) / kTextUnit);
    pushText(L, out);
    return 1;
}

// ---- math.random ----------------------------------------------------------

// The step of randomUnit, keeping all 64 bits. rand() and math.random
// draw from one stream that starts at the score seed.
std::uint64_t randomBits(std::uint64_t& state) {
    auto n = (state += 0x9e3779b97f4a7c15ULL);
    n = (n ^ (n >> 30)) * 0xbf58476d1ce4e5b9ULL;
    n = (n ^ (n >> 27)) * 0x94d049bb133111ebULL;
    return n ^ (n >> 31);
}

// Lua 5.4's interface: random() is a float in [0, 1), random(m) an
// integer in [1, m], random(m, n) an integer in [m, n] and random(0) any
// integer. Ranges are drawn without bias by rejection.
int mathRandom(lua_State* L) {
    arity(L, 0, 2, "use math.random(), math.random(m) or math.random(m, n)");
    auto& state = builder(L).random;
    if (lua_gettop(L) == 0) {
        lua_pushnumber(L, randomUnit(state));
        return 1;
    }
    lua_Integer lo = 1, hi = 0;
    if (lua_gettop(L) == 1) {
        hi = whole(L, 1);
        if (hi == 0) {
            lua_pushinteger(L, static_cast<lua_Integer>(randomBits(state)));
            return 1;
        }
    } else {
        lo = whole(L, 1);
        hi = whole(L, 2);
    }
    if (lo > hi) argumentError(L, lua_gettop(L), "interval is empty");
    const auto span = static_cast<std::uint64_t>(hi) - static_cast<std::uint64_t>(lo);
    const auto mask = span ? ~std::uint64_t{0} >> std::countl_zero(span) : 0;
    auto r = randomBits(state) & mask;
    while (r > span) r = randomBits(state) & mask;
    lua_pushinteger(L, static_cast<lua_Integer>(static_cast<std::uint64_t>(lo) + r));
    return 1;
}

// Restart the shared stream. randomseed(seed) repeats the score's own
// sequence; the seed itself still comes from the item, not the clock.
int mathRandomSeed(lua_State* L) {
    if (lua_gettop(L) < 1 || lua_gettop(L) > 2) {
        builder(L).errorHint =
            "the score is already seeded from the item seed; math.randomseed(n) restarts "
            "rand and math.random from n";
        return fail(L, "music.arguments", "use math.randomseed(n [, m]) with whole numbers");
    }
    const auto first = static_cast<std::uint64_t>(whole(L, 1));
    const auto second = static_cast<std::uint64_t>(whole(L, 2, 0));
    builder(L).random = first ^ std::rotl(second, 32);
    return 0;
}

void setFunctions(lua_State* L, std::initializer_list<std::pair<const char*, lua_CFunction>> fs) {
    for (const auto& [key, f] : fs) {
        lua_pushcfunction(L, f);
        lua_setfield(L, -2, key);
    }
}

}  // namespace

// Called once the music globals table and math are installed.
void bindStandard(lua_State* L) {
    lua_register(L, "pairs", sortedPairs);
    lua_register(L, "print", print);
    lua_register(L, "tostring", toString);

    lua_getglobal(L, "math");
    setFunctions(L, {{"random", mathRandom}, {"randomseed", mathRandomSeed}});
    lua_pop(L, 1);

    lua_createtable(L, 0, 5);
    setFunctions(L, {{"insert", tableInsert},
                     {"remove", tableRemove},
                     {"concat", tableConcat},
                     {"unpack", tableUnpack},
                     {"sort", tableSort}});
    lua_setglobal(L, "table");

    lua_createtable(L, 0, 6);
    setFunctions(L, {{"format", stringFormat},
                     {"len", stringLength},
                     {"sub", stringSub},
                     {"rep", stringRepeat}});
    for (bool upper : {false, true}) {
        lua_pushboolean(L, upper);
        lua_pushcclosure(L, stringCase, 1);
        lua_setfield(L, -2, upper ? "upper" : "lower");
    }
    // s:format(...) and friends. Only __index: strings still do not
    // convert to numbers in arithmetic.
    lua_pushliteral(L, "");
    lua_createtable(L, 0, 1);
    lua_pushvalue(L, -3);
    lua_setfield(L, -2, "__index");
    lua_setmetatable(L, -2);
    lua_pop(L, 1);
    lua_setglobal(L, "string");
}
}  // namespace supple::music::detail

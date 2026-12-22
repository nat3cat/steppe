// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the buffer bindings share beyond buffer.h: argument checks, their
// errors and registration. The bindings are buffer.cpp (making, inspecting
// and playing a buffer), buffer_math.cpp, buffer_shape.cpp and
// buffer_transform.cpp.
#pragma once
#include <algorithm>
#include <charconv>
#include <cmath>
#include <complex>
#include <string>
#include <string_view>
#include <vector>

#include "budget.h"
#include "buffer.h"

namespace supple::music::detail::binding {

using Complex = std::complex<double>;
using Data = std::shared_ptr<BufferData>;
constexpr double kMaxValues = static_cast<double>(kBufferBytes / sizeof(double));
constexpr const char* kTooMany = "keep each buffer within 16777216 values (128 MiB)";

inline int misuse(lua_State* L, const std::string& message, const char* hint) {
    return bufferError(L, "music.buffer", message, hint);
}
inline int tooMany(lua_State* L, const std::string& message, const char* hint = kTooMany) {
    return bufferError(L, "music.limit", message, hint);
}
// A bad argument (music.arguments) with a hint.
inline int badArgument(lua_State* L, int index, const std::string& message, const char* hint) {
    builder(L).errorHint = hint;
    return luaL_argerror(L, index, message.c_str());
}
// The shortest text that reads back as v: 4, 2.5, -18000, 1e+300.
inline std::string show(double v) {
    char text[32];
    const auto [end, ec] = std::to_chars(text, text + sizeof text, v);
    return ec == std::errc{} ? std::string(text, end) : std::string("?");
}

// A whole count in least..most, checked before any allocation. The message
// says what was given and why it was refused.
inline std::size_t count(lua_State* L, int index, double least, double most, const char* what) {
    const double n = number(L, index);
    if (n != std::floor(n) || n < least || (n > most && most < kMaxValues))
        luaL_argerror(L, index, (std::string(what) + " (got " + show(n) + ")").c_str());
    if (n > most) tooMany(L, "a buffer would hold too many values");
    return static_cast<std::size_t>(n);
}
inline double rateArgument(lua_State* L, int index) {
    return range(L, index, 1, 768000, "use a sample rate from 1 to 768000 Hz");
}
inline Data make(lua_State* L, std::size_t n, double rate, bool complex = false) {
    return newBuffer(L, n, rate, complex);
}
inline double sampleRate(lua_State* L) { return builder(L).context.sampleRate; }

// Checks for cancellation every kCancelWork units of a long native loop,
// so a cancelled job stops promptly inside one large operation too.
constexpr std::size_t kCancelWork = std::size_t{1} << 16;
class Pacer {
  public:
    explicit Pacer(lua_State* L) : L_(L), b_(builder(L)) {}
    void step(std::size_t units) {
        if ((done_ += units) < kCancelWork) return;
        done_ = 0;
        if (b_.cancelled && b_.cancelled()) bufferCancelled(L_);
    }

  private:
    lua_State* L_;
    Builder& b_;
    std::size_t done_ = 0;
};

// Lets Lua's collector catch up with the native bytes of a part that has
// just become garbage. Lua sees only a small handle per buffer, so without
// this a long stream of parts piles up until the memory limit forces a
// full collection. Collection timing never changes a result.
inline void releasePart(lua_State* L, std::size_t bytes) {
    lua_gc(L, LUA_GCSTEP, static_cast<int>(std::min<std::size_t>(bytes / 1024, 1 << 20)));
}

// Registers a method on the stack below the namespace, as buffer.key and b:key.
inline void method(lua_State* L, const char* key, lua_CFunction fn, lua_Integer upvalue = -1) {
    if (upvalue >= 0) {
        lua_pushinteger(L, upvalue);
        lua_pushcclosure(L, fn, 1);
    } else {
        lua_pushcfunction(L, fn);
    }
    lua_pushvalue(L, -1);
    lua_setfield(L, -3, key);  // methods
    lua_setfield(L, -3, key);  // buffer namespace
}

// Each adds its methods. The stack holds the namespace and the methods.
void addMath(lua_State* L);
void addShapes(lua_State* L);
void addTransforms(lua_State* L);
// The arithmetic metamethods, for the metatable on top of the stack.
void addOperators(lua_State* L);

}  // namespace supple::music::detail::binding

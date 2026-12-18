// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
//
// `delay(signal, seconds [, feedback [, maxSeconds]])` and
// `delay(signal, seconds, {feedback = g, max = m})` in music code
// (docs/specs/music-delay.md). It is not a new operation: each call lowers
// to one built-in component, `struct Delay`, whose text is generated here
// from a single number (the checked maximum) and checked once per program
// by the same admit() that `component [[...]]` uses. The call then wires
// that component like a declared one, so stereo pairs, the trace, the
// portable voice and the live script all come from the component path.
//
// Nothing the musician types reaches the text: only the maximum, a finite
// double in (0, kMaxDelaySeconds], printed as the component parser prints
// numbers, so the text is already canonical and reparses to itself.
#pragma once

#include <supple/base/result.h>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>

#include "buffer.h"
#include "compiler.h"
#include "component.h"
#include "delay_pool.h"

namespace supple::music::detail {

// The maximum when the call gives none and `seconds` is not a positive
// number: 50 ms, a slapback or a short comb.
inline constexpr double kSignalDelayDefaultMax = 0.05;
static_assert(Component::kMaxDelaySeconds == kDelayLineSeconds,
              "a delay call's maximum and a delay stage's are one limit");

// The number as the component parser's canonical text spells it: shortest
// round trip in general format, always with a '.', 'e' or 'E'.
inline std::string signalDelayReal(double x) {
    char buffer[64];
    const auto r = std::to_chars(buffer, buffer + sizeof buffer, x, std::chars_format::general);
    std::string out(buffer, r.ptr);
    if (out.find_first_of(".eE") == std::string::npos) out += ".0";
    return out;
}

// The canonical text of the built-in delay with this maximum. Three inputs,
// no fields; the output is the delayed (wet) signal only. Feedback is
// clamped to ±Component::kMaxFeedback by the component's own delay().
inline std::string signalDelayText(double maxSeconds) {
    return "struct Delay : Processor {\n"
           "    double process(double signal, double seconds, double feedback) {\n"
           "        return delay(signal, seconds, " +
           signalDelayReal(maxSeconds) +
           ", feedback);\n"
           "    }\n"
           "};\n";
}

// The maximum one call gets. `seconds` is the second argument when it is a
// plain number (a constant delay), `maxSeconds` the fourth when given.
// A constant delay must be finite. A given maximum must be finite, above 0
// and at most kMaxDelaySeconds, and a constant delay must fit under it.
// Without one, a positive constant delay is its own maximum (it too must
// fit under kMaxDelaySeconds), and anything else gets
// kSignalDelayDefaultMax. Errors carry code music.arguments.
inline Result<double> signalDelayMax(std::optional<double> seconds,
                                     std::optional<double> maxSeconds) {
    constexpr double most = Component::kMaxDelaySeconds;
    if (seconds && !std::isfinite(*seconds))
        return Error("music.arguments", "delay's seconds must be a finite number", "/source",
                     "pass seconds like 0.01, or a signal with a maxSeconds");
    if (maxSeconds) {
        const double m = *maxSeconds;
        if (!std::isfinite(m) || !(m > 0.0) || m > most)
            return Error("music.arguments",
                         "delay's maxSeconds must be above 0 and at most " + signalDelayReal(most),
                         "/source", "pass the longest delay in seconds, like 0.1, up to 2");
        if (seconds && *seconds > m)
            return Error("music.arguments",
                         "delay of " + signalDelayReal(*seconds) +
                             " s is longer than its maxSeconds " + signalDelayReal(m),
                         "/source", "raise maxSeconds to at least the delay, up to 2");
        return m;
    }
    if (seconds) {
        if (*seconds > most)
            return Error("music.arguments",
                         "delay of " + signalDelayReal(*seconds) + " s is longer than " +
                             signalDelayReal(most) + " s",
                         "/source", "keep delays at 2 s or less");
        if (*seconds > 0.0) return *seconds;
    }
    return kSignalDelayDefaultMax;
}

// The Lua function `delay`. Its third argument may instead be a table of
// named options, {feedback = g, max = m}, the same values as the positional
// feedback and maxSeconds (either may be left out). `Admit` checks and records component text the
// way `component [[...]]` does (component_lua.cpp's admit), returning the
// index in Plan::components or -1 with Builder::sourceError set. Equal
// maxima share one component, checked once per program.
template <int (*Admit)(Builder&, std::string_view, int)>
int signalDelay(lua_State* L) {
    arity(L, 2, 4,
          "use delay(signal, seconds [, feedback [, maxSeconds]]), e.g. delay(x, 0.01, 0.5)");
    // {feedback = g, max = m} becomes positional feedback and maxSeconds.
    options(L, 3, {"feedback", "max"},
            "delay's options are feedback and max, e.g. delay(x, 0.5, {feedback = 0.4, max = 1})");
    for (int k = 1; k <= std::min(lua_gettop(L), 3); ++k)
        if (toBuffer(L, k)) {
            builder(L).errorHint =
                "play the buffer as a signal with b:play(t), or shift data with b:pad(n, 0)";
            return fail(L, "music.buffer", "delay takes signals and numbers, not buffers");
        }
    std::optional<double> seconds, most;
    if (lua_type(L, 2) == LUA_TNUMBER) seconds = lua_tonumber(L, 2);
    if (lua_gettop(L) >= 4 && !lua_isnil(L, 4)) {
        if (lua_type(L, 4) != LUA_TNUMBER)
            return argumentError(L, 4, "maxSeconds is a number of seconds, like 0.1, up to 2");
        most = lua_tonumber(L, 4);
    }
    auto& b = builder(L);
    const int callLine = line(L);
    auto chosen = signalDelayMax(seconds, most);
    if (!chosen) return fail(L, std::move(chosen).error().withLoc({callLine, 1}));
    const int index = Admit(b, signalDelayText(*chosen), callLine);
    if (index < 0) {
        if (b.sourceError && b.sourceError->code == "music.limit")
            b.sourceError->hint =
                "give delays fewer distinct maxSeconds: round each up to one of a few shared "
                "values, e.g. 0.05, 0.5 or 2; one voice holds 8 s of delay in all";
        lua_pushliteral(L, "music source error");
        return lua_error(L);
    }
    // The same node process() builds for a declared component.
    const auto& c = b.plan.components[static_cast<std::size_t>(index)];
    Node n{Op::Component};
    n.a = signal(L, 1);
    n.b = signal(L, 2);
    if (lua_gettop(L) >= 3 && !lua_isnil(L, 3))
        n.c = signal(L, 3);
    else
        n.c = node(L, {Op::Number, -1, -1, 0.0});
    n.x = static_cast<double>(index);
    n.y = componentWork(c);
    return pushOperation(L, n);
}

}  // namespace supple::music::detail

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A score can read one explicitly chosen lane. It produces local points,
// with no identity, access to the session or authority to edit it.
#include "compiler.h"

#include <supple/json/write.h>
#include <cmath>

namespace supple::music::detail {
namespace {

const Automation& lane(lua_State* L) {
    const auto& target = builder(L).context.automation;
    if (!target) {
        builder(L).errorHint = "select an envelope and use music.check or music.automate";
        fail(L, "music.automation", "this score needs an automation lane");
    }
    return *target;
}

double position(lua_State* L) {
    return range(L, 1, 0, builder(L).context.length, "use a beat between 0 and beats");
}

int base(lua_State* L) {
    arity(L, 1, 1, "use base(beat)");
    const double v = lane(L).base(position(L));
    if (!std::isfinite(v))
        return fail(L, "music.automation", "non-finite value on the underlying lane");
    lua_pushnumber(L, v);
    return 1;
}

int curve(lua_State* L) {
    arity(L, 2, 4, "use curve(beat, value [, shape [, tension]])");
    const auto& target = lane(L);
    auto& points = builder(L).plan.score.curve;
    if (points.size() >= kCurveLimit)
        return fail(L, "music.limit", "more than 1024 automation points. Use longer intervals");
    CurvePoint p;
    p.beat = position(L);
    p.line = line(L);
    if (!points.empty() && p.beat <= points.back().beat)
        return fail(L, "music.automation", "each point must be later than the one before it");
    p.value = number(L, 2);
    if (p.value < target.minimum || p.value > target.maximum) {
        builder(L).errorHint = "keep values from " + json::formatDouble(target.minimum) + " to " +
                               json::formatDouble(target.maximum) + " " + target.unit;
        return fail(L, "music.automation", "value outside the lane's range");
    }
    if (!lua_isnoneornil(L, 3)) p.shape = name(L, 3);
    if (p.shape != "linear" && p.shape != "square" && p.shape != "slow" &&
        p.shape != "fast_start" && p.shape != "fast_end" && p.shape != "bezier")
        return fail(L, "music.arguments",
                    "use linear, square, slow, fast_start, fast_end or bezier");
    if (!lua_isnoneornil(L, 4)) {
        p.tension = range(L, 4, -1, 1, "use a tension in -1..1");
        if (p.shape != "bezier" && p.tension != 0)
            return fail(L, "music.arguments", "only a bezier point has tension");
    }
    points.push_back(std::move(p));
    return 0;
}
}  // namespace

void bindCurve(lua_State* L) {
    lua_register(L, "curve", curve);
    lua_register(L, "base", base);
    const auto& target = builder(L).context.automation;
    if (!target) return;
    lua_pushnumber(L, target->minimum);
    lua_setglobal(L, "target_min");
    lua_pushnumber(L, target->maximum);
    lua_setglobal(L, "target_max");
    lua_pushlstring(L, target->unit.data(), target->unit.size());
    lua_setglobal(L, "target_unit");
}
}  // namespace supple::music::detail

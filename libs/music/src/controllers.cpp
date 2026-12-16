// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// MIDI expression in the item's source coordinates. Keep the same controller
// aliases, rounding and ramp shapes as the notation that opens in the roll.
#include <supple/notation/lanes.h>
#include <algorithm>
#include <cmath>
#include <utility>
#include "compiler.h"

namespace supple::music::detail {
namespace {
using Tick = std::int64_t;
using Kind = midi::ControlKind;
constexpr int kPPQ = 960;

void reserve(lua_State* L, std::size_t count) {
    auto& b = builder(L);
    if (b.context.automation || (!b.plan.score.events.empty() && !b.plan.score.midi))
        fail(L, "music.output",
             "write controllers with MIDI notes, in a separate score from audio or drawings");
    if (b.controlCount + count > kPartLimit)
        fail(L, "music.limit",
             "write at most 4096 MIDI controller events, including ramps and pedal lifts");
    if (b.cancelled && b.cancelled())
        fail(L, "job.cancelled", "writing the MIDI performance was cancelled");
    b.controlCount += count;
}
Tick tick(lua_State* L, double at) {
    const auto i = std::llround(at * kPPQ);
    if (at < -1e-9 || i < 0 || i >= std::llround(builder(L).context.length * kPPQ)) {
        builder(L).errorHint = "move an end point to beats - 1/960 or place the start at beat 0";
        fail(L, "music.timing",
             "place each MIDI controller at a tick inside the item, before its end");
    }
    return i;
}
int channel(lua_State* L, int index) {
    return integer(L, index, 1, 16, "give a MIDI channel from 1 to 16") - 1;
}
int seven(lua_State* L, int index) {
    return integer(L, index, 0, 127, "give a MIDI value from 0 to 127");
}
void checkDamper(lua_State* L, int ch, bool raw) {
    auto& b = builder(L);
    if (raw ? !b.pedals[ch].empty() : b.rawDamper[ch])
        fail(L, "music.arguments",
             "use either pedal spans or explicit CC64 changes on one channel");
    if (raw) b.rawDamper[ch] = true;
}

void checkOrder(lua_State* L, Tick at, int ch, int number) {
    const auto key = std::pair{at, ch};
    auto& order = builder(L).ccOrder;
    const auto it = order.find(key);
    if (it != order.end()) {
        const auto& earlier = it->second;
        const bool data = number == 6 || number == 38 || number == 96 || number == 97;
        const bool nrpn = number == 98 || number == 99;
        if ((earlier.reset && number < 121) || (earlier.selected && data) ||
            (earlier.rpn && nrpn)) {
            builder(L).errorHint =
                "place the later change at least 1/960 beat after the earlier one";
            fail(L, "music.timing",
                 "the piano roll would reorder these controller changes on one tick");
        }
    }
    if (number >= 98 && number <= 101) {
        auto& state = order[key];
        state.selected = true;
        state.rpn |= number >= 100;
    } else if (number == 121)
        order[key].reset = true;
}

int pedal(lua_State* L) {
    arity(L, 2, 3, "use pedal(beat, duration [, {channel=1, depth=127}])");
    const auto start = range(L, 1, 0, 4096, "give the start of the pedal in quarter beats");
    const auto finish = start + range(L, 2, 0, 4096, "give a positive pedal duration in beats");
    const auto first = tick(L, start);
    auto& b = builder(L);
    // Playback excludes the right edge, including when a loop starts again.
    const auto last =
        std::min<Tick>(std::llround(finish * kPPQ), std::llround(b.context.length * kPPQ) - 1);
    if (finish > b.context.length + 1e-9 || last <= first)
        return fail(L, "music.timing",
                    "leave room for separate pedal down and up ticks inside the item");
    int ch = 0, depth = 127;
    if (!lua_isnoneornil(L, 3)) {
        if (!options(L, 3, {"channel", "depth"}, "pedal options are channel and depth"))
            return fail(L, "music.arguments", "use a table of pedal options");
        if (!lua_isnil(L, 3)) ch = channel(L, 3);
        if (!lua_isnil(L, 4))
            depth =
                integer(L, 4, 64, 127, "press to a depth of 64..127, or use cc for a partial lift");
    }
    checkDamper(L, ch, false);
    checkOrder(L, first, ch, 64);
    checkOrder(L, last, ch, 64);
    auto& spans = b.pedals[ch];
    auto next = spans.lower_bound(first);
    if ((next != spans.end() && next->first < last) ||
        (next != spans.begin() && std::prev(next)->second.end > first))
        return fail(L, "music.arguments",
                    "pedal spans overlap on one channel. Join them or move a lift");
    reserve(L, 2);
    spans.emplace_hint(next, first, Builder::Pedal{last, depth});
    return 0;
}

struct Settings {
    double at = 0;
    int ch = -1;
};
Settings settings(lua_State* L, int slot) {
    Settings s;
    if (!lua_isnoneornil(L, slot)) {
        if (!options(L, slot, {"at", "channel"}, "controller options are at and channel"))
            fail(L, "music.arguments", "give controller options in a table");
        if (!lua_isnil(L, slot)) s.at = range(L, slot, -4096, 4096, "shift by at most 4096 beats");
        if (!lua_isnil(L, slot + 1)) s.ch = channel(L, slot + 1);
    }
    lua_settop(L, slot - 1);
    return s;
}
void append(lua_State* L, Tick at, Kind kind, int ch, int number, int value) {
    reserve(L, 1);
    if (kind == Kind::CC) {
        if (number == 64) checkDamper(L, ch, true);
        checkOrder(L, at, ch, number);
    }
    builder(L).controllers.push_back(
        {at, kind, static_cast<std::uint8_t>(ch), static_cast<std::uint8_t>(number), value});
}

int listSize(lua_State* L, int i, int limit, const char* hint) {
    if (!lua_istable(L, i)) return fail(L, "music.arguments", hint);
    chargeTable(L, i);
    int entries = 0;
    lua_pushnil(L);
    while (lua_next(L, i)) {
        if (!lua_isinteger(L, -2) || lua_tointeger(L, -2) < 1)
            return fail(L, "music.arguments", hint);
        if (++entries > limit) {
            if (limit == 3) return fail(L, "music.arguments", hint);
            return fail(L, "music.limit", "give at most 4096 MIDI control points");
        }
        lua_pop(L, 1);
    }
    // An outlying index leaves a hole in 1..entries. The point reader
    // checks every value in that range, including holes.
    return entries;
}
double beat(lua_State* L, int slot) {
    return range(L, slot, -4096, 4096, "give the controller time in quarter beats");
}

int cc(lua_State* L) {
    arity(L, 2, 4, "use cc(name, beat, value [, settings]) or cc(name, points [, settings])");
    int number;
    if (lua_type(L, 1) == LUA_TSTRING) {
        const auto& names = notation::ccNames();
        const auto it = names.find(name(L, 1));
        if (it == names.end())
            return fail(
                L, "music.arguments",
                "unknown MIDI controller. Use a CC number or a name such as sustain or expression");
        number = it->second;
    } else
        number = seven(L, 1);
    const bool list = lua_istable(L, 2);
    if (list && lua_gettop(L) > 3)
        return fail(L, "music.arguments", "give points and one optional table of settings");
    const auto s = settings(L, list ? 3 : 4);
    auto emit = [&](Tick at, int v) { append(L, at, Kind::CC, std::max(0, s.ch), number, v); };
    if (!list) {
        const auto at = tick(L, beat(L, 2) + s.at);
        emit(at, seven(L, 3));
        return 0;
    }
    constexpr auto hint = "give a list of {beat, value [, shape]} points without gaps";
    const int count = listSize(L, 2, kPartLimit, hint);
    Tick previous = 0;
    int value = 0;
    for (int i = 1; i <= count; ++i) {
        lua_rawgeti(L, 2, i);
        const int fields = listSize(L, 3, 3, hint);
        if (fields < 2) return fail(L, "music.arguments", hint);
        for (int j = 1; j <= fields; ++j) lua_rawgeti(L, 3, j);
        const auto at = tick(L, beat(L, 4) + s.at);
        const int v = seven(L, 5);
        const auto shape = fields == 3 ? name(L, 6) : "step";
        if (shape != "step" && shape != "lin" && shape != "slow" && shape != "fast")
            return fail(L, "music.arguments",
                        "use step, lin, slow or fast for the shape leading to a CC point");
        if (at < previous)
            return fail(L, "music.timing", "write CC points in order of increasing beat");
        if (i > 1 && shape != "step") {
            auto& b = builder(L);
            b.rampSteps += static_cast<std::size_t>((at - previous) / (kPPQ / 16));
            if (b.rampSteps > 262144)
                return fail(L, "music.limit",
                            "shorten the combined duration of CC ramps to 16384 beats");
            notation::interpolateLane(previous, value, at, v, kPPQ, shape, emit);
        }
        emit(at, v);
        previous = at;
        value = v;
        lua_settop(L, 2);
    }
    return 0;
}

void rawPoint(lua_State* L, int i, Settings s) {
    constexpr auto hint = "give a part_controls() entry with beat, kind, channel, number and value";
    if (!options(L, i, {"beat", "kind", "channel", "number", "value"}, hint))
        fail(L, "music.arguments", hint);
    const auto at = tick(L, beat(L, i) + s.at);
    const auto k = name(L, i + 1);
    Kind kind;
    if (k == "cc")
        kind = Kind::CC;
    else if (k == "program")
        kind = Kind::ProgramChange;
    else if (k == "pressure")
        kind = Kind::ChannelPressure;
    else if (k == "poly")
        kind = Kind::PolyPressure;
    else if (k == "bend")
        kind = Kind::PitchBend;
    else {
        fail(L, "music.arguments",
             "choose cc, program, pressure, poly or bend for the MIDI controller kind");
        return;
    }
    const auto ch = lua_isnil(L, i + 2) ? 0 : channel(L, i + 2);
    const bool numbered = kind == Kind::CC || kind == Kind::PolyPressure;
    const auto number = numbered || !lua_isnil(L, i + 3) ? seven(L, i + 3) : 0;
    if (!numbered && number)
        fail(L, "music.arguments", "give a number only for a CC or poly pressure");
    const auto value = kind == Kind::PitchBend
                           ? integer(L, i + 4, -8192, 8191, "give a bend in -8192..8191")
                           : seven(L, i + 4);
    append(L, at, kind, s.ch < 0 ? ch : s.ch, number, value);
}

int midiControl(lua_State* L) {
    arity(L, 1, 2, "use midi_control(entry_or_list [, {channel=1, at=0}])");
    if (!lua_istable(L, 1))
        return fail(L, "music.arguments", "give a controller or list from part_controls()");
    const auto s = settings(L, 2);
    lua_getfield(L, 1, "kind");
    const bool single = !lua_isnil(L, -1);
    lua_pop(L, 1);
    if (single)
        rawPoint(L, 1, s);
    else {
        const int count = listSize(L, 1, kPartLimit, "give controller entries without gaps");
        for (int i = 1; i <= count; ++i) {
            lua_rawgeti(L, 1, i);
            rawPoint(L, 2, s);
            lua_settop(L, 1);
        }
    }
    return 0;
}
}  // namespace

void bindControllers(lua_State* L) {
    lua_register(L, "cc", cc);
    lua_register(L, "pedal", pedal);
    lua_register(L, "midi_control", midiControl);
}

Status finishControllers(Builder& b) {
    if (!b.controlCount) return {};
    auto& seq = b.plan.score.midi;
    if (!seq || seq->notes.empty())
        return Error("music.output", "a MIDI controller needs a performance", "/source",
                     "write at least one note with note() in the same program");
    seq->controls = std::move(b.controllers);
    for (std::size_t ch = 0; ch < b.pedals.size(); ++ch) {
        for (const auto& [start, span] : b.pedals[ch]) {
            // An abutting pair always releases before the next press.
            seq->controls.push_back(
                {start, Kind::CC, static_cast<std::uint8_t>(ch), 64, span.depth});
            seq->controls.push_back({span.end, Kind::CC, static_cast<std::uint8_t>(ch), 64, 0});
        }
    }
    return {};
}
}  // namespace supple::music::detail

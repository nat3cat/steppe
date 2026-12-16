// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A part is a performance in the item's own quarter beats. The host has
// already resolved the cuts and harmony. Lua never sees a project object.
#include "compiler.h"

#include <algorithm>
#include <array>

namespace supple::music::detail {
namespace {
using Tick = std::int64_t;
using Kind = midi::ControlKind;

const char* kindName(Kind kind) {
    switch (kind) {
        case Kind::CC:
            return "cc";
        case Kind::ProgramChange:
            return "program";
        case Kind::ChannelPressure:
            return "pressure";
        case Kind::PolyPressure:
            return "poly";
        case Kind::PitchBend:
            return "bend";
    }
    return nullptr;
}

void charge(lua_State* L, std::size_t count) {
    auto& b = builder(L);
    if (++b.partReads > 256 || count > 65536 - b.partEntries)
        fail(L, "music.limit",
             "read at most 65536 part entries in 256 calls. Keep the list and reuse it");
    b.partEntries += count;
}

int missing(lua_State* L) {
    auto& b = builder(L);
    b.errorPath = "/part";
    b.errorHint =
        "choose a MIDI item as the part, or supply a fallback such as part(phrase('1: C4:w'))";
    return fail(L, "music.part", "this score needs a MIDI part");
}

// Each pair of edges is an interval with CC64 down. The last change at a
// tick wins for subsequent releases. As in the plan, a note-off precedes
// control changes on its own tick. A restrike damps a sustained key, but never shortens the
// player's original finger gate. Channels have their own dampers.
std::vector<Tick> rings(const midi::Sequence& seq) {
    std::array<std::vector<Tick>, 16> pedals;
    for (const auto& c : seq.controls) {
        if (c.kind != Kind::CC || c.number != 64) continue;
        auto& edges = pedals[c.channel];
        if ((edges.size() % 2 == 1) != (c.value >= 64)) edges.push_back(c.tick);
    }
    std::array<Tick, 16 * 128> next;
    next.fill(seq.length);
    std::vector<Tick> result(seq.notes.size());
    for (size_t i = seq.notes.size(); i > 0; --i) {
        const auto& n = seq.notes[i - 1];
        auto& hit = next[n.channel * 128 + n.pitch];
        const auto& edges = pedals[n.channel];
        const auto off = n.start + n.length;
        const auto up = std::lower_bound(edges.begin(), edges.end(), off);
        const auto stop = up == edges.end() ? seq.length : *up;
        result[i - 1] = ((up - edges.begin()) % 2 == 1)
                            ? std::max(off, std::min(hit, stop)) - n.start
                            : n.length;
        hit = n.start;
    }
    return result;
}

int part(lua_State* L) {
    arity(L, 0, 1, "use part() or part(fallback_notes)");
    auto& b = builder(L);
    if (lua_gettop(L) && !lua_istable(L, 1))
        return fail(L, "music.arguments", "give part a fallback phrase or list of notes");
    if (!b.context.part) return lua_gettop(L) ? 1 : missing(L);
    const auto& seq = *b.context.part;
    const auto& notes = seq.notes;
    charge(L, notes.size());
    const auto sustained = rings(seq);
    const auto first = b.context.tempo.barBeat(b.context.position).bar;
    const int call = line(L);
    lua_createtable(L, static_cast<int>(notes.size()), 0);
    for (size_t i = 0; i < notes.size(); ++i) {
        if (i % 128 == 0 && b.cancelled && b.cancelled())
            return fail(L, "job.cancelled", "reading the part was cancelled");
        const auto& n = notes[i];
        pushPhraseNote(
            L, n, first, static_cast<double>(n.start) / 960., static_cast<double>(n.length) / 960.,
            static_cast<double>(sustained[i]) / 960., "ch" + std::to_string(n.channel + 1), call);
        lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
    }
    return 1;
}

int partControls(lua_State* L) {
    arity(L, 0, 0, "use part_controls()");
    auto& b = builder(L);
    if (!b.context.part) return missing(L);
    const auto& controls = b.context.part->controls;
    charge(L, controls.size());
    lua_createtable(L, static_cast<int>(controls.size()), 0);
    for (size_t i = 0; i < controls.size(); ++i) {
        if (i % 128 == 0 && b.cancelled && b.cancelled())
            return fail(L, "job.cancelled", "reading the part was cancelled");
        const auto& c = controls[i];
        lua_createtable(L, 0, 5);
        lua_pushnumber(L, static_cast<double>(c.tick) / 960.);
        lua_setfield(L, -2, "beat");
        lua_pushstring(L, kindName(c.kind));
        lua_setfield(L, -2, "kind");
        lua_pushinteger(L, c.channel + 1);
        lua_setfield(L, -2, "channel");
        lua_pushinteger(L, c.number);
        lua_setfield(L, -2, "number");
        lua_pushinteger(L, c.value);
        lua_setfield(L, -2, "value");
        lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
    }
    return 1;
}
}  // namespace

// compile() is also a public C++ API. Even a caller outside the model
// must supply a bounded, chronological part before we index it by channel.
Status validatePart(const midi::Sequence& seq) {
    auto bad = []() {
        return Error("music.part", "invalid MIDI part", "/part",
                     "use a 960 PPQ performance of up to 4096 beats, 4096 notes and 4096 controls "
                     "in time order");
    };
    if (seq.ppq != 960 || seq.length < 1 || seq.length > 4096 * 960 ||
        seq.notes.size() > kPartLimit || seq.controls.size() > kPartLimit || !seq.sysex.empty())
        return bad();
    Tick last = 0;
    for (const auto& n : seq.notes) {
        if (n.start < last || n.start >= seq.length || n.length < 1 ||
            n.length > seq.length - n.start || n.channel >= 16 || n.pitch > 127 || !n.velocity ||
            n.velocity > 127 || n.offVelocity > 127)
            return bad();
        last = n.start;
    }
    last = 0;
    for (const auto& c : seq.controls) {
        const bool bend = c.kind == Kind::PitchBend;
        if (c.tick < last || c.tick >= seq.length || !kindName(c.kind) || c.channel >= 16 ||
            c.number > 127 ||
            (c.kind != Kind::CC && c.kind != Kind::PolyPressure && c.number != 0) ||
            c.value < (bend ? -8192 : 0) || c.value > (bend ? 8191 : 127))
            return bad();
        last = c.tick;
    }
    return {};
}

void bindPart(lua_State* L) {
    const auto* seq = builder(L).context.part;
    lua_register(L, "part", part);
    lua_register(L, "part_controls", partControls);
    lua_pushnumber(L, seq ? static_cast<double>(seq->length) / 960. : 0.);
    lua_setglobal(L, "part_beats");
}
}  // namespace supple::music::detail

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A part is a performance in the item's own quarter beats. The host has
// already resolved the cuts and harmony. Lua never sees a project object.
#include "compiler.h"

#include <algorithm>
#include <array>

namespace supple::music {
const char* controlKindName(midi::ControlKind kind) {
    using Kind = midi::ControlKind;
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

namespace detail {
namespace {
using Tick = std::int64_t;
using Kind = midi::ControlKind;

void charge(lua_State* L, std::size_t count) {
    auto& b = builder(L);
    if (++b.partReads > 256 || count > 65536 - b.partEntries)
        fail(L, "music.limit",
             "read at most 65536 part entries in 256 calls. Keep the list and reuse it");
    b.partEntries += count;
}

struct Span {
    Tick start, stop;
    int channel, depth;
    bool lifted = false;
};
// Preserve the depth of the press. Depth changes above the threshold
// belong to one span and are still available through part_controls().
std::vector<Span> pedalSpans(const midi::Sequence& seq) {
    std::vector<Span> spans;
    std::array<std::size_t, 16> down{};  // one-based span, 0 for pedal up
    for (const auto& c : seq.controls) {
        if (c.kind != Kind::CC || c.number != 64) continue;
        auto& index = down[c.channel];
        if (c.value >= 64 && !index) {
            spans.push_back({c.tick, seq.length, c.channel, c.value});
            index = spans.size();
        } else if (c.value < 64 && index) {
            auto& span = spans[index - 1];
            span.stop = c.tick;
            span.lifted = true;
            index = 0;
        }
    }
    std::erase_if(spans, [](const auto& span) { return span.stop <= span.start; });
    return spans;
}

int missing(lua_State* L) {
    auto& b = builder(L);
    b.errorPath = "/part";
    b.errorHint =
        "choose a MIDI item as the part, or supply a fallback such as part(phrase('1: C4:w'))";
    return fail(L, "music.part", "this score needs a MIDI part");
}

}  // namespace

// Each pair of edges is an interval with CC64 down. The last change at a
// tick wins for subsequent releases. As in the plan, a note-off precedes
// control changes on its own tick. A restrike damps a sustained key, but never shortens the
// player's original finger gate. Channels have their own dampers.
std::vector<Tick> rings(const midi::Sequence& seq) {
    std::array<std::vector<Tick>, 16> pedals;
    for (const auto& span : pedalSpans(seq)) {
        auto& edges = pedals[span.channel];
        edges.push_back(span.start);
        edges.push_back(span.stop);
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

namespace {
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

int partPedals(lua_State* L) {
    arity(L, 0, 0, "use part_pedals()");
    const auto* seq = builder(L).context.part;
    if (!seq) return missing(L);
    const auto spans = pedalSpans(*seq);
    charge(L, spans.size());
    lua_createtable(L, static_cast<int>(spans.size()), 0);
    for (std::size_t i = 0; i < spans.size(); ++i) {
        const auto& span = spans[i];
        lua_createtable(L, 0, 5);
        lua_pushnumber(L, static_cast<double>(span.start) / 960.);
        lua_setfield(L, -2, "beat");
        lua_pushnumber(L, static_cast<double>(span.stop - span.start) / 960.);
        lua_setfield(L, -2, "duration");
        lua_pushinteger(L, span.channel + 1);
        lua_setfield(L, -2, "channel");
        lua_pushinteger(L, span.depth);
        lua_setfield(L, -2, "depth");
        lua_pushboolean(L, span.lifted);
        lua_setfield(L, -2, "lifted");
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
        lua_pushstring(L, controlKindName(c.kind));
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
        if (c.tick < last || c.tick >= seq.length || !controlKindName(c.kind) || c.channel >= 16 ||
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
    lua_register(L, "part_pedals", partPedals);
    lua_pushnumber(L, seq ? static_cast<double>(seq->length) / 960. : 0.);
    lua_setglobal(L, "part_beats");
}
}  // namespace detail
}  // namespace supple::music

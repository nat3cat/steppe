// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "compiler.h"

#include <supple/json/utf8.h>
#include <supple/notation/notation.h>
#include <algorithm>
#include <bit>
#include <climits>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <tuple>
#include <vector>

namespace supple::music::detail {

// Lower a signal once, even when there are thousands of notes. Iterative,
// since a chain of expressions can be deeper than the host's C++ stack.
Builder::Lowered Builder::lower(lua_State* L, int root) {
    std::vector<int> stack{root};
    std::map<int, int> use;
    while (!stack.empty()) {
        const int id = stack.back();
        stack.pop_back();
        if (!use.emplace(id, -1).second) continue;
        if (use.size() > 1024)
            fail(L, "music.limit",
                 "use at most 1024 nodes per voice and 131072 across distinct voices");
        const auto& n = nodes[id];
        for (int child : n.inputs())
            if (child >= 0) stack.push_back(child);
    }
    // The same constructions at the same sites lower to the same voice.
    // Only a new shape counts against the expansion limit. Past that many
    // lowered nodes, a repeat is charged as work like any other native step.
    std::vector<int> shape;
    shape.reserve(use.size());
    for (const auto& [id, _] : use) shape.push_back(canon[static_cast<std::size_t>(id)]);
    lowered += use.size();
    const auto [found, novel] = shapes.try_emplace(std::move(shape), -1);
    if (novel && (expanded += use.size()) > kExpanded)
        fail(L, "music.limit",
             "use at most 1024 nodes per voice and 131072 across distinct voices");
    if (!novel && lowered > kExpanded) chargeWork(L, use.size());
    Lowered out{{}, &found->second};
    auto& result = out.voice;
    result.original = root;
    result.nodes.reserve(use.size());
    // Intern equivalent subexpressions within this voice. Two oscillators
    // with the same inputs evolve identically from note-on. Two random
    // sources must stay independent. Preserve signed zeros in constants.
    const auto key = [](const Node& n) {
        const auto bits = [](double x) { return std::bit_cast<std::uint64_t>(x); };
        return std::tuple{n.op, n.inputs(), bits(n.x), bits(n.y), bits(n.z), bits(n.w)};
    };
    std::map<decltype(key(nodes.front())), int> shared;
    for (auto& [id, local] : use) {
        auto n = nodes[id];
        if (n.a >= 0) n.a = use.at(n.a);
        if (n.b >= 0) n.b = use.at(n.b);
        if (n.c >= 0) n.c = use.at(n.c);
        if (n.d >= 0) n.d = use.at(n.d);
        if (n.op == Op::Adsr) result.release = std::max(result.release, n.w);
        if (n.op == Op::OneShot) result.minimum = std::max(result.minimum, n.x);
        if (n.op == Op::Offset) result.usesOffset = true;
        if (n.op == Op::Knob) result.knobs.set(static_cast<std::size_t>(n.x));
        if (n.op == Op::ByKey) {
            result.keys &= plan.maps[static_cast<std::size_t>(n.x)].keys;
            if (result.keys.none()) fail(L, "music.key", "these by_key maps have no key in common");
        }
        local = static_cast<int>(result.nodes.size());
        if (n.op != Op::Noise && n.op != Op::Drift) {
            const auto [it, fresh] = shared.emplace(key(n), local);
            if (!fresh) {
                local = it->second;
                continue;
            }
        }
        if (n.op == Op::OneShot && n.a >= 0) result.mappedShots.push_back(n.a);
        result.nodes.push_back(n);
    }
    result.work = workPerFrame(result.nodes);
    return out;
}

int Builder::voice(lua_State* L, int root, bool shareable) {
    if (auto it = compiled.find(root);
        it != compiled.end() &&
        (shareable || plan.voices[static_cast<std::size_t>(it->second)].original == root))
        return it->second;
    auto [result, shape] = lower(L, root);
    if (auto ok = checkVoiceDelays(plan, result); !ok) {
        // Refuse at the delay whose lanes tip the layout over: walking the
        // nodes in layout order, the first component node after which the
        // lanes so far are refused. Without a line there, the refusal is at
        // the call that builds the voice. Path /source, like other score errors.
        int at = 0;
        std::vector<double> seconds;
        for (const auto& n : result.nodes) {
            if (n.op != Op::Component) continue;
            const auto& delays = plan.components[static_cast<std::size_t>(n.x)].delays;
            if (delays.empty()) continue;
            seconds.insert(seconds.end(), delays.begin(), delays.end());
            if (!checkDelayLayout(seconds).ok()) {
                at = n.line;
                break;
            }
        }
        return fail(L, Error(ok.error()).at("/source").withLoc({at > 0 ? at : line(L), 1}));
    }
    // Every root keeps a voice of its own while the kept voices fit the
    // expansion limit, exactly as before reuse. Beyond it, a root of a
    // repeated shape plays the voice of the first such root. Its noise is
    // seeded by each event, so sharing changes no sample.
    int index = -1;
    if (shareable && *shape >= 0 && stored + result.nodes.size() > kExpanded) {
        index = *shape;
    } else {
        stored += result.nodes.size();
        plan.voices.push_back(std::move(result));
        voiceShapes.push_back(shape);
        index = static_cast<int>(plan.voices.size()) - 1;
        if (shareable && *shape < 0) *shape = index;
    }
    return compiled[root] = index;
}

int integer(lua_State* L, int index, int lo, int hi, const char* hint) {
    const double n = range(L, index, lo, hi, hint);
    if (n != std::floor(n)) argumentError(L, index, hint);
    return static_cast<int>(n);
}
int pitch(lua_State* L, int index) {
    if (lua_type(L, index) == LUA_TSTRING) {
        if (auto v = notation::parsePitch(name(L, index))) return *v;
        return argumentError(L, index, "expected a pitch such as 'C4', 'Eb3' or 'F#5'");
    }
    return integer(L, index, 0, 127, "expected a MIDI pitch in 0..127");
}
double tunedPitch(lua_State* L, int index) {
    if (lua_type(L, index) == LUA_TNUMBER)
        return range(L, index, 0, 127, "expected 0..127 semitones");
    return pitch(L, index);
}
namespace {
int midiPitch(lua_State* L) {
    arity(L, 1, 1, "use midi('C4')");
    lua_pushinteger(L, pitch(L, 1));
    return 1;
}
int hz(lua_State* L) {
    arity(L, 1, 1, "use hz('C4') or hz(60)");
    lua_pushnumber(L, 440 * std::exp2((tunedPitch(L, 1) - 69) / 12.));
    return 1;
}
int random(lua_State* L) {
    arity(L, 0, 2, "use rand(), rand(max) or rand(min,max)");
    const auto count = lua_gettop(L);
    const double lo = count == 2 ? number(L, 1) : 0, hi = count ? number(L, count) : 1;
    if (lo > hi) return fail(L, "music.arguments", "rand needs min <= max");
    lua_pushnumber(L, std::lerp(lo, hi, randomUnit(builder(L).random)));
    return 1;
}
int beatOfBar(lua_State* L) {
    arity(L, 1, 1, "use bar(1) for the item start");
    const auto& c = builder(L).context;
    const int first = c.tempo.barBeat(c.position).bar;
    const int relative = integer(L, 1, 1, 65536, "use a 1-based bar number up to 65536");
    if (first > INT_MAX - relative)
        return fail(L, "music.arguments", "position exceeds the bar range");
    // As in notation, bar one starts at the item, even for a pickup.
    lua_pushnumber(L, c.tempo.beatOfBar(first + relative - 1) - c.tempo.beatOfBar(first));
    return 1;
}
double beat(lua_State* L, int index) {
    return range(L, index, 0, 4096, "use an item-relative beat in 0..4096");
}
int songBar(lua_State* L) {
    arity(L, 1, 1, "use song_bar(beat) for the project bar and quarter beats since its start");
    const auto& c = builder(L).context;
    const auto p = c.tempo.barBeat(c.position + beat(L, 1));
    lua_pushinteger(L, p.bar);
    lua_pushnumber(L, p.quarters);
    return 2;
}
int seconds(lua_State* L) {
    arity(L, 1, 2, "use seconds(beats [, starting_beat])");
    const double start = lua_gettop(L) == 2 ? beat(L, 2) : 0;
    lua_pushnumber(L, builder(L).seconds(start + beat(L, 1)) - builder(L).seconds(start));
    return 1;
}
int beatAt(lua_State* L) {
    arity(L, 1, 2, "use beat_at(seconds [, starting_beat])");
    const auto& c = builder(L).context;
    const double start = lua_isnoneornil(L, 2) ? 0 : beat(L, 2);
    const double time = range(L, 1, 0, 86400, "use 0..86400 elapsed seconds");
    const double origin = c.tempo.secondsAt(c.position + start);
    lua_pushnumber(L, std::max(start, c.tempo.beatAt(origin + time) - c.position));
    return 1;
}
int bpm(lua_State* L) {
    arity(L, 0, 1, "use bpm([beat])");
    const auto& c = builder(L).context;
    lua_pushnumber(L, c.tempo.bpmAt(c.position + (lua_gettop(L) ? beat(L, 1) : 0)));
    return 1;
}
int pushPitches(lua_State* L, const std::vector<int>& pitches) {
    lua_createtable(L, static_cast<int>(pitches.size()), 0);
    int i = 1;
    for (int p : pitches) {
        lua_pushinteger(L, p);
        lua_rawseti(L, -2, i++);
    }
    return 1;
}
int chord(lua_State* L) {
    const bool contextual = lua_toboolean(L, lua_upvalueindex(1));
    arity(L, 1, 2, contextual ? "use chord_at(beat [, octave])" : "use chord('Dm9' [, octave])");
    const int octave = lua_gettop(L) > 1 ? integer(L, 2, -1, 9, "octave must be -1..9") : 4;
    harmony::Chord symbol;
    if (contextual) {
        const auto& c = builder(L).context;
        const double pos = c.position + beat(L, 1);
        auto active = c.placeAt ? c.placeAt(pos).chord : std::nullopt;
        if (!active) {
            lua_pushnil(L);
            return 1;
        }
        symbol = *active;
    } else {
        auto parsed = harmony::parseChord(name(L, 1));
        if (!parsed) return fail(L, "music.chord", parsed.error().message.c_str());
        symbol = *parsed;
    }
    auto pitches = harmony::chordPitches(symbol, octave);
    if (!pitches) return fail(L, "music.chord", pitches.error().message.c_str());
    return pushPitches(L, *pitches);
}
int scale(lua_State* L) {
    const bool contextual = lua_toboolean(L, lua_upvalueindex(1));
    int root = 0;
    harmony::Scale mode = harmony::Scale::Major;
    if (contextual) {
        arity(L, 1, 2, "use scale_at(beat [, octave])");
        const auto& c = builder(L).context;
        const double pos = c.position + beat(L, 1);
        auto key = c.placeAt ? c.placeAt(pos).key : std::nullopt;
        if (!key) {
            lua_pushnil(L);
            return 1;
        }
        const int octave = lua_gettop(L) > 1 ? integer(L, 2, -1, 9, "octave must be -1..9") : 4;
        root = (octave + 1) * 12 + harmony::pitchClassNumber(key->tonic);
        mode = key->scale;
    } else {
        arity(L, 2, 2, "use scale('C4','minor')");
        root = pitch(L, 1);
        auto parsed = harmony::parseScale(name(L, 2));
        if (!parsed)
            return fail(L, "music.scale", "unknown scale; try major, minor, dorian or blues");
        mode = *parsed;
    }
    std::vector<int> pitches;
    for (int interval : harmony::scaleIntervals(mode)) {
        if (root + interval > 127)
            return fail(L, "music.scale", "pitches exceed MIDI 127; use a lower root");
        pitches.push_back(root + interval);
    }
    return pushPitches(L, pitches);
}

int byKey(lua_State* L) {
    arity(L, 1, 2, "use by_key({C2=0, [38]=0.25} [, fallback])");
    if (!lua_istable(L, 1))
        return fail(L, "music.arguments", "by_key needs a table indexed by note name or MIDI key");
    auto& maps = builder(L).plan.maps;
    if (++builder(L).keyMaps > 32)
        return fail(L, "music.limit", "use at most 32 by_key maps, declared outside note loops");
    KeyMap mapping;
    const bool fallback = !lua_isnoneornil(L, 2);
    if (fallback) mapping.values.fill(number(L, 2));
    chargeTable(L, 1);
    lua_pushnil(L);
    while (lua_next(L, 1)) {
        const int key = pitch(L, lua_gettop(L) - 1);
        if (mapping.keys.test(key))
            return fail(L, "music.key", "two by_key entries name the same MIDI key");
        mapping.keys.set(key);
        mapping.values[key] = number(L, lua_gettop(L));
        lua_pop(L, 1);
    }
    if (mapping.keys.none())
        return fail(L, "music.key", "give by_key at least one pitch and value");
    if (fallback) mapping.keys.set();
    // Freeze the table now. Equal maps can share a node, even if the author
    // used different spellings for a key. Preserve the sign of numeric zero.
    auto found = std::find_if(maps.begin(), maps.end(), [&](const auto& m) {
        return m.keys == mapping.keys &&
               std::equal(m.values.begin(), m.values.end(), mapping.values.begin(),
                          [](double left, double right) {
                              return std::bit_cast<std::uint64_t>(left) ==
                                     std::bit_cast<std::uint64_t>(right);
                          });
    });
    const auto index = found - maps.begin();
    if (found == maps.end()) maps.push_back(std::move(mapping));
    return pushSignal(L, node(L, {Op::ByKey, -1, -1, static_cast<double>(index)}));
}

int oneShot(lua_State* L) {
    arity(L, 1, 1, "use oneshot(seconds)");
    if (lua_type(L, 1) == LUA_TUSERDATA) {
        const int id = signal(L, 1);
        const auto& b = builder(L);
        if (b.nodes[id].op != Op::ByKey)
            return fail(L, "music.key", "give oneshot a fixed length or a by_key map of seconds");
        const auto& map = b.plan.maps[static_cast<std::size_t>(b.nodes[id].x)];
        for (int key = 0; key < 128; ++key) {
            if (map.keys.test(key) && (map.values[key] < .002 || map.values[key] > 30)) {
                const auto why = "oneshot length on MIDI key " + std::to_string(key) +
                                 " must be .002..30 seconds";
                return fail(L, "music.key", why.c_str());
            }
        }
        return pushSignal(L, node(L, {Op::OneShot, id}));
    }
    const auto seconds = range(L, 1, .002, 30., "oneshot length must be .002..30 seconds");
    return pushSignal(L, node(L, {Op::OneShot, -1, -1, seconds}));
}

int instrument(lua_State* L) {
    arity(L, 2, 3, "use instrument(name, signal [, settings])");
    auto& b = builder(L);
    const auto label = name(L, 1);
    const int root = signal(L, 2);
    if (b.plan.instruments.size() >= 32)
        return fail(L, "music.limit", "use at most 32 named instruments");
    if (b.plan.instruments.contains(label))
        return fail(L, "music.instrument", "give each instrument one distinct name");
    if (const auto it = b.labels.find(root); it != b.labels.end())
        return fail(L, Error("music.instrument",
                             "this signal already belongs to '" + it->second + "'", "/source",
                             "use that instrument or give '" + label +
                                 "' a separate signal, e.g. sound * 1")
                           .withLoc({line(L), 1}));
    // Beyond the node limit a construction can stand for an earlier one.
    // Naming it would also name that earlier signal.
    if (b.repeated[static_cast<std::size_t>(root)])
        return fail(L, Error("music.instrument",
                             "this signal repeats an earlier expression beyond 32768 signal nodes",
                             "/source", "build the instrument's signal once, before the note loop")
                           .withLoc({line(L), 1}));
    const int id = b.voice(L, root, false);
    b.plan.instruments.emplace(label, id);
    const auto& voice = b.plan.voices[id];
    Keyboard keys;
    keys.voices = voice.keys.all() ? 8 : 16;
    if (lua_gettop(L) == 3) {
        const char* help =
            "use instrument(name, signal, {gain, voices, dynamics, articulation, words})";
        if (!options(L, 3, {"gain", "voices", "dynamics", "articulation", "words"}, help))
            return fail(L, "music.arguments", help);
        if (!lua_isnil(L, 3)) keys.gain = range(L, 3, 0, 1, "keyboard gain must be 0..1");
        if (!lua_isnil(L, 4)) keys.voices = integer(L, 4, 1, 64, "voices must be 1..64");
        if ((!lua_isnil(L, 5) || !lua_isnil(L, 6)) &&
            std::none_of(voice.nodes.begin(), voice.nodes.end(),
                         [](const Node& n) { return n.op == Op::Velocity; }))
            return fail(L, "music.instrument",
                        "dynamics and articulation need velocity in the voice");
        if (!lua_isnil(L, 5)) {
            const auto mode = name(L, 5);
            if (mode == "level")
                keys.dynamics = Keyboard::Dynamics::Level;
            else if (mode == "articulation")
                keys.dynamics = Keyboard::Dynamics::Articulation;
            else if (mode != "both")
                return fail(L, "music.instrument",
                            "choose dynamics 'both', 'level' or 'articulation'");
        }
        if (!lua_isnil(L, 6)) keys.articulation = range(L, 6, 0, 1, "articulation must be 0..1");
        if (!lua_isnil(L, 7)) readWords(L, 7, root, label);
    }
    keys.pressure = std::any_of(voice.nodes.begin(), voice.nodes.end(),
                                [](const Node& n) { return n.op == Op::Pressure; });
    b.plan.score.keyboards.emplace(label, keys);
    b.plan.score.instrumentNodes.emplace(label, voice.work);
    if (std::any_of(voice.nodes.begin(), voice.nodes.end(),
                    [](const Node& n) { return n.op == Op::Sample; }))
        b.plan.score.instrumentMaterial.push_back(label);
    if (!voice.keys.all()) {
        auto& pads = b.plan.score.instrumentKeys[label];
        for (int i = 0; i < 128; ++i)
            if (voice.keys.test(i)) pads.push_back(i);
    }
    b.labels.emplace(root, label);
    // Neither its node nor its voice stands in for another signal.
    b.forget(root);
    if (auto* shape = b.voiceShapes[static_cast<std::size_t>(id)]; *shape == id) *shape = -1;
    b.plan.score.instruments.push_back(label);
    return pushSignal(L, root);
}

}  // namespace

// Unpack the optional table into the same slots as positional arguments.
// Reading in declaration order also makes errors independent of Lua's
// table traversal order. Reject misspellings instead of dropping a value.
bool options(lua_State* L, int slot, std::initializer_list<const char*> fields,
             const char* example) {
    // A table after positional values is the same mistake as values after it.
    const auto mixed = [&] {
        builder(L).errorHint = example;
        fail(L, "music.arguments", "use one options table or positional values, never both");
    };
    if (!lua_istable(L, slot)) {
        for (int i = slot + 1; i <= lua_gettop(L); ++i)
            if (lua_istable(L, i)) mixed();
        return false;
    }
    if (lua_gettop(L) != slot) mixed();
    chargeTable(L, slot);
    lua_pushnil(L);
    while (lua_next(L, slot)) {
        if (lua_type(L, -2) != LUA_TSTRING) fail(L, "music.arguments", example);
        std::size_t n = 0;
        const char* key = lua_tolstring(L, -2, &n);
        const std::string_view name{key, n};
        if (std::find(fields.begin(), fields.end(), name) == fields.end()) {
            // Spell out the typo when it is safe to show as an identifier.
            if (n && n <= 64 &&
                name.find_first_not_of(
                    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_") == name.npos)
                fail(L, "music.arguments",
                     ("unknown option '" + std::string(name) + "'. " + example).c_str());
            fail(L, "music.arguments", example);
        }
        lua_pop(L, 1);
    }
    luaL_checkstack(L, static_cast<int>(fields.size()) + 2, "reading options");
    for (const auto* field : fields) lua_getfield(L, slot, field);
    lua_remove(L, slot);
    // Mark this call's stack so argument errors can name the option.
    auto& o = builder(L).options;
    o.fields.assign(fields.begin(), fields.end());
    o.slot = slot;
    o.example = example;
    o.marker = lua_gettop(L) + 1;
    lua_pushlightuserdata(L, &o);
    lua_pushinteger(L, static_cast<lua_Integer>(++o.serial));
    return true;
}

std::vector<Turn> readTurns(lua_State* L, int slot, int root) {
    auto turns = parseTurns(L, slot, root);
    if (!turns) fail(L, std::move(turns).error().withLoc({line(L), 1}));
    return std::move(*turns);
}

Result<std::vector<Turn>> parseTurns(lua_State* L, int slot, int root) {
    std::vector<Turn> turns;
    if (lua_isnoneornil(L, slot)) return turns;
    if (!lua_istable(L, slot))
        return Error("music.turn", "expected a table of knob names and amounts", "/source",
                     "use a table such as {Scoop=-1}");
    chargeTable(L, slot);
    auto& b = builder(L);
    const auto& controls = b.plan.score.controls;
    const int voice = b.voice(L, root);
    const auto& knobs = b.plan.voices[voice].knobs;
    // Lua visits hash keys in an unspecified order. Validate types before
    // resolving names, keeping the table on the stack for the string views.
    std::map<std::string_view, double> requested;
    std::size_t count = 0;
    bool malformed = false;
    lua_pushnil(L);
    while (lua_next(L, slot)) {
        if (++count > midi::kMaxTurns)
            return Error("music.turn", "more than eight knobs in one set of turns", "/source",
                         "turn at most eight knobs together");
        if (lua_type(L, -2) != LUA_TSTRING || lua_type(L, -1) != LUA_TNUMBER ||
            !std::isfinite(lua_tonumber(L, -1))) {
            malformed = true;
        } else {
            std::size_t bytes = 0;
            const auto* key = lua_tolstring(L, -2, &bytes);
            std::string_view label{key, bytes};
            if (label.empty() || label.size() > 64 || label.find('\0') != label.npos ||
                json::firstInvalidUtf8(label) != label.npos)
                malformed = true;
            else
                requested.emplace(label, lua_tonumber(L, -1));
        }
        lua_pop(L, 1);
    }
    if (malformed)
        return Error("music.turn", "each turn needs a valid knob name and a finite amount",
                     "/source", "use the exact knob name and a number, e.g. {Scoop=-1}");
    for (const auto& [label, amount] : requested) {
        const auto it = std::find_if(controls.begin(), controls.end(),
                                     [&](const Control& c) { return c.name == label; });
        const auto index = static_cast<std::size_t>(it - controls.begin());
        if (it == controls.end() || !knobs.test(index))
            return Error("music.turn", "this voice has no knob named '" + std::string(label) + "'",
                         "/source", "use the exact name of a knob connected to this voice");
        const double raw = it->value + amount;
        const double value = std::clamp(raw, it->minimum, it->maximum);
        // A decimal sum like .1+.2 can lie one ulp beyond a written .3.
        // Clamp the actual value exactly but don't flag that as a lost gesture.
        const double tolerance = 4 * std::numeric_limits<double>::epsilon() *
                                 std::max({std::abs(it->value), std::abs(amount), std::abs(value)});
        turns.push_back({index, it->value, amount, value, std::abs(raw - value) > tolerance});
    }
    // Lua's hash iteration order is not part of the score.
    std::sort(turns.begin(), turns.end(),
              [](const Turn& lhs, const Turn& rhs) { return lhs.control < rhs.control; });
    return turns;
}

namespace {
int schedule(lua_State* L) {
    const int mode = static_cast<int>(lua_tointeger(L, lua_upvalueindex(1)));
    const bool midi = mode == 2, pitched = mode != 0;
    if (pitched && lua_istable(L, midi ? 1 : 2)) return schedulePhrase(L, midi);
    if (midi)
        arity(L, 3, 5, "use note(beat, pitch, beats [, velocity_1_127, channel_1_16])");
    else if (pitched)
        arity(L, 4, 8, "use play(signal, beat, pitch, beats [, gain, pan, velocity, send])");
    else
        arity(L, 3, 7, "use emit(signal, beat, beats [, gain, pan, velocity, send])");
    auto supplied = [&](int arg) { return !lua_isnoneornil(L, arg); };
    const int i = midi ? 1 : 2;
    const double at = beat(L, i);
    const double semitones = midi ? pitch(L, i + 1) : pitched ? tunedPitch(L, i + 1) : 69.;
    const int key = static_cast<int>(std::round(semitones));
    const int j = i + (pitched ? 2 : 1);
    bool named = false;
    if (midi)
        options(L, j + 1, {"velocity", "channel"}, "note options are velocity and channel");
    else
        named =
            options(L, j + 1, {"gain", "pan", "velocity", "send", "offset", "turn", "word"},
                    "play and emit options are gain, pan, velocity, send, offset, turn and word");
    Event event{at, beat(L, j), key, .25, 0, 1, line(L), {}, 0, 0};
    event.cents = (semitones - key) * 100;
    if (midi) {
        event.velocity =
            (supplied(j + 1) ? integer(L, j + 1, 1, 127, "velocity must be 1..127") : 96) / 127.;
        const int channel =
            supplied(j + 2) ? integer(L, j + 2, 1, 16, "MIDI channel must be 1..16") : 1;
        return addEvent(L, std::move(event), -1, channel);
    }
    const int root = signal(L, 1);
    if (supplied(j + 1)) event.gain = range(L, j + 1, 0, 4, "gain must be 0..4");
    if (supplied(j + 2)) event.pan = range(L, j + 2, -1, 1, "pan must be -1..1");
    if (supplied(j + 3)) event.velocity = range(L, j + 3, 0, 1, "velocity must be 0..1");
    if (supplied(j + 4)) event.send = range(L, j + 4, 0, 1, "effect send must be 0..1");
    if (named && supplied(j + 5))
        event.offset = range(L, j + 5, 0, 86400, "offset must be 0..86400 seconds");
    if (named) {
        event.turns = readTurns(L, j + 6, root);
        event.word = readWord(L, j + 7, {event.line, 1});
    }
    return addEvent(L, std::move(event), root, 0, pitched);
}
}  // namespace

int addEvent(lua_State* L, Event event, int root, int channel, bool pitched, int wordColumn) {
    const bool midi = channel != 0;
    auto& b = builder(L);
    auto& score = b.plan.score;
    if ((!midi && b.controlCount) || (!score.events.empty() && midi != score.midi.has_value()))
        return fail(L, "music.output", "use a separate program for MIDI notes and audio signals");
    if (score.events.size() >= 16384)
        return fail(L, "music.limit", "use at most 16384 events per item");
    const auto at = event.beat, end = at + event.duration;
    const int key = event.pitch;
    if (at < 0 || event.duration <= 0 || end > b.context.length + 1e-9)
        return fail(
            L,
            Error("music.timing",
                  "note at beat " + std::to_string(at) + " ends at " + std::to_string(end) +
                      " in a " + std::to_string(b.context.length) + " beat item",
                  "/source", "give each note a positive length and fit it inside the item's beats")
                .withLoc({event.line, 1}));
    const auto first = b.frame(at), off = b.frame(end);
    event.start = first;
    if (!midi && off <= first)
        return fail(L, Error("music.timing", "event rounds to zero frames", "/source",
                             "increase its length")
                           .withLoc({event.line, 1}));
    int voice = 0;
    if (midi) {
        const auto velocity = std::llround(event.velocity * 127);
        if (!score.midi) {
            score.midi.emplace();
            score.midi->length = std::llround(b.context.length * score.midi->ppq);
            // Preview only. No instrument is added to the target track.
            const int f = node(L, {Op::Pitch});
            const int tone = node(L, {Op::Sine, f});
            const int env = node(L, {Op::Adsr, -1, -1, .004, .18, .32, .05});
            b.midiVoice = b.voice(L, node(L, {Op::Mul, tone, env}));
        }
        const auto startTick = std::llround(at * score.midi->ppq);
        const auto noteTicks = std::llround(end * score.midi->ppq) - startTick;
        if (noteTicks <= 0 || startTick + noteTicks > score.midi->length)
            return fail(L, Error("music.timing", "note does not fit at 960 PPQ", "/source",
                                 "check timing and duration")
                               .withLoc({event.line, 1}));
        score.midi->notes.push_back({startTick, noteTicks, static_cast<std::uint8_t>(channel - 1),
                                     static_cast<std::uint8_t>(key),
                                     static_cast<std::uint8_t>(velocity),
                                     static_cast<std::uint8_t>(event.releaseVelocity)});
        event.channel = channel;
        event.gain = .17 * event.velocity;
        voice = b.midiVoice;
    } else {
        voice = b.voice(L, root);
        if (auto it = b.labels.find(root); it != b.labels.end()) event.instrument = it->second;
        if (!event.word.empty()) {
            if (auto ok = applyWord(score, event, "/source"); !ok)
                return fail(L, std::move(ok).error().withLoc({event.line, wordColumn}));
        }
        if (event.send != 1) b.plan.separateSend = true;
        if (event.offset != 0 && !b.plan.voices[voice].usesOffset)
            return fail(L, Error("music.offset", "the voice does not use offset", "/source",
                                 "try sample(offset + t)")
                               .withLoc({event.line, 1}));
    }
    const auto& graph = b.plan.voices[voice];
    if (!pitched && !graph.keys.all())
        return fail(L, "music.key", "use play with an explicit key for a mapped voice");
    if (!graph.keys.test(key)) {
        const auto message =
            "MIDI key " + std::to_string(key) + " is not in this voice's by_key map";
        return fail(L, Error("music.key", message, "/source",
                             "choose one of the mapped keys or give by_key a fallback")
                           .withLoc({event.line, 1}));
    }
    const auto release = off + time::samplesAt(graph.release, score.sampleRate);
    const auto shot = first + time::samplesAt(graph.sustainFor(key, b.plan.maps), score.sampleRate);
    event.end = std::min(score.frames, std::max(release, shot));

    b.plan.unison.push_back(b.unisons[{first, key}]++);
    b.plan.eventVoice.push_back(voice);
    b.plan.noteOff.push_back(off);
    score.events.push_back(std::move(event));
    return 0;
}
namespace {
int master(lua_State* L) {
    arity(L, 1, 1, "use master(linear_gain)");
    auto& p = builder(L).plan;
    p.score.master = range(L, 1, 0, 4, "master gain must be 0..4");
    p.masterSet = true;
    return 0;
}
int echo(lua_State* L) {
    arity(L, 3, 3, "use echo(seconds, feedback, wet)");
    auto& p = builder(L).plan;
    p.echoTime = range(L, 1, .001, 8, "echo time must be .001..8 seconds");
    p.echoFeedback = range(L, 2, -.99, .99, "feedback must be -.99.. .99");
    p.echoWet = range(L, 3, 0, 1, "wet must be 0..1");
    return 0;
}
int room(lua_State* L) {
    arity(L, 2, 2, "use room(seconds, wet)");
    auto& p = builder(L).plan;
    p.roomTime = range(L, 1, .05, 30, "room decay must be .05..30 seconds");
    p.roomWet = range(L, 2, 0, 1, "wet must be 0..1");
    return 0;
}
}  // namespace

void bindScore(lua_State* L) {
    bindControllers(L);
    lua_register(L, "midi", midiPitch);
    lua_register(L, "hz", hz);
    lua_register(L, "rand", random);
    lua_register(L, "seconds", seconds);
    lua_register(L, "beat_at", beatAt);
    lua_register(L, "bar", beatOfBar);
    lua_register(L, "song_bar", songBar);
    lua_register(L, "phrase", phrase);
    lua_register(L, "bpm", bpm);
    lua_register(L, "by_key", byKey);
    lua_register(L, "oneshot", oneShot);
    lua_register(L, "instrument", instrument);
    lua_register(L, "master", master);
    lua_register(L, "echo", echo);
    lua_register(L, "room", room);
    for (bool active : {false, true}) {
        lua_pushboolean(L, active);
        lua_pushcclosure(L, chord, 1);
        lua_setglobal(L, active ? "chord_at" : "chord");
        lua_pushboolean(L, active);
        lua_pushcclosure(L, scale, 1);
        lua_setglobal(L, active ? "scale_at" : "scale");
    }
    int mode = 0;
    for (const char* op : {"emit", "play", "note"}) {
        lua_pushinteger(L, mode++);
        lua_pushcclosure(L, schedule, 1);
        lua_setglobal(L, op);
    }
    const auto& c = builder(L).context;
    lua_pushnumber(L, c.length);
    lua_setglobal(L, "beats");
    lua_pushnumber(L, c.sampleRate);
    lua_setglobal(L, "sample_rate");
    lua_pushinteger(L, c.seed);
    lua_setglobal(L, "seed");
}
}  // namespace supple::music::detail

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "compiler.h"

#include <supple/notation/notation.h>
#include <algorithm>
#include <bit>
#include <climits>
#include <cmath>
#include <tuple>

namespace supple::music::detail {

// Lower a signal once, even when there are thousands of notes. Iterative,
// since a chain of expressions can be deeper than the host's C++ stack.
int Builder::voice(lua_State* L, int root) {
    if (auto it = compiled.find(root); it != compiled.end()) return it->second;
    std::vector<int> stack{root};
    std::map<int, int> use;
    while (!stack.empty()) {
        const int id = stack.back();
        stack.pop_back();
        if (!use.emplace(id, -1).second) continue;
        if (use.size() > 1024 || ++expanded > 131072)
            return fail(L, "music.limit",
                        "use at most 1024 nodes per voice and 131072 across distinct voices");
        const auto& n = nodes[id];
        if (n.a >= 0) stack.push_back(n.a);
        if (n.b >= 0) stack.push_back(n.b);
        if (n.c >= 0) stack.push_back(n.c);
    }
    auto& result = plan.voices.emplace_back();
    result.nodes.reserve(use.size());
    // Intern equivalent subexpressions within this voice. Two oscillators
    // with the same inputs evolve identically from note-on. Two random
    // sources must stay independent. Preserve signed zeros in constants.
    const auto key = [](const Node& n) {
        const auto bits = [](double x) { return std::bit_cast<std::uint64_t>(x); };
        return std::tuple{n.op, n.a, n.b, n.c, bits(n.x), bits(n.y), bits(n.z), bits(n.w)};
    };
    std::map<decltype(key(nodes.front())), int> shared;
    for (auto& [id, local] : use) {
        auto n = nodes[id];
        if (n.a >= 0) n.a = use.at(n.a);
        if (n.b >= 0) n.b = use.at(n.b);
        if (n.c >= 0) n.c = use.at(n.c);
        if (n.op == Op::Adsr) result.release = std::max(result.release, n.w);
        local = static_cast<int>(result.nodes.size());
        if (n.op != Op::Noise && n.op != Op::Drift) {
            const auto [it, fresh] = shared.emplace(key(n), local);
            if (!fresh) {
                local = it->second;
                continue;
            }
        }
        result.nodes.push_back(n);
    }
    return compiled[root] = static_cast<int>(plan.voices.size()) - 1;
}

namespace {
int integer(lua_State* L, int index, int lo, int hi, const char* hint) {
    const double n = range(L, index, lo, hi, hint);
    if (n != std::floor(n)) luaL_argerror(L, index, hint);
    return static_cast<int>(n);
}
int pitch(lua_State* L, int index) {
    if (lua_type(L, index) == LUA_TSTRING) {
        if (auto v = notation::parsePitch(name(L, index))) return *v;
        return luaL_argerror(L, index, "expected a pitch such as 'C4', 'Eb3' or 'F#5'");
    }
    return integer(L, index, 0, 127, "expected a MIDI pitch in 0..127");
}
double tunedPitch(lua_State* L, int index) {
    if (lua_type(L, index) == LUA_TNUMBER)
        return range(L, index, 0, 127, "expected 0..127 semitones");
    return pitch(L, index);
}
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

int instrument(lua_State* L) {
    arity(L, 2, 2, "use instrument(name, signal)");
    auto& b = builder(L);
    const auto label = name(L, 1);
    const int root = signal(L, 2);
    if (b.plan.instruments.size() >= 32)
        return fail(L, "music.limit", "use at most 32 named instruments");
    if (b.plan.instruments.contains(label) || b.labels.contains(root))
        return fail(L, "music.instrument", "give each instrument one distinct name");
    const int id = b.voice(L, root);
    b.plan.instruments.emplace(label, id);
    b.plan.score.instrumentNodes.emplace(label, b.plan.voices[id].nodes.size());
    b.labels.emplace(root, label);
    b.plan.score.instruments.push_back(label);
    return pushSignal(L, root);
}

int schedule(lua_State* L) {
    const int mode = static_cast<int>(lua_tointeger(L, lua_upvalueindex(1)));
    const bool midi = mode == 2, pitched = mode != 0;
    if (midi)
        arity(L, 3, 5, "use note(beat, pitch, beats [, velocity_1_127, channel_1_16])");
    else if (pitched)
        arity(L, 4, 8, "use play(signal, beat, pitch, beats [, gain, pan, velocity, send])");
    else
        arity(L, 3, 7, "use emit(signal, beat, beats [, gain, pan, velocity, send])");
    auto& b = builder(L);
    auto& score = b.plan.score;
    if (!score.events.empty() && midi != score.midi.has_value())
        return fail(L, "music.output", "use a separate program for MIDI notes and audio signals");
    if (score.events.size() >= 16384)
        return fail(L, "music.limit", "use at most 16384 events per item");
    auto supplied = [&](int arg) { return !lua_isnoneornil(L, arg); };
    const int i = midi ? 1 : 2;
    const double at = beat(L, i);
    const double semitones = midi ? pitch(L, i + 1) : pitched ? tunedPitch(L, i + 1) : 69.;
    const int key = static_cast<int>(std::round(semitones));
    const int j = i + (pitched ? 2 : 1);
    const double duration = beat(L, j);
    const double end = at + duration;
    if (duration <= 0 || end > b.context.length + 1e-9)
        return fail(L, "music.timing",
                    "give each note a positive length and fit it inside the item's beats");
    const auto first = b.frame(at), off = b.frame(end);
    if (!midi && off <= first)
        return fail(L, "music.timing", "event rounds to zero frames; increase its length");
    Event event{at, duration, key, 1, 0, 1, line(L), {}, first, off};
    event.cents = (semitones - key) * 100;
    int voice = 0;
    if (midi) {
        const int velocity =
            supplied(j + 1) ? integer(L, j + 1, 1, 127, "velocity must be 1..127") : 96;
        const int channel =
            supplied(j + 2) ? integer(L, j + 2, 1, 16, "MIDI channel must be 1..16") : 1;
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
            return fail(L, "music.timing",
                        "note does not fit at 960 PPQ; check timing and duration");
        score.midi->notes.push_back({startTick, noteTicks, static_cast<std::uint8_t>(channel - 1),
                                     static_cast<std::uint8_t>(key),
                                     static_cast<std::uint8_t>(velocity), 0});
        event.velocity = velocity / 127.;
        event.gain = .17 * event.velocity;
        voice = b.midiVoice;
    } else {
        const int root = signal(L, 1);
        voice = b.voice(L, root);
        if (auto it = b.labels.find(root); it != b.labels.end()) event.instrument = it->second;
        event.gain = supplied(j + 1) ? range(L, j + 1, 0, 4, "gain must be 0..4") : .25;
        event.pan = supplied(j + 2) ? range(L, j + 2, -1, 1, "pan must be -1..1") : 0;
        event.velocity = supplied(j + 3) ? range(L, j + 3, 0, 1, "velocity must be 0..1") : 1;
        if (supplied(j + 4)) event.send = range(L, j + 4, 0, 1, "effect send must be 0..1");
        if (event.send != 1) b.plan.separateSend = true;
    }
    const auto& graph = b.plan.voices[voice];
    event.end = std::min(score.frames, off + time::samplesAt(graph.release, score.sampleRate));

    b.plan.unison.push_back(b.unisons[{first, key}]++);
    b.plan.eventVoice.push_back(voice);
    b.plan.noteOff.push_back(off);
    score.events.push_back(std::move(event));
    return 0;
}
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
    lua_register(L, "midi", midiPitch);
    lua_register(L, "hz", hz);
    lua_register(L, "rand", random);
    lua_register(L, "seconds", seconds);
    lua_register(L, "beat_at", beatAt);
    lua_register(L, "bar", beatOfBar);
    lua_register(L, "bpm", bpm);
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

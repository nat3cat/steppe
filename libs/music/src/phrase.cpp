// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// An embedded phrase uses the same notation compiler as the piano roll.
// Lua gets plain notes. Neither the VM nor notation enters a render.
#include "compiler.h"

#include <supple/json/utf8.h>
#include <supple/lua/source.h>
#include <algorithm>
#include <climits>
#include <cmath>

namespace supple::music::detail {
namespace {

// Literal notation can be addressed within a Lua source file. For a string
// generated at run time, escaped text or two identical literals, point to the
// phrase() call. Lua drops an initial newline after the opening long bracket.
void indexLiterals(Builder& b) {
    using namespace lua::source;
    Scanner scanner(b.source);
    while (const auto token = scanner.next()) {
        auto s = b.source.substr(token->begin, token->end - token->begin);
        auto loc = token->loc;
        std::string value;
        if (token->kind == Kind::String) {
            if (s.size() < 2 || s.front() != s.back() || s.find('\\') != s.npos) continue;
            value = s.substr(1, s.size() - 2);
            ++loc.column;
        } else if (token->kind == Kind::LongString) {
            const auto width = s.find('[', 1) + 1;
            if (s.size() < 2 * width || s.back() != ']' || s[s.size() - width] != ']') continue;
            loc.column += static_cast<int>(width);
            s = s.substr(width, s.size() - 2 * width);
            for (std::size_t i = 0; i < s.size(); ++i) {
                const auto c = s[i];
                if (c != '\n' && c != '\r') {
                    value.push_back(c);
                    continue;
                }
                if (i == 0) {
                    ++loc.line;
                    loc.column = 1;
                } else
                    value.push_back('\n');
                if (i + 1 < s.size() && s[i + 1] != c && (s[i + 1] == '\r' || s[i + 1] == '\n'))
                    ++i;
            }
        } else
            continue;
        auto [it, unique] = b.literals.try_emplace(std::move(value), loc);
        if (!unique) it->second = {};
    }
}

std::optional<SourceLoc> locate(Builder& b, std::string_view text) {
    if (b.phrases == 1) indexLiterals(b);
    const auto found = b.literals.find(text);
    if (found == b.literals.end() || !found->second.line) return {};
    return found->second;
}

SourceLoc location(std::optional<SourceLoc> start, SourceLoc local, int fallback) {
    if (!start) return {fallback, 1};
    return {start->line + local.line - 1, local.column + (local.line == 1 ? start->column - 1 : 0)};
}

int notationError(lua_State* L, Error error, std::optional<SourceLoc> start) {
    const auto& first = error.details.empty() ? error : error.details.front();
    const auto at = first.loc.value_or(SourceLoc{1, 1});
    const auto code = first.code == "job.cancelled"    ? "job.cancelled"
                      : first.code == "notation.limit" ? "music.limit"
                                                       : "music.phrase";
    const auto explain = [&](SourceLoc pos, const std::string& message) {
        if (start) return message;
        return "Phrase line " + std::to_string(pos.line) + ", column " +
               std::to_string(pos.column) + ". " + message;
    };
    auto message = explain(at, first.message);
    Error result(code, std::move(message), "/source", first.hint);
    result.loc = location(start, at, line(L));
    if (error.details.empty())
        result.details.push_back(std::move(error));
    else
        result.details = std::move(error.details);
    for (auto& detail : result.details) {
        detail.path = "/source";
        if (detail.loc) {
            detail.message = explain(*detail.loc, detail.message);
            detail.loc = location(start, *detail.loc, line(L));
        }
    }
    return fail(L, std::move(result));
}
void put(lua_State* L, const char* key, double n) {
    lua_pushnumber(L, n);
    lua_setfield(L, -2, key);
}
void putInt(lua_State* L, const char* key, int n) {
    lua_pushinteger(L, n);
    lua_setfield(L, -2, key);
}
}  // namespace

void pushPhraseNote(lua_State* L, const midi::Note& n, int first, double beat, double duration,
                    double ring, std::string_view voice, int origin) {
    const auto& tempo = builder(L).context.tempo;
    const auto position = tempo.barBeat(tempo.beatOfBar(first) + beat);
    lua_createtable(L, 0, 11);
    put(L, "beat", beat);
    putInt(L, "bar", position.bar - first + 1);
    // Both phrase() and part() use 960 PPQ. Subtracting the bar start in
    // floating point can make the second triplet miss a Lua table keyed by
    // 1/3. Recover the integer address before dividing, also after a pickup.
    put(L, "beat_in_bar", std::round(position.quarters * 960.) / 960.);
    putInt(L, "key", n.pitch);
    put(L, "duration", duration);
    put(L, "ring", ring);
    putInt(L, "velocity", n.velocity);
    putInt(L, "release_velocity", n.offVelocity);
    putInt(L, "channel", n.channel + 1);
    lua_pushlstring(L, voice.data(), voice.size());
    lua_setfield(L, -2, "voice");
    putInt(L, "line", origin);
}

int phrase(lua_State* L) {
    arity(L, 1, 2, "use phrase('1: C4:q D4:q G4:h' [, first_bar])");
    if (lua_type(L, 1) != LUA_TSTRING)
        return fail(L, "music.arguments", "give phrase a string of numbered bars");
    size_t bytes = 0;
    const char* data = lua_tolstring(L, 1, &bytes);
    const std::string_view text(data, bytes);
    if (text.empty() || text.find('\0') != text.npos || json::firstInvalidUtf8(text) != text.npos)
        return fail(L, "music.phrase", "give phrase UTF-8 notation without NUL, e.g. '1: A3:w'");
    auto& b = builder(L);
    if (++b.phrases > 256)
        return fail(L, "music.limit", "call phrase at most 256 times. Keep a list and reuse it");
    const auto& c = b.context;
    const int first = c.tempo.barBeat(c.position).bar;
    const auto relative =
        lua_isnoneornil(L, 2) ? 1 : integer(L, 2, 1, 65536, "use a bar number from 1 to 65536");
    if (first > INT_MAX - relative)
        return fail(L, "music.arguments", "position exceeds the bar range");
    const int target = first + relative - 1;
    const auto literal = locate(b, text);
    notation::CompileContext context;
    context.ppq = 960;
    context.meterAt = [&](int bar) {
        const auto absolute = std::min<std::int64_t>(std::int64_t(target) + bar - 1, INT_MAX);
        const auto meter = c.tempo.meterAt(static_cast<int>(absolute));
        return midi::Meter{meter.numerator, meter.denominator};
    };
    auto result = notation::compilePhrase(text, context, b.phraseBudget);
    if (!result) return notationError(L, std::move(result).error(), literal);
    const auto& sequence = result->sequence;
    const auto origin = c.tempo.beatOfBar(target) - c.tempo.beatOfBar(first);
    const double tick = 1. / sequence.ppq;
    const double start = origin - tick * static_cast<double>(result->pickupTicks);
    if (start < -1e-9)
        return fail(L, "music.timing", "the pickup starts before the item. Try phrase(text, 2)");
    lua_createtable(L, static_cast<int>(sequence.notes.size()), 0);
    const int call = line(L);
    for (std::size_t i = 0; i < sequence.notes.size(); ++i) {
        const auto& n = sequence.notes[i];
        const auto& src = result->origins[i];
        const auto beat = std::max(0., start) + static_cast<double>(n.start) * tick;
        const auto duration = static_cast<double>(n.length) * tick;
        const auto at = location(literal, src.loc, call);
        pushPhraseNote(L, n, first, beat, duration, duration, src.voice, at.line);
        if (literal && src.tokenBytes) {
            b.attacks.try_emplace(std::pair{at.line, at.column}, src.tokenBytes, src.word);
            putInt(L, "column", at.column);
        }
        if (!src.word.empty()) {
            lua_pushlstring(L, src.word.data(), src.word.size());
            lua_setfield(L, -2, "word");
            putInt(L, "word_column",
                   location(literal, {src.loc.line, src.wordColumn}, call).column);
        }
        lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
    }
    return 1;
}

namespace {
struct Performance {
    double at = 0, transpose = 0, step = 0, duration = 0;
    double gain = .25, pan = 0, send = 1, offset = 0;
    int channel = 0;
    std::optional<double> velocity;
    std::vector<Turn> turns;
    std::string voice, word;
};

Performance settings(lua_State* L, int slot, bool midi, int root) {
    Performance result;
    if (lua_isnoneornil(L, slot)) return result;
    if (!lua_istable(L, slot))
        fail(L, "music.arguments", "use a table of phrase settings, e.g. {at=4}");
    if (midi)
        options(L, slot, {"at", "transpose", "step", "duration", "voice", "velocity", "channel"},
                "note list options are at, transpose, step, duration, voice, velocity and channel");
    else
        options(L, slot,
                {"at", "transpose", "step", "duration", "voice", "velocity", "gain", "pan", "send",
                 "offset", "turn", "word"},
                "play list options are at, transpose, step, duration, voice, velocity, gain, pan, "
                "send, offset, turn and word");
    if (!lua_isnil(L, slot))
        result.at = range(L, slot, -4096, 4096, "at shifts by -4096..4096 beats");
    if (!lua_isnil(L, slot + 1))
        result.transpose = range(L, slot + 1, -127, 127, "transpose by -127..127 semitones");
    auto length = [&](int index, const char* message) {
        if (lua_isnil(L, index)) return 0.;
        const auto n = number(L, index);
        if (n <= 0 || n > 4096) fail(L, "music.timing", message);
        return n;
    };
    result.step = length(slot + 2, "step must be positive and at most 4096 beats");
    result.duration = length(slot + 3, "duration must be positive and at most 4096 beats");
    if (!lua_isnil(L, slot + 4)) result.voice = name(L, slot + 4);
    if (!lua_isnil(L, slot + 5))
        result.velocity = midi ? range(L, slot + 5, 1, 127, "MIDI velocity must be 1..127") / 127.
                               : range(L, slot + 5, 0, 1, "play velocity must be 0..1");
    if (midi) {
        if (!lua_isnil(L, slot + 6))
            result.channel = integer(L, slot + 6, 1, 16, "MIDI channel must be 1..16");
    } else {
        if (!lua_isnil(L, slot + 6)) result.gain = range(L, slot + 6, 0, 4, "gain must be 0..4");
        if (!lua_isnil(L, slot + 7)) result.pan = range(L, slot + 7, -1, 1, "pan must be -1..1");
        if (!lua_isnil(L, slot + 8))
            result.send = range(L, slot + 8, 0, 1, "effect send must be 0..1");
        if (!lua_isnil(L, slot + 9))
            result.offset = range(L, slot + 9, 0, 86400, "offset must be 0..86400 seconds");
        result.turns = readTurns(L, slot + 10, root);
        result.word = readWord(L, slot + 11, {line(L), 1});
        // A typo in the default should surface even if every note overrides it.
        if (!result.word.empty()) {
            const auto& b = builder(L);
            const auto it = b.labels.find(root);
            const std::string unnamed;
            const auto& label = it == b.labels.end() ? unnamed : it->second;
            if (auto word = wordTurns(b.plan.score, label, result.word, "/source"); !word)
                fail(L, std::move(word).error().withLoc({line(L), 1}));
        }
    }
    return result;
}

struct Entry {
    double beat, key, duration, velocity;
    int channel, line, releaseVelocity;
    bool selected;
    std::string word;
    int wordColumn, column;
};

// Fields on a note come from its table, not positional arguments to play.
// Identify the entry and its writing line even if the caller changed it.
Entry readEntry(lua_State* L, std::size_t i, int call, const std::string& voice) {
    const int slot = lua_gettop(L);
    int at = call;
    auto bad = [&](std::string message) {
        fail(L, Error("music.phrase", "phrase note " + std::to_string(i + 1) + " " + message,
                      "/source", "check this note and any edits made before scheduling it")
                    .withLoc({at, 1}));
    };
    if (!options(L, slot,
                 {"beat", "key", "duration", "velocity", "channel", "voice", "line", "bar",
                  "beat_in_bar", "ring", "release_velocity", "word", "word_column", "column"},
                 "notes use beat, key, duration, velocity, channel, voice, line, bar, beat_in_bar, "
                 "ring, release_velocity, word, word_column and column"))
        bad("must be a table with beat, key and duration");
    auto numeric = [&](int field, const char* text) {
        if (lua_type(L, field) != LUA_TNUMBER || !std::isfinite(lua_tonumber(L, field))) bad(text);
        return lua_tonumber(L, field);
    };
    auto whole = [&](int field, int limit, const char* message) {
        const auto v = numeric(field, message);
        if (v < 1 || v > limit || v != std::round(v)) bad(message);
        return static_cast<int>(v);
    };
    if (!lua_isnil(L, slot + 6))
        at = whole(slot + 6, static_cast<int>(builder(L).lineStarts.size()),
                   "line must refer to the source");
    if (lua_isnil(L, slot) || lua_isnil(L, slot + 1) || lua_isnil(L, slot + 2))
        bad("needs beat, key and duration");
    const auto when = numeric(slot, "beat must be a finite number");
    double key = 0;
    if (lua_type(L, slot + 1) == LUA_TSTRING) {
        std::size_t bytes = 0;
        const char* str = lua_tolstring(L, slot + 1, &bytes);
        const auto parsed = notation::parsePitch(std::string_view(str, bytes));
        if (!parsed) bad("key must be a pitch such as C4 or F#5");
        key = *parsed;
    } else {
        key = numeric(slot + 1, "key must be a number or a pitch such as C4");
        if (key < 0 || key > 127) bad("key must be in 0..127");
    }
    const auto duration = numeric(slot + 2, "duration must be a finite number");
    if (duration <= 0) bad("duration must be positive");
    const auto velocity =
        lua_isnil(L, slot + 3) ? 96. : numeric(slot + 3, "velocity must be 1..127");
    if (velocity < 1 || velocity > 127) bad("velocity must be 1..127");
    const int channel = lua_isnil(L, slot + 4) ? 1 : whole(slot + 4, 16, "channel must be 1..16");
    if (!lua_isnil(L, slot + 5) && lua_type(L, slot + 5) != LUA_TSTRING)
        bad("voice must be the name of a line of notation");
    bool selected = voice.empty();
    if (!selected && !lua_isnil(L, slot + 5)) {
        std::size_t bytes = 0;
        const char* str = lua_tolstring(L, slot + 5, &bytes);
        selected = voice == std::string_view(str, bytes);
    }
    const double release =
        lua_isnil(L, slot + 10) ? 0 : numeric(slot + 10, "release_velocity must be 0..127");
    if (release < 0 || release > 127 || release != std::round(release))
        bad("release_velocity must be an integer from 0 to 127");
    const int wordColumn =
        lua_isnil(L, slot + 12)
            ? 1
            : whole(slot + 12, 65537, "word_column must be a column in the source");
    return {when,
            key,
            duration,
            velocity,
            channel,
            at,
            static_cast<int>(release),
            selected,
            readWord(L, slot + 11, {at, wordColumn}),
            wordColumn,
            lua_isnil(L, slot + 13)
                ? 0
                : whole(slot + 13, 65537, "column must be a column in the source")};
}
}  // namespace

// play(voice, notes [, options]) or note(notes [, options]). A single entry
// works too, so an ipairs loop can phrase the individual notes independently.
int schedulePhrase(lua_State* L, bool midi) {
    const int list = midi ? 1 : 2;
    arity(L, list, list + 1, "use a note or list of notes and one optional settings table");
    const int root = midi ? -1 : signal(L, 1);
    auto& b = builder(L);
    luaL_checkstack(L, 20, "reading phrase notes");
    const auto p = settings(L, list + 1, midi, root);
    lua_settop(L, list);
    const bool single = lua_getfield(L, list, "beat") != LUA_TNIL;
    lua_pop(L, 1);
    const auto count = single ? 1 : lua_rawlen(L, list);
    // lua_next still scans the slots of a once-large table after the notes
    // have been removed. Empty lists and filtered-out notes cost work too.
    if (!count && ++b.emptyLists > 256)
        return fail(L, "music.limit", "skip empty lists instead of playing them over 256 times");
    if (count > 65536 - b.noteVisits)
        return fail(L, "music.limit", "visit at most 65536 notes across all phrase selections");
    b.noteVisits += count;
    if (count > 16384 || (p.voice.empty() && count > 16384 - b.plan.score.events.size()))
        return fail(L, "music.limit", "use at most 16384 events per item");
    if (!single) {
        chargeTable(L, list);
        lua_pushnil(L);
        while (lua_next(L, list)) {
            if (!lua_isinteger(L, -2) || lua_tointeger(L, -2) < 1 ||
                lua_tointeger(L, -2) > static_cast<lua_Integer>(count))
                return fail(L, "music.phrase",
                            "use a note with beat, key and duration or a list without gaps");
            lua_pop(L, 1);
        }
    }
    const int call = line(L);
    std::size_t played = 0;
    for (std::size_t i = 0; i < count; ++i) {
        if (i % 128 == 0 && b.cancelled && b.cancelled())
            return fail(L, "job.cancelled", "music compilation cancelled");
        if (single)
            lua_pushvalue(L, list);
        else
            lua_rawgeti(L, list, static_cast<lua_Integer>(i + 1));
        const auto n = readEntry(L, i, call, p.voice);
        lua_settop(L, list);
        if (!n.selected) continue;
        const auto key = n.key + p.transpose;
        if (key < 0 || key > 127 || (midi && key != std::round(key)))
            return fail(
                L, Error("music.key",
                         "phrase note " + std::to_string(i + 1) + " is outside the pitch range",
                         "/source",
                         midi ? "keep transposed MIDI keys at whole numbers from 0 to 127"
                              : "keep transposed pitches in 0..127")
                       .withLoc({n.line, 1}));
        auto when = (p.step ? static_cast<double>(played) * p.step : n.beat) + p.at;
        if (when < 0 && when >= -1e-9) when = 0;
        const auto gate = p.duration ? p.duration : p.step ? p.step : n.duration;
        const int nearest = static_cast<int>(std::round(key));
        auto touch = p.velocity.value_or(n.velocity / 127.);
        if (midi) touch = std::round(touch * 127) / 127.;
        Event event{when, gate, nearest, p.gain * touch,        p.pan,  touch,   n.line,
                    {},   0,    0,       (key - nearest) * 100, p.send, p.offset};
        if (n.column) {
            const auto token = b.attacks.find({n.line, n.column});
            if (token != b.attacks.end() && token->second.word == n.word) event.column = n.column;
        }
        event.turns = p.turns;
        event.word = n.word.empty() ? p.word : n.word;
        if (midi && !event.word.empty())
            return fail(
                L, Error("music.word", "a written word needs an instrument", "/source",
                         "use play with a named instrument, then copy its notes to the piano roll")
                       .withLoc({n.line, n.wordColumn}));
        if (midi) event.releaseVelocity = n.releaseVelocity;
        addEvent(L, std::move(event), root, midi ? (p.channel ? p.channel : n.channel) : 0, true,
                 n.word.empty() ? 1 : n.wordColumn);
        ++played;
    }
    if (!played && !p.voice.empty())
        return fail(L, Error("music.phrase", "no notes in voice '" + p.voice + "'", "/source",
                             "check the voice name against the notation")
                           .withLoc({call, 1}));
    return 0;
}

}  // namespace supple::music::detail

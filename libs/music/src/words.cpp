// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio

#include "compiler.h"

#include <supple/json/utf8.h>
#include <supple/lua/source.h>
#include <algorithm>

namespace supple::music::detail {
namespace {
constexpr auto kSpelling =
    "start with a letter, use letters, digits, '-' or '_', and stay within 32 UTF-8 bytes";

bool spelled(std::string_view text) {
    return notation::validWord(text) && json::firstInvalidUtf8(text) == text.npos;
}

std::string_view spelling(lua_State* L, int at) {
    if (lua_type(L, at) != LUA_TSTRING) return {};
    std::size_t bytes = 0;
    const auto* value = lua_tolstring(L, at, &bytes);
    return {value, bytes};
}

// Lua keeps the line of instrument(), not the locations of fields in its
// settings. Point inside an inline words table only for a unique literal key.
// Aliases, computed names and separately built tables keep the call site.
SourceLoc wordLocation(lua_State* L, std::string_view name) {
    using namespace lua::source;
    const SourceLoc call{line(L), 1};
    const auto source = builder(L).source;
    Scanner scanner(source);
    std::string_view previous, before;
    SourceLoc location{}, last{};
    int parens = 0, tables = 0;
    bool inlineWords = false, sawCall = false;
    while (const auto token = scanner.next()) {
        if (token->kind == Kind::Comment || token->kind == Kind::LongComment) continue;
        const auto text = source.substr(token->begin, token->end - token->begin);
        if (parens == 0) {
            if (last.line > call.line) break;
            if (previous == "instrument" && last.line == call.line && text == "(") {
                if (sawCall) return call;
                sawCall = true;
                parens = 1;
            }
        } else if (text == "(") {
            ++parens;
        } else if (text == ")") {
            --parens;
        } else if (text == "{") {
            if (++tables == 2) inlineWords = parens == 1 && before == "words" && previous == "=";
        } else if (text == "}") {
            if (tables-- == 2) inlineWords = false;
        } else if (inlineWords && tables == 2 && parens == 1 && text == "=" && previous == name) {
            if (location.line) return call;
            location = last;
        }
        before = previous;
        previous = text;
        last = token->loc;
    }
    return location.line ? location : call;
}

// A refused Lua key can be arbitrary bytes, even a long binary string.
std::string showSpelling(std::string_view value) {
    constexpr std::string_view hex = "0123456789abcdef";
    const auto clipped = value.substr(0, 40);
    const bool escapeHigh = json::firstInvalidUtf8(clipped) != clipped.npos;
    std::string shown = "'";
    for (const auto byte : clipped) {
        const auto c = static_cast<unsigned char>(byte);
        if (c < ' ' || c == 127 || (c >= 128 && escapeHigh)) {
            shown += "\\x";
            shown += hex[c >> 4];
            shown += hex[c & 15];
        } else {
            if (c == '\'' || c == '\\') shown += '\\';
            shown += static_cast<char>(c);
        }
    }
    if (clipped.size() != value.size()) shown += "…";
    return shown + "'";
}
}  // namespace

std::string readWord(lua_State* L, int slot, SourceLoc at) {
    if (lua_isnoneornil(L, slot)) return {};
    const auto text = spelling(L, slot);
    if (!spelled(text))
        fail(L, Error("music.word", "expected one word", "/source", kSpelling).withLoc(at));
    return std::string(text);
}

void readWords(lua_State* L, int slot, int root, const std::string& instrument) {
    if (!lua_istable(L, slot))
        fail(L, "music.word", "words needs a table of named turns, e.g. {hush={Air=.1}}");
    chargeTable(L, slot);
    // Collect the names first so even a misspelt unused word gives the
    // same error across compiles, whatever order Lua returns the keys in.
    Words words;
    std::size_t count = 0;
    bool nonString = false;
    std::optional<std::string_view> invalid;
    lua_pushnil(L);
    while (lua_next(L, slot)) {
        if (++count > 32) fail(L, "music.limit", "give each instrument at most 32 words");
        const auto name = spelling(L, -2);
        if (lua_type(L, -2) != LUA_TSTRING)
            nonString = true;
        else if (!spelled(name)) {
            if (!invalid || name < *invalid) invalid = name;
        } else
            words.try_emplace(std::string(name));
        lua_pop(L, 1);
    }
    if (nonString)
        fail(L, Error("music.word", instrument + " needs a text name for each word", "/source",
                      kSpelling)
                    .withLoc({line(L), 1}));
    if (invalid)
        fail(L, Error("music.word", "invalid word " + showSpelling(*invalid) + " in " + instrument,
                      "/source", kSpelling)
                    .withLoc({line(L), 1}));
    for (auto& [name, turns] : words) {
        lua_getfield(L, slot, name.c_str());
        auto parsed = parseTurns(L, lua_gettop(L), root);
        if (!parsed) {
            auto error = std::move(parsed).error();
            error.message = instrument + " word '" + name + "' — " + error.message;
            fail(L, std::move(error).withLoc(wordLocation(L, name)));
        }
        turns = std::move(*parsed);
        lua_pop(L, 1);
    }
    if (!words.empty()) builder(L).plan.score.instrumentWords.emplace(instrument, std::move(words));
}

Result<const std::vector<Turn>*> wordTurns(const Score& score, const std::string& instrument,
                                           const std::string& word, std::string_view path) {
    if (!spelled(word))
        return Error("music.word", "expected one word", std::string(path), kSpelling);
    const auto it = score.instrumentWords.find(instrument);
    if (it == score.instrumentWords.end()) {
        const auto who = instrument.empty() ? "this voice" : instrument;
        return Error("music.word", who + " has no words", std::string(path),
                     "give the instrument a words table or play the plain note");
    }
    const auto& words = it->second;
    const auto found = words.find(word);
    if (found == words.end()) {
        std::string choices;
        for (const auto& [name, turns] : words) {
            if (!choices.empty()) choices += ", ";
            choices += name;
        }
        return Error("music.word", instrument + " has no word '" + word + "'", std::string(path),
                     "choose from " + choices);
    }
    return &found->second;
}

// The trial happens after scheduling. Keep the actual strike including any
// turns the musician supplied alongside the word and its original noise seed.
Status tryWord(Score& score, const WordTrial& trial) {
    if (trial.event >= score.events.size())
        return Error("music.event", "event outside the score", "/event",
                     "choose an event from music.check with outline true");
    return replaceWord(score, score.events[trial.event], trial.word);
}

Status replaceWord(const Score& score, Event& event, const std::string& word) {
    if (event.word.empty() && word.empty()) return {};
    const auto voice = score.instrumentWords.find(event.instrument);
    if (voice == score.instrumentWords.end())
        return Error("music.word", "this note's instrument has no words", "/word",
                     "choose an audio event whose instrument appears in instrument_words");
    if (!event.word.empty()) {
        const auto& old = voice->second.at(event.word);
        std::erase_if(event.turns, [&](const Turn& t) {
            return std::any_of(old.begin(), old.end(),
                               [&](const Turn& w) { return w.control == t.control; });
        });
    }
    event.word = word;
    if (event.word.empty()) return {};
    return applyWord(score, event, "/word");
}

Status applyWord(const Score& score, Event& event, std::string_view path) {
    auto found = wordTurns(score, event.instrument, event.word, path);
    if (!found) return std::move(found).error();
    const auto& add = **found;
    for (const auto& t : add) {
        if (event.turn(t.control))
            return Error("music.turn",
                         "'" + event.word + "' already turns " + score.controls[t.control].name,
                         std::string(path), "leave that knob out of turn or choose another word");
    }
    if (add.size() + event.turns.size() > midi::kMaxTurns)
        return Error("music.turn", "word and turn together move more than eight knobs",
                     std::string(path), "move at most eight knobs per strike");
    const auto before = event.turns.size();
    event.turns.insert(event.turns.end(), add.begin(), add.end());
    if (before && !add.empty())
        std::sort(event.turns.begin(), event.turns.end(),
                  [](const Turn& a, const Turn& b) { return a.control < b.control; });
    return {};
}

}  // namespace supple::music::detail

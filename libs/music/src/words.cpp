// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio

#include "compiler.h"

#include <supple/json/utf8.h>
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
    bool badName = false;
    lua_pushnil(L);
    while (lua_next(L, slot)) {
        if (++count > 32) fail(L, "music.limit", "give each instrument at most 32 words");
        const auto name = spelling(L, -2);
        if (!spelled(name))
            badName = true;
        else
            words.try_emplace(std::string(name));
        lua_pop(L, 1);
    }
    if (badName)
        fail(L, Error("music.word", "invalid word in " + instrument, "/source", kSpelling)
                    .withLoc({line(L), 1}));
    for (auto& [name, turns] : words) {
        lua_getfield(L, slot, name.c_str());
        turns = readTurns(L, lua_gettop(L), root);
        lua_pop(L, 1);
    }
    if (!words.empty()) builder(L).plan.score.instrumentWords.emplace(instrument, std::move(words));
}

Status applyWord(const Score& score, Event& event, std::string_view path) {
    if (!spelled(event.word))
        return Error("music.word", "expected one word", std::string(path), kSpelling);
    const auto it = score.instrumentWords.find(event.instrument);
    if (it == score.instrumentWords.end()) {
        const auto who = event.instrument.empty() ? "this voice" : event.instrument;
        return Error("music.word", who + " has no words", std::string(path),
                     "give the instrument a words table or play the plain note");
    }
    const auto& words = it->second;
    const auto found = words.find(event.word);
    if (found == words.end()) {
        std::string choices;
        for (const auto& [name, turns] : words) {
            if (!choices.empty()) choices += ", ";
            choices += name;
        }
        return Error("music.word", event.instrument + " has no word '" + event.word + "'",
                     std::string(path), "choose from " + choices);
    }
    const auto& add = found->second;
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

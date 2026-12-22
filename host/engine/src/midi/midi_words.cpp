// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "midi/midi_words.h"
#include <algorithm>
#include "music/music_voice_file.h"
#include "supple/engine/app.h"
#include "supple/model/schemas.h"
#include "supple/notation/notation.h"

namespace supple::engine::detail {

Result<NoteWords> noteWords(EngineApp& app, const model::Session& s, const TurnPath& path,
                            std::string_view fx) {
    const auto& players = path.layers;
    auto player = std::find_if(players.begin(), players.end(),
                               [&](const auto& p) { return fx.empty() || p.fx.str() == fx; });
    if (player == players.end() && path.blocked) return Error(*path.blocked).at("/fx");
    if (players.empty() && fx.empty()) return NoteWords{};
    if (player == players.end())
        return Error("midi.word", "this instrument does not play these notes", "/fx",
                     "choose an fx from turn_players in midi.notes with knobs:true");

    if (player->unavailable) {
        const auto& error = *player->unavailable;
        if (error.code == "track.frozen" || error.code == "plugin.disabled")
            return Error(error).at("/fx");
        return Error("music.instrument",
                     "cannot read the instrument on " + player->fx.str() + ": " + error.message,
                     "/fx",
                     "bring the original instrument into this studio or choose another layer");
    }
    auto voice =
        music_code::installedWords(app.plugins().scriptFolders(), s.fx.find(player->fx)->plugin);
    if (!voice) return voice.error();
    NoteWords out;
    out.fx = player->fx;
    out.instrument = std::move(voice->instrument);
    for (const auto& [name, turns] : voice->words) {
        auto& row = out.words[name];
        for (const auto& t : turns) {
            if (!player->knobs.contains(*t.knob))
                return Error("midi.word", "the player has no matching " + t.knob->name + " knob",
                             "/fx",
                             "bring the original instrument into this studio and check the player");
            out.knobs.insert(*t.knob);
            row.push_back({*t.knob, t.amount});
        }
    }
    return out;
}

json::Value NoteWords::describe() const {
    using Value = json::Value;
    auto out = Value::object({{"words", Value::object()}, {"knobs", Value::array()}});
    if (fx != model::Id{}) {
        out["fx"] = fx.str();
        out["instrument"] = instrument;
    }
    for (const auto& knob : knobs) out["knobs"].push_back(model::toJson(knob));
    for (const auto& [word, turns] : words) {
        auto list = Value::array();
        for (const auto& t : turns)
            list.push_back(Value::object({{"knob", model::toJson(t.knob)}, {"amount", t.amount}}));
        out["words"][word] = std::move(list);
    }
    return out;
}

Result<std::vector<TurnSetting>> NoteWords::spell(const std::string& word, bool keepOthers) const {
    if (words.empty())
        return Error("midi.word",
                     instrument.empty() ? "no music instrument plays these notes"
                                        : instrument + " has no words",
                     "/word", "choose a player with words or set individual knobs with turn");
    if (!notation::validWord(word))
        return Error("midi.word", "expected the name of one word", "/word",
                     "copy the exact spelling from midi.words");
    auto it = words.find(word);
    if (it == words.end()) {
        std::string choices;
        for (const auto& [name, turns] : words) {
            if (!choices.empty()) choices += ", ";
            choices += name;
        }
        return Error("midi.word", instrument + " has no word '" + word + "'", "/word",
                     "choose from " + choices);
    }
    auto result = it->second;
    if (!keepOthers) {
        for (const auto& knob : knobs) {
            if (std::none_of(it->second.begin(), it->second.end(),
                             [&](const auto& t) { return t.knob == knob; }))
                result.push_back({knob, 0.});
        }
    }
    return result;
}
}  // namespace supple::engine::detail

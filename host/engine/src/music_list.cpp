// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio

// Discover written scores in the arrangement. Listing reads only the
// session. In particular, a missing recording cannot hide its score.
#include "music_list.h"

#include <supple/engine/music.h>

#include <algorithm>
#include <utility>

#include "music_automation.h"
#include "music_hash.h"
#include "music_library.h"
#include "supple/model/schemas.h"

namespace supple::engine::music_code {
namespace {
using json::Value;

struct List {
    std::optional<std::string> track, part, input, kind;
    int first = 1, limit = 32;
};

void summary(Value& row, const model::MusicRecipe& recipe) {
    const std::string_view source = recipe.source;
    row["source_hash"] = sha256Text(source);
    if (const auto end = functionsEnd(source))
        row["functions_hash"] = sha256Text(source.substr(0, end));
    row["seed"] = recipe.seed;
    // Only a larger profile, which a later write of the score keeps (ADR-0154).
    if (recipe.profile != "interactive") row["profile"] = recipe.profile;
    row["controls"] = Value::object();
    row["adjusted"] = Value::array();
    for (const auto& c : recipe.controls) {
        row["controls"][c.name] = c.value;
        if (c.adjusted()) row["adjusted"].push_back(c.name);
    }
}

// Share the identity, performance guards and edit detection with music.get.
// Only a page of music.list needs any hashes or sounding-note walks.
Value describe(const model::Session& s, Id id, PartHashes* page) {
    Value row;
    const model::MusicRecipe* recipe;
    std::optional<Id> track;
    if (id.kind == model::Kind::AutoItem) {
        const auto& ai = *s.autoItems.find(id);
        recipe = &*ai.music;
        row = Value::object({{"kind", "automation"},
                             {"automation_item", id.str()},
                             {"env", ai.envelope.str()},
                             {"name", ai.name},
                             {"position", ai.position},
                             {"length", ai.length},
                             {"source_length", ai.sourceLength},
                             {"modified", curveModified(ai)}});
        if (page) {
            const auto& target = s.envelopes.find(ai.envelope)->target;
            row["target"] = target.object.str();
            row["param"] = target.param;
            if (target.object.kind == model::Kind::Track) {
                track = target.object;
                row["track"] = track->str();
            }
        }
    } else {
        const auto& it = *s.items.find(id);
        const auto& take = *s.takes.find(*it.activeTake);
        recipe = &*take.music;
        track = it.track;
        const auto* midi = s.midi.find(*take.source);
        const auto* audio = s.media.find(*take.source);
        const auto hash = midi ? midiHash(*midi) : audio ? audio->hash : "";
        row = Value::object({{"item", id.str()},
                             {"take", it.activeTake->str()},
                             {"track", it.track.str()},
                             {"name", take.name},
                             {"kind", midi ? "midi" : "audio"},
                             {"position", model::itemSpan(s, it).startBeat},
                             {"length", model::itemLengthBeats(s, it)},
                             {"modified", hash != recipe->outputHash}});
        if (midi) {
            row["midi_hash"] = hash;
            row["can_keep_edits"] = originalMidi(*midi, *recipe, hash) != nullptr;
        }
    }
    if (page) {
        summary(row, *recipe);
        if (track) row["track_name"] = s.tracks.find(*track)->name;
    }
    row["recipe_hash"] = recipeHash(*recipe, page ? nullptr : &row["recipe"]);
    if (recipe->input) row["input"] = describeInput(s, *recipe->input);
    if (recipe->part) row["part"] = describePart(s, *recipe->part, false, page);
    return row;
}

Result<Value> list(const List& a, Context& ctx) {
    const auto s = app(ctx).view();
    std::optional<Id> track;
    if (a.track) {
        auto id = existing<model::Track>(s, *a.track, "/track");
        if (!id) return id.error();
        track = *id;
    }
    // A part hint may still identify a missing item. No lookup is needed.
    auto matches = [&](const model::MusicRecipe& recipe) {
        if (a.input &&
            (!recipe.input || !recipe.input->item || recipe.input->item->str() != *a.input))
            return false;
        return !a.part || (recipe.part && recipe.part->item && recipe.part->item->str() == *a.part);
    };
    std::vector<std::pair<double, Id>> ordered;
    if (a.kind != "automation") {
        for (const auto& entry : s.items) {
            const auto& item = *entry.value;
            if (!item.activeTake || (track && item.track != track)) continue;
            const auto& take = *s.takes.find(*item.activeTake);
            if (!take.music || !take.source || !matches(*take.music)) continue;
            if (a.kind && *a.kind != (s.midi.find(*take.source) ? "midi" : "audio")) continue;
            ordered.emplace_back(model::itemSpan(s, item).startBeat, entry.id);
        }
    }
    if (!a.kind || a.kind == "automation") {
        for (const auto& entry : s.autoItems) {
            const auto& ai = *entry.value;
            if (!ai.music || !matches(*ai.music)) continue;
            if (track && s.envelopes.find(ai.envelope)->target.object != track) continue;
            ordered.emplace_back(ai.position, entry.id);
        }
    }
    std::sort(ordered.begin(), ordered.end());
    auto result = Value::object({{"total", static_cast<std::int64_t>(ordered.size())},
                                 {"first", a.first},
                                 {"scores", Value::array()}});
    PartHashes page;
    std::size_t at = static_cast<std::size_t>(a.first - 1);
    const auto end = std::min(ordered.size(), at + static_cast<std::size_t>(a.limit));
    for (; at < end; ++at) result["scores"].push_back(describe(s, ordered[at].second, &page));
    if (at < ordered.size()) result["next"] = static_cast<std::int64_t>(at + 1);
    return result;
}
}  // namespace

Value readScore(const model::Session& song, Id id) { return describe(song, id, nullptr); }

std::size_t recordingReaders(const model::Session& song, Id item) {
    std::size_t total = 0;
    auto count = [&](const std::optional<model::MusicRecipe>& recipe) {
        if (recipe && recipe->input && recipe->input->item == item) ++total;
    };
    for (const auto& entry : song.items)
        if (const auto take = entry.value->activeTake; take && entry.id != item)
            count(song.takes.find(*take)->music);
    for (const auto& entry : song.autoItems) count(entry.value->music);
    return total;
}

void registerList(cmd::Registry& registry) {
    Command<List, Value> command("music.list", Kind::Query, cmd::Exposure::McpTool);
    command.args =
        schema::object<List>("music_list")
            .field("track", &List::track,
                   idArg("tr", "Take scores and automation directly on this track."))
            .field("input", &List::input,
                   idArg("it", "Scores that sampled this audio item, even if it is gone."))
            .field("part", &List::part,
                   idArg("it", "Scores holding a copy of this MIDI item, even if it is gone."))
            .field(
                "kind", &List::kind,
                schema::string().pattern("^(audio|midi|automation)$", "audio, midi or automation"))
            .field("first", &List::first,
                   schema::integerOf<int>().min(1).doc(
                       "Row to start at, counting from 1. Pass next to continue."))
            .defaultValue(1)
            .field("limit", &List::limit, schema::integerOf<int>().min(1).max(128))
            .defaultValue(32)
            .build();
    command.summary = "Find Music Code scores on active takes and automation items.";
    command.mcpHint =
        "Read source with music.get using item or automation_item. Use next as first to continue.";
    command.description =
        "Read scores in arrangement order. Each row includes the music.get guards and modified "
        "flag, current controls, adjusted names and source_hash. Equal functions_hash means "
        "identical text before -- @example. For a part or input with a known origin, status "
        "compares "
        "the stored copy with the source item and current_hash identifies the notes or samples "
        "available now. Use music.get for the "
        "whole recipe.";
    command.tags = {"music"};
    command.examples = {
        {"Find the scores in this song", j("{}"), Value("<any>"), "song_with_music"}};
    command.run = list;
    registry.add(std::move(command));
}
}  // namespace supple::engine::music_code

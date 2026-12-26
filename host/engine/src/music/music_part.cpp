// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A part is a fixed reading of a MIDI performance. Only an explicit
// request for a live item replaces it. Following and loops are resolved
// before Lua sees the notes and before a take goes into project history.
#include "midi/heard_midi.h"
#include "music/music_publish.h"
#include "supple/engine/music.h"
#include "supple/model/active_take.h"
#include "supple/model/follow.h"

#include <algorithm>
#include <cmath>

namespace supple::engine::music_code {
namespace {
using Part = model::MusicPart;
Error partError(std::string message,
                std::string hint = "choose a MIDI item for the part or use none to clear it") {
    return Error("music.part", std::move(message), "/part", std::move(hint));
}

const Part* savedPart(const model::Session& s, Id id) {
    const auto* take = id.kind == model::Kind::Take ? s.takes.find(id) : nullptr;
    const auto* curve = id.kind == model::Kind::AutoItem ? s.autoItems.find(id) : nullptr;
    const auto* recipe = take && take->music     ? &*take->music
                         : curve && curve->music ? &*curve->music
                                                 : nullptr;
    return recipe && recipe->part ? &*recipe->part : nullptr;
}

struct Source {
    const model::Item* item;
    const model::Take* take;
    const model::MidiSource* midi;
    explicit operator bool() const { return midi != nullptr; }
    bool operator==(const Source&) const = default;
};

Source origin(const model::Session& s, Id id) {
    const auto* item = s.items.find(id);
    const auto* take = model::activeTake(s, item);
    const auto* midi = take && take->source ? s.midi.find(*take->source) : nullptr;
    return {item, take, midi};
}

Result<Part> capture(const model::Session& s, Id id) {
    const auto source = origin(s, id);
    if (!source) return partError("the part needs an active MIDI take");
    const auto length = model::itemLengthBeats(s, *source.item);
    // Converting a time-based span through the tempo map and back can
    // leave a few ulps at the limit. Validate the tick count we store.
    const auto ticks = length > 0 && length < 4097 ? std::llround(length * 960) : 0;
    if (ticks < 1 || ticks > 4096 * 960)
        return partError("the MIDI item is too short or too long for a part",
                         "choose a part of one tick to 4096 beats");
    Part result;
    result.item = id;
    auto& seq = result.sequence;
    seq.ppq = 960;
    seq.length = ticks;
    // Ask for one too many so even a tiny looping clip cannot make us
    // allocate an enormous list before reporting the limit.
    seq.notes = model::soundingNoteList(s, id, seq.ppq, nullptr, music::kPartLimit + 1);
    if (seq.notes.size() > music::kPartLimit)
        return partError("the MIDI part sounds more than 4096 notes",
                         "split or shorten the item, including its repetitions");
    detail::HeardControlsOnly controls{music::kPartLimit + 1};
    detail::heardMidi(s, *source.item, *source.take, source.midi->sequence, 0., seq, &controls);
    if (seq.controls.size() > music::kPartLimit)
        return partError("the MIDI part contains more than 4096 controller events",
                         "shorten the item or thin the controller changes");
    result.ignoredSysex = controls.ignoredSysex;
    if (source.take->follow != model::ClipFollow::None)
        model::followPressures(seq.controls, model::soundingNotes(s, id, -1e18, 1e18),
                               model::itemSpan(s, *source.item).startBeat, seq.ppq);
    // An event strictly inside the item can round onto its right edge.
    // Keep a one-tick attack, as the engine keeps a one-sample attack.
    result.ignoredTurns = static_cast<int>(seq.clearTurns());
    for (auto& n : seq.notes) {
        n.start = std::clamp<std::int64_t>(n.start, 0, seq.length - 1);
        n.length = std::clamp<std::int64_t>(n.length, 1, seq.length - n.start);
    }
    for (auto& c : seq.controls) {
        c.tick = std::clamp<std::int64_t>(c.tick, 0, seq.length - 1);
        if (c.kind != midi::ControlKind::CC && c.kind != midi::ControlKind::PolyPressure)
            c.number = 0;
    }
    seq.canonicalize();
    return result;
}

const char* state(const model::Session& s, const Part& part, PartHashes* cache, json::Value& out) {
    if (!part.item) return "detached";
    if (!s.items.find(*part.item)) return "missing";
    if (cache) {
        auto [it, first] = cache->try_emplace(*part.item);
        if (first) {
            if (auto live = capture(s, *part.item)) it->second = midiHash(live->sequence);
        }
        if (!it->second) return "unavailable";
        out["current_hash"] = *it->second;
        return *it->second == out["hash"].asString() ? "current" : "changed";
    }
    auto current = capture(s, *part.item);
    if (!current) return "unavailable";
    // Compare what a program can read. The ignored counts describe the
    // saved reading and say nothing about how its notes sound.
    return current->sequence == part.sequence ? "current" : "changed";
}
}  // namespace

PartReaders readers(const model::Session& song, Id item) {
    PartReaders result;
    std::optional<Part> reading;
    auto count = [&](const std::optional<model::MusicRecipe>& recipe) {
        if (!recipe || !recipe->part || recipe->part->item != item) return;
        if (result.total++ == 0) {
            if (auto current = capture(song, item)) {
                reading = std::move(*current);
                result.available = true;
            }
        }
        if (reading && reading->sequence != recipe->part->sequence) ++result.changed;
    };
    for (const auto& entry : song.items)
        if (const auto take = entry.value->activeTake; take && entry.id != item)
            count(song.takes.find(*take)->music);
    for (const auto& entry : song.autoItems) count(entry.value->music);
    return result;
}

json::Value describePart(const model::Session& s, const Part& part, bool justCaptured,
                         PartHashes* cache) {
    const auto& seq = part.sequence;
    auto out = json::Value::object({{"hash", midiHash(seq)},
                                    {"length", static_cast<double>(seq.length) / seq.ppq},
                                    {"notes", static_cast<std::int64_t>(seq.notes.size())},
                                    {"controls", static_cast<std::int64_t>(seq.controls.size())}});
    if (part.item) out["item"] = part.item->str();
    out["status"] = justCaptured ? "current" : state(s, part, cache, out);
    if (part.ignoredSysex) out["ignored_sysex"] = part.ignoredSysex;
    if (part.ignoredTurns) out["ignored_turns"] = part.ignoredTurns;
    return out;
}

Status bindPart(Request& work, const std::optional<std::string>& selector, bool useStart,
                bool useLength) {
    if (!selector) return {};
    auto& binding = work.recipe.part;
    if (*selector == "none") {
        binding.reset();
        return {};
    }
    constexpr std::string_view saved = "saved:";
    const bool reuse = selector->starts_with(saved);
    auto id = Id::parse(std::string_view(*selector).substr(reuse ? saved.size() : 0));
    if (!id || (reuse ? id->kind != model::Kind::Take && id->kind != model::Kind::AutoItem
                      : id->kind != model::Kind::Item))
        return partError(
            "unknown part reference",
            "use a MIDI item like it_1, a saved part like saved:tk_1 or saved:ai_1, or none");
    work.partRef = *id;
    const auto& s = work.snapshot;
    if (reuse) {
        const auto* part = savedPart(s, *id);
        if (!part) return partError("there is no saved part here");
        binding = *part;
        if (useLength)
            work.recipe.length = static_cast<double>(part->sequence.length) / part->sequence.ppq;
    } else {
        const auto source = origin(s, *id);
        if (!source) return partError("the part needs an active MIDI take");
        // The item supplies the default placement. Its actual note and
        // controller walks run with the program, off-thread for a job.
        if (useStart) work.position = model::itemSpan(s, *source.item).startBeat;
        // A time-based item can end between ticks. Match the period
        // used by capture so the last gate also fits in note(part()).
        if (useLength)
            work.recipe.length = std::round(model::itemLengthBeats(s, *source.item) * 960) / 960;
        binding.reset();
    }
    return {};
}

Status readPart(Request& work, const std::optional<std::string>& expected) {
    const bool fresh = work.partRef && work.partRef->kind == model::Kind::Item;
    if (fresh) {
        auto found = capture(work.snapshot, *work.partRef);
        if (!found) return found.error();
        work.recipe.part = std::move(*found);
    }
    if (work.recipe.part) work.partInfo = describePart(work.snapshot, *work.recipe.part, fresh);
    if (expected && (!work.partInfo || (*work.partInfo)["hash"].asString() != *expected))
        return Error("music.stale", "the MIDI part has changed", "/expect_part_hash",
                     "listen to the current part and check its hash before writing");
    return {};
}

bool partCurrent(const Request& work, const model::Session& now) {
    if (!work.partRef) return true;
    const auto ref = *work.partRef;
    if (ref.kind == model::Kind::Item) return origin(now, ref) == origin(work.snapshot, ref);
    const auto* part = savedPart(now, ref);
    return part && work.recipe.part && *part == *work.recipe.part;
}
}  // namespace supple::engine::music_code

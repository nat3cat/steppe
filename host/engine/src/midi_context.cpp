// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "midi_context.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>

#include "supple/model/context.h"
#include "supple/model/follow.h"
#include "supple/model/source_mapping.h"

namespace supple::engine::detail {

std::vector<double> soundingBeats(const model::Session& s, model::Id source, std::int64_t tick) {
    std::vector<double> beats;
    const model::MidiSource* midi = s.midi.find(source);
    if (!midi || midi->sequence.ppq <= 0) return beats;
    const midi::Sequence& seq = midi->sequence;
    const double sourceBeat = static_cast<double>(tick) / seq.ppq;
    const double loopBeats = static_cast<double>(seq.length) / seq.ppq;
    for (const auto& entry : s.items) {
        const model::Item& item = *entry.value;
        const model::Take* take = item.activeTake ? s.takes.find(*item.activeTake) : nullptr;
        if (!take || !take->source || *take->source != source) continue;
        const model::ItemSpan span = model::itemSpan(s, item);
        const double itemBeats = s.timeMap->beatAt(span.endSec) - span.startBeat;
        const double rate = take->playrate > 0 ? take->playrate : 1.0;
        const bool looping = item.loop && loopBeats > 0;
        const model::SourceBeatMapping mapping{take->startOffset, rate, loopBeats};
        if (looping && tick >= seq.length) continue;  // not in the loop: never heard
        const int reps = looping
                             ? 1 + static_cast<int>(std::floor(
                                       (itemBeats * rate + mapping.sourceOffset(true)) / loopBeats))
                             : 1;
        for (int pass = looping ? -1 : 0; pass < reps; ++pass) {
            const double on = mapping.itemBeat(sourceBeat, pass, looping);
            if (on < 0 || on >= itemBeats) continue;
            beats.push_back(span.startBeat + on);
        }
    }
    std::sort(beats.begin(), beats.end());
    beats.erase(std::unique(beats.begin(), beats.end()), beats.end());
    return beats;
}

Result<harmony::Key> parseKeyText(std::string_view text, const std::string& path) {
    const std::size_t space = text.find(' ');
    const auto tonic = harmony::parsePitchClass(text.substr(0, space));
    if (!tonic || space == std::string_view::npos)
        return Error("key.tonic", "'" + std::string(text) + "' is not a key", path,
                     "write a tonic and a scale, for example \"Eb major\" or \"F# minor\"");
    std::string scaleText(text.substr(space + 1));
    std::replace(scaleText.begin(), scaleText.end(), ' ', '_');
    const auto scale = harmony::parseScale(scaleText);
    if (!scale) {
        std::string list;
        for (auto sc : harmony::allScales())
            list += (list.empty() ? "" : ", ") + std::string(harmony::scaleName(sc));
        return Error("scale.unknown", "'" + scaleText + "' is not a scale", path,
                     "scales: " + list);
    }
    const harmony::Key key{*tonic, *scale};
    if (!harmony::keySupported(key))
        return Error("key.unsupported", std::string(text) + " needs a double accidental", path,
                     "use the enharmonic key (Ab major for G# major)");
    return key;
}

namespace {

// Where a note's key and chord are read, and what the errors say of it.
struct ContextReader {
    std::function<const model::ContextPoint*(double beat)> key, chord;
    std::function<std::string(double beat)> place;  // "beat 3 of the clip"
    std::string whose;                              // " of the clip", of its keys and chords
    std::string noKey, noChord;                     // hints: how to give one
    std::string repeats;                            // why one note has several places
    std::string oneKey, oneChord;                   // hints: how to have only one
};

// What `beats` agree on, of what is asked for.
Result<NoteContext> readContext(const ContextReader& r, const std::vector<double>& beats,
                                bool needKey, bool needChord, const std::string& path) {
    const auto unreadable = [&](const char* what, double beat, const std::string& words) {
        return std::string("the ") + what + " at " + r.place(beat) + " is '" + words +
               "', which this build cannot read";
    };
    NoteContext out;
    for (const double beat : beats) {
        NoteContext here;
        if (needKey) {
            const model::ContextPoint* point = r.key(beat);
            here.key = point ? model::parseKey(*point) : std::nullopt;
            if (!here.key)
                return Error("midi.no_key",
                             point ? unreadable("key", beat, model::keyWords(*point))
                                   : "no key holds at " + r.place(beat),
                             path, r.noKey);
        }
        if (needChord) {
            const model::ContextPoint* point = r.chord(beat);
            here.chord = point ? model::parseChordPoint(*point) : std::nullopt;
            if (!here.chord)
                return Error("midi.no_chord",
                             point && !point->symbol.empty()
                                 ? unreadable("chord", beat, point->symbol)
                                 : "no chord holds at " + r.place(beat),
                             path, r.noChord);
        }
        if (beat == beats.front()) out = here;
        const auto varies = [&](const char* how, const std::string& hint) {
            return Error("midi.context_varies",
                         std::string("this note sounds ") + how + r.whose + ": " +
                             r.place(beats.front()) + " and " + r.place(beat) + " (" + r.repeats +
                             ")",
                         path, hint);
        };
        if (here.key != out.key) return varies("in different keys", r.oneKey);
        if (here.chord != out.chord) return varies("over different chords", r.oneChord);
    }
    return out;
}

std::function<std::string(double)> beatOf(const char* what) {
    return [what](double beat) {
        char text[64];
        std::snprintf(text, sizeof text, "beat %.4g of the %s", beat, what);
        return std::string(text);
    };
}

}  // namespace

std::vector<double> clipSoundingBeats(const model::Clip& clip, const model::Take& take, int ppq,
                                      std::int64_t tick) {
    std::vector<double> beats;
    if (ppq <= 0 || !(clip.length > 0)) return beats;
    const model::SourceBeatMapping mapping{take.startOffset,
                                           take.playrate > 0 ? take.playrate : 1.0, 0};
    const double on = mapping.itemBeat(static_cast<double>(tick) / ppq);
    const bool looping = clip.loop.on && clip.loop.length > 0;
    const double from = looping ? clip.loop.start : 0.0;
    const double window = looping ? clip.loop.length : clip.length;
    const int passes = looping ? static_cast<int>(std::ceil(clip.length / window - 1e-9)) : 1;
    if (on < from || on >= from + window) return beats;
    for (int pass = 0; pass < passes; ++pass) {
        const double at = pass * window + on - from;
        if (at < clip.length) beats.push_back(at);
    }
    return beats;
}

Result<NoteContext> clipNoteContext(const model::Clip& clip, const model::Take& take, int ppq,
                                    std::int64_t tick, bool needKey, bool needChord,
                                    const std::string& path) {
    std::vector<double> beats = clipSoundingBeats(clip, take, ppq, tick);
    if (beats.empty()) {  // never played: where its content sits, kept inside the clip
        const double on = ppq > 0 ? (static_cast<double>(tick) / ppq - take.startOffset) /
                                        (take.playrate > 0 ? take.playrate : 1.0)
                                  : 0.0;
        beats.push_back(std::clamp(on, 0.0, std::max(0.0, clip.length - 1.0 / 960.0)));
    }
    const ContextReader reader{
        [&](double beat) { return model::keyPointAt(clip, beat); },
        [&](double beat) { return model::chordPointAt(clip, beat); },
        beatOf("clip"),
        " of the clip",
        "give the clip a context (clip.set {context} or {context_at}) or pass key",
        "give the clip a context with chords (clip.set {context} or {context_at}) or pass chord",
        "a loop pass",
        "pass key to say which one, or loop the clip over one key",
        "pass chord to say which one, or loop the clip over one chord"};
    return readContext(reader, beats, needKey, needChord, path);
}

Result<NoteContext> takeNoteContext(const model::Session& s, model::Id itemId, std::int64_t tick,
                                    bool needKey, bool needChord, const std::string& path) {
    const model::Item* item = s.items.find(itemId);
    const model::Take* take = item && item->activeTake ? s.takes.find(*item->activeTake) : nullptr;
    const model::MidiSource* source = take && take->source ? s.midi.find(*take->source) : nullptr;
    if (!source)
        return Error("midi.source", "the item's MIDI is missing from the model", path,
                     "reload the project, or undo to a version that has it");
    // The context beat of each place the note is heard, by pass; one that is never heard reads
    // where its content sits.
    std::vector<double> beats;
    for (const model::SoundingNote& h : model::soundingNotes(s, itemId, -1e18, 1e18))
        if (source->sequence.notes[h.note].start == tick) beats.push_back(h.contextBeat);
    if (beats.empty() && source->sequence.ppq > 0)
        beats.push_back(
            model::contextBeatOf(*take, static_cast<double>(tick) / source->sequence.ppq));
    const ContextReader reader{
        [&](double beat) { return model::contextKeyPointAt(take->context, beat); },
        [&](double beat) { return model::contextChordPointAt(take->context, beat); },
        beatOf("take's context"),
        " of the take's context",
        "give the take a context (take.set {context}) or pass key",
        "give the take a context with chords (take.set {context}) or pass chord",
        "a loop pass",
        "pass key to say which one, or loop the item over one key",
        "pass chord to say which one, or loop the item over one chord"};
    return readContext(reader, beats, needKey, needChord, path);
}

Result<NoteContext> noteContext(const model::Session& s, model::Id source, std::int64_t tick,
                                double fallbackBeat, bool needKey, bool needChord,
                                const std::string& path) {
    std::vector<double> beats = soundingBeats(s, source, tick);
    if (beats.empty()) beats.push_back(fallbackBeat);
    const auto point = [&](std::optional<model::Id> id) {
        return id ? s.context.find(*id) : nullptr;
    };
    const ContextReader reader{
        [&](double beat) { return point(model::keyPointAt(s, beat)); },
        [&](double beat) { return point(model::chordPointAt(s, beat)); },
        [&](double beat) {
            const auto at = s.timeMap->barBeat(beat);
            return "bar " + std::to_string(at.bar) + " beat " + std::to_string(at.beat + 1);
        },
        "",
        "pass key (for example \"C major\"), or set one with key.set",
        "pass chord (for example \"Cm7\"), set one with chord.set, or leave this note out of notes",
        "a loop pass or another item sharing this MIDI",
        "pass key to say which one, or make the item not loop or unshare it so every pass sees one "
        "key",
        "pass chord to say which one, or make the item not loop or unshare it so every pass sees "
        "one chord"};
    return readContext(reader, beats, needKey, needChord, path);
}

}  // namespace supple::engine::detail

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A player edits the performance, never a particular loop or source line.
// Compare against what that program actually wrote, without running it again.
#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <tuple>
#include "compiler.h"

namespace supple::music::detail {
namespace {
using Note = midi::Note;
using Notes = std::vector<Note>;
using Tick = std::int64_t;
constexpr Tick kNear = 120;  // one thirty-second note at 960 PPQ
// Look one sixteenth either side before treating a missing note as gone.
// In particular a straight offbeat moves 160 ticks under triplet swing.
constexpr Tick kCaution = 240;
constexpr Tick kMaxTicks = 4096 * 960;
constexpr std::size_t kMaxNotes = 32768;

struct Less {
    bool operator()(const Note& a, const Note& b) const {
        return std::tie(a.start, a.pitch, a.channel, a.length, a.velocity, a.offVelocity) <
               std::tie(b.start, b.pitch, b.channel, b.length, b.velocity, b.offVelocity);
    }
};
int address(const Note& n) { return n.channel * 128 + n.pitch; }
Tick end(const Note& n) { return n.start + std::max<Tick>(1, n.length); }

// The search is bounded even for many unisons or nested notes. Each
// bucket is in start order. A prefix maximum finds an overlapping note
// in one search without walking all the notes sustaining across it.
struct Index {
    struct Entry {
        const Note* note;
        const Note* longest;
    };
    std::map<int, std::vector<Entry>> groups;

    void insert(const Note& n, bool pitch = true) {
        auto& list = groups[pitch ? address(n) : n.channel];
        const auto* longest =
            list.empty() || end(*list.back().longest) < end(n) ? &n : list.back().longest;
        list.push_back({&n, longest});
    }
    const Note* unique(const Note& n, Tick distance) const {
        const auto group = groups.find(address(n));
        if (group == groups.end()) return nullptr;
        const auto& list = group->second;
        auto it =
            std::lower_bound(list.begin(), list.end(), n.start - distance,
                             [](const Entry& a, Tick start) { return a.note->start < start; });
        if (it == list.end() || it->note->start > n.start + distance) return nullptr;
        const auto* hit = it->note;
        if (++it != list.end() && it->note->start <= n.start + distance) return nullptr;
        return hit;
    }
    size_t rank(const Note& n) const {
        const auto& list = groups.at(address(n));
        return static_cast<size_t>(
            std::lower_bound(list.begin(), list.end(), n.start,
                             [](const Entry& a, Tick start) { return a.note->start < start; }) -
            list.begin());
    }
    const Note* nearby(const Note& n, Tick period) const {
        const auto group = groups.find(address(n));
        if (group == groups.end()) return nullptr;
        const auto& list = group->second;
        auto near = [&](Tick tick) -> const Note* {
            auto it =
                std::lower_bound(list.begin(), list.end(), tick - kCaution,
                                 [](const Entry& a, Tick start) { return a.note->start < start; });
            return it != list.end() && it->note->start <= tick + kCaution ? it->note : nullptr;
        };
        if (const auto* hit = near(n.start)) return hit;
        if (period > 0 && n.start < period) {
            if (n.start <= kCaution)
                if (const auto* hit = near(n.start + period)) return hit;
            if (period - n.start <= kCaution) return near(n.start - period);
        }
        return nullptr;
    }
    const Note* overlap(const Note& n, bool pitch) const {
        const auto group = groups.find(pitch ? address(n) : n.channel);
        if (group == groups.end()) return nullptr;
        const auto& list = group->second;
        auto it =
            std::lower_bound(list.begin(), list.end(), end(n),
                             [](const Entry& a, Tick finish) { return a.note->start < finish; });
        if (it == list.begin()) return nullptr;
        const auto* other = std::prev(it)->longest;
        return end(*other) > n.start ? other : nullptr;
    }
};

using Correspondence = std::map<const Note*, const Note*>;
using Claimed = std::set<const Note*>;

// Protect unchanged chord neighbours before trying any looser match.
// Within each pass, a note must be the only choice in both directions.
Correspondence pairNotes(const Notes& old, const Notes& fresh, Claimed& used,
                         bool additions = false) {
    Correspondence pairs;
    for (const auto& n : old) {
        const auto it = std::lower_bound(fresh.begin(), fresh.end(), n, Less{});
        if (it != fresh.end() && *it == n && used.insert(&*it).second) pairs.emplace(&n, &*it);
    }
    for (const Tick distance : {Tick(0), kNear}) {
        Index before, after;
        for (const auto& n : old)
            if (!pairs.contains(&n)) before.insert(n);
        for (const auto& n : fresh)
            if (!used.contains(&n)) after.insert(n);
        for (const auto& n : old)
            if (!pairs.contains(&n)) {
                const auto* hit = after.unique(n, distance);
                if (!hit || before.unique(*hit, distance) != &n) continue;
                // A 120-tick move can sit only 121 ticks from the
                // wrong neighbour. Compare both distances, even when
                // the two rolls still have the same number of notes.
                if (distance) {
                    const auto clearance = before.rank(n) == after.rank(*hit)
                                               ? 2 * std::abs(n.start - hit->start)
                                               : kCaution;
                    if (!before.unique(*hit, clearance) || !after.unique(n, clearance)) continue;
                }
                // Short, distinct strikes on the same pad can be a flam.
                if (additions && (hit->start >= end(n) || n.start >= end(*hit))) continue;
                pairs.emplace(&n, hit);
                used.insert(hit);
            }
    }
    return pairs;
}

bool bounded(const midi::Sequence& seq) {
    if (seq.ppq != 960 || seq.length < 0 || seq.length > kMaxTicks ||
        seq.notes.size() > kMaxNotes || seq.controls.size() > 65536 || seq.sysex.size() > 16384)
        return false;
    for (const auto& n : seq.notes) {
        if (n.start < 0 || n.length < 0 || n.start > kMaxTicks || n.length > kMaxTicks - n.start ||
            n.channel > 15 || n.pitch > 127 || n.velocity > 127 || n.offVelocity > 127)
            return false;
    }
    std::size_t bytes = 0;
    for (const auto& x : seq.sysex) {
        if (x.bytes.size() > 4 * 1024 * 1024 - bytes) return false;
        bytes += x.bytes.size();
    }
    return true;
}

std::string describeNote(const Note& n) {
    return "key " + std::to_string(n.pitch) + " on channel " + std::to_string(n.channel + 1) +
           " at tick " + std::to_string(n.start);
}

using Lines = std::map<Note, int, Less>;

Status merge(const EditedMidi& edits, const Lines& lines, CarriedMidi& stats, midi::Sequence& dest,
             Notes& added) {
    const auto& base = edits.generated;
    const auto& played = edits.played;
    const auto& fresh = stats.generated;
    if (!bounded(base) || !bounded(played) || base.length != fresh.length || base.notes.empty() ||
        !base.controls.empty() || !base.sysex.empty())
        return Error("music.edits", "the original and edited notes need compatible 960 PPQ sources",
                     "/edits",
                     "keep the previous take and request a new one with edits set to leave");
    // A file or an importer may have supplied notes out of start order.
    auto original = base.notes, current = played.notes;
    std::sort(original.begin(), original.end(), Less{});
    std::sort(current.begin(), current.end(), Less{});
    original.erase(std::unique(original.begin(), original.end()), original.end());
    current.erase(std::unique(current.begin(), current.end()), current.end());
    std::set_difference(current.begin(), current.end(), original.begin(), original.end(),
                        std::back_inserter(added), Less{});
    stats.added = static_cast<int>(added.size());
    Claimed used;
    const auto paired = pairNotes(original, fresh.notes, used);
    Claimed omit;
    Notes unmatched;
    for (const auto& old : original) {
        if (std::binary_search(current.begin(), current.end(), old, Less{})) continue;
        ++stats.removed;
        if (const auto match = paired.find(&old); match != paired.end())
            omit.insert(match->second);
        else
            unmatched.push_back(old);
    }
    // Only newly introduced notes can stand for a player's addition. A
    // deliberate flam next to an unchanged generated note stays a flam.
    const auto absorbed = pairNotes(added, fresh.notes, used, true);
    for (const auto& [manual, n] : absorbed) {
        (void)manual;
        omit.insert(n);
    }
    stats.absorbed = static_cast<int>(absorbed.size());

    Index channels, keys;
    for (const auto& n : fresh.notes)
        if (!used.contains(&n)) {
            channels.insert(n, false);
            keys.insert(n);
        }
    auto conflict = [&](const char* kind, const Note& old, const Note& next) {
        auto error = Error(
            "music.edits.conflict",
            std::string(kind) + describeNote(old) + " conflicts with new " + describeNote(next),
            "/edits", "revise this passage or choose leave for a separate clean take");
        if (auto loc = lines.find(next); loc != lines.end()) error.loc = SourceLoc{loc->second, 1};
        return error;
    };
    const auto period = edits.loop ? played.length : Tick{0};
    // A displaced deletion must have no other unpaired attack nearby
    // on either side. Otherwise the code may have dropped one hit and
    // slipped the next into its place.
    Index unpaired;
    for (const auto& n : original)
        if (!paired.contains(&n)) unpaired.insert(n);
    for (const auto& [old, next] : paired) {
        if (old->start == next->start || !omit.contains(next)) continue;
        if (const auto* rival = keys.nearby(*old, period))
            return conflict("removed ", *old, *rival);
        if (unpaired.nearby(*next, period)) return conflict("removed ", *old, *next);
    }
    for (const auto& n : unmatched) {
        if (const auto* other = channels.overlap(n, false)) return conflict("removed ", n, *other);
        if (const auto* other = keys.nearby(n, period)) return conflict("removed ", n, *other);
    }
    for (const auto& n : added)
        if (const auto* other = keys.overlap(n, true)) return conflict("played ", n, *other);

    // Exact matches can stay next to a player's flam. A changed onset
    // or gate must not newly occupy any part of the player's own note.
    Index manual;
    for (const auto& n : added) manual.insert(n);
    for (const auto& old : original) {
        const auto match = paired.find(&old);
        if (match == paired.end() || omit.contains(match->second)) continue;
        const auto& n = *match->second;
        auto intrudes = [&](Tick from, Tick to) -> const Note* {
            if (from >= to) return nullptr;
            Note interval = n;
            interval.start = from;
            interval.length = to - from;
            return manual.overlap(interval, true);
        };
        if (const auto* other = intrudes(n.start, std::min(old.start, end(n))))
            return conflict("played ", *other, n);
        if (const auto* other = intrudes(std::max(n.start, end(old)), end(n)))
            return conflict("played ", *other, n);
    }

    dest = played;
    dest.notes.clear();
    for (const auto& n : fresh.notes)
        if (!omit.contains(&n)) {
            if (n.start + n.length > played.length) {
                auto error =
                    Error("music.edits.conflict",
                          "new " + describeNote(n) + " runs past the played period", "/edits",
                          "shorten the note or choose leave to use the score's length");
                if (auto loc = lines.find(n); loc != lines.end())
                    error.loc = SourceLoc{loc->second, 1};
                return error;
            }
            dest.notes.push_back(n);
        }
    dest.notes.insert(dest.notes.end(), added.begin(), added.end());
    std::sort(dest.notes.begin(), dest.notes.end(), Less{});
    dest.notes.erase(std::unique(dest.notes.begin(), dest.notes.end()), dest.notes.end());
    if (dest.notes.size() > kMaxNotes)
        return Error("music.edits", "too many notes for one merged take", "/edits",
                     "keep at most 32768 notes, or leave the edits on the previous take");
    stats.codeNotes = static_cast<int>(dest.notes.size() - added.size());
    stats.unchanged = dest == played;
    return {};
}
}  // namespace

Status finishMidi(Builder& b) {
    auto& score = b.plan.score;
    // A score can schedule the bass after the melody. The event address
    // stays in source order, but midi.edit addresses the written sequence.
    const auto scheduled = score.midi->notes;
    score.midi->canonicalize();
    if (!b.context.edits) {
        const auto& notes = score.midi->notes;
        for (size_t i = 0; i < scheduled.size(); ++i) {
            auto at = std::lower_bound(notes.begin(), notes.end(), scheduled[i], Less{});
            score.events[i].noteIndex = static_cast<int>(at - notes.begin());
        }
        return {};
    }
    Lines lines;
    for (size_t i = 0; i < scheduled.size(); ++i) lines.emplace(scheduled[i], score.events[i].line);
    auto& edits = score.edits.emplace();
    edits.generated = std::move(*score.midi);
    auto& dest = *score.midi;
    Notes added;
    SUPPLE_TRY(merge(*b.context.edits, lines, edits, dest, added));
    if (b.cancelled && b.cancelled())
        return Error("job.cancelled", "MIDI comparison cancelled", {}, "retry when ready");

    // The piano roll, mix and dry reference must describe the same strikes.
    // Preserve the note's authored line only for notes the new code supplied.
    b.plan.eventVoice.clear();
    b.plan.noteOff.clear();
    b.plan.unison.clear();
    b.unisons.clear();
    score.events.clear();
    const auto release = time::samplesAt(b.plan.voices[b.midiVoice].release, score.sampleRate);
    Tick last = dest.length;
    for (const auto& n : dest.notes) last = std::max(last, n.start + n.length);
    score.frames = std::max<std::int64_t>(1, b.frame(static_cast<double>(last) / 960));
    for (const auto& n : dest.notes) {
        const double beat = static_cast<double>(n.start) / 960;
        const auto first = b.frame(beat),
                   off = b.frame(static_cast<double>(n.start + n.length) / 960);
        const auto origin = lines.find(n);
        const bool byHand =
            origin == lines.end() || std::binary_search(added.begin(), added.end(), n, Less{});
        const double velocity = n.velocity / 127.;
        Event event{beat,
                    static_cast<double>(n.length) / 960,
                    n.pitch,
                    .17 * velocity,
                    0,
                    velocity,
                    byHand ? 0 : origin->second,
                    {},
                    first,
                    std::min(score.frames, off + release)};
        event.channel = n.channel + 1;
        event.releaseVelocity = n.offVelocity;
        event.byHand = byHand;
        event.noteIndex = static_cast<int>(score.events.size());
        score.events.push_back(std::move(event));
        b.plan.unison.push_back(b.unisons[{first, n.pitch}]++);
        b.plan.eventVoice.push_back(b.midiVoice);
        b.plan.noteOff.push_back(off);
    }
    return {};
}
}  // namespace supple::music::detail

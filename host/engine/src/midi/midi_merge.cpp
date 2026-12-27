// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <algorithm>
#include <cmath>
#include <iterator>
#include <optional>
#include <tuple>

#include "commands/command_helpers.h"
#include "midi/heard_midi.h"
#include "supple/json/write.h"
#include "supple/midi/parameter_order.h"
#include "supple/model/follow.h"
#include "supple/model/note_gain.h"
#include "supple/model/source_mapping.h"
#include "supple/model/take_copy.h"

namespace supple::engine::detail {

namespace {
void writeControls(std::vector<PlayedControl> played, midi::Sequence& out) {
    joinEdges(played);
    for (const PlayedControl& p : played) {
        out.controls.push_back(p.control);
        out.controls.back().tick = p.at;
    }
    midi::spreadParameters(out.controls);
}
}  // namespace

void heardMidi(const model::Session& s, const model::Item& it, const model::Take& take,
               const midi::Sequence& seq, double shift, midi::Sequence& out,
               HeardControlsOnly* controlsOnly, std::vector<PlayedControl>* played) {
    const model::ItemSpan span = model::itemSpan(s, it);
    const double itemBeats = s.timeMap->beatAt(span.endSec) - span.startBeat;
    const double rate = take.playrate > 0 ? take.playrate : 1.0;
    const double loopBeats = seq.ppq > 0 ? static_cast<double>(seq.length) / seq.ppq : 0.0;
    const bool looping = it.loop && loopBeats > 0;
    const model::SourceBeatMapping mapping{take.startOffset, rate, loopBeats};
    const int reps = looping
                         ? 1 + static_cast<int>(std::floor(
                                   (itemBeats * rate + mapping.sourceOffset(looping)) / loopBeats))
                         : 1;
    auto tick = [&](double beat) { return std::llround((beat + shift) * out.ppq); };
    auto beat = [&](std::int64_t t, int pass) {
        return mapping.itemBeat(static_cast<double>(t) / seq.ppq, pass, looping);
    };
    for (int k = looping ? -1 : 0; k < reps; ++k) {
        if (!controlsOnly)
            for (const midi::Note& n : seq.notes) {
                if (looping && n.start >= seq.length) continue;
                double on = beat(n.start, k);
                const double off = std::min(itemBeats, beat(n.start + n.length, k));
                if (on >= itemBeats) continue;
                if (on < 0) {
                    if (off <= 0) continue;
                    on = 0;  // held into the item's start
                }
                midi::Note note = n;
                note.start = tick(on);
                note.length = std::max<std::int64_t>(0, tick(off) - note.start);
                out.notes.push_back(note);
            }
        for (const midi::Sysex& x : seq.sysex) {
            if (looping && x.tick >= seq.length) continue;
            const double at = beat(x.tick, k);
            if (at < 0 || at >= itemBeats) continue;
            if (controlsOnly) {
                ++controlsOnly->ignoredSysex;
                continue;
            }
            midi::Sysex sysex = x;
            sysex.tick = tick(at);
            out.sysex.push_back(std::move(sysex));
        }
    }
    std::vector<PlayedControl> own;
    std::vector<PlayedControl>& controls = played ? *played : own;
    const std::size_t others = controls.size();
    placeControls(
        seq, mapping, looping, itemBeats, [&](double at, const midi::Control& c, Moves moves) {
            if (at >= itemBeats && moves != Moves::End) return Placed::Past;
            if (controlsOnly && controls.size() - others >= controlsOnly->limit)
                return Placed::Enough;
            // What isn't a note's own pressure comes before the notes of its tick.
            const bool after = moves == Moves::OnNotes && c.kind != midi::ControlKind::PolyPressure;
            controls.push_back({tick(at) + (after ? 1 : 0), c, 0, moves});
            return Placed::Within;
        });
    if (!played) writeControls(std::move(own), out);
}

namespace {

Error refuse(std::string message) {
    return Error("item.consolidate_midi", std::move(message), "/items",
                 "give MIDI items on one track, or one item with several MIDI takes");
}
Error refuseFollow(std::string message) {
    return Error("item.follow_merge", std::move(message), "/items",
                 "take.bake the following takes first, then consolidate");
}

double roundToGrid(double beat) { return std::round(beat * 960.0) / 960.0; }

// The merged item starts where the earliest one does and keeps its id. What
// sounds is preserved: takes that all follow in one mode merge into a take that
// follows in it, with each source's context carried over; others are refused.
class MidiMerger {
  public:
    MidiMerger(const model::Session& s, model::EditTxn& txn, const std::vector<Id>& ids,
               std::optional<double> from)
        : s_(s), txn_(txn), ids_(ids), from_(from), lone_(ids.size() == 1) {}

    Status run() {
        SUPPLE_TRY(readParts());
        SUPPLE_TRY(readFollow());
        findSpan();
        const auto gainOf = [&](const Part& p) {
            return model::noteGain(item(p.item).gainDb, take(p.take));
        };
        writeGain_ = std::ranges::any_of(
            parts_, [&](const Part& p) { return gainOf(p) != gainOf({base_, heard_}); });
        if (follows()) {
            readLeadIn();
            SUPPLE_TRY(readContext());
        }
        SUPPLE_TRY(write(merge()));
        return follows() ? checkSound() : Status{};
    }

  private:
    struct Part {
        Id item, take;
    };
    const model::Item& item(Id id) const { return *s_.items.find(id); }
    const model::Take& take(Id id) const { return *s_.takes.find(id); }
    double startOf(Id id) const { return model::itemSpan(s_, item(id)).startBeat; }
    bool follows() const { return follow_ != model::ClipFollow::None; }

    // Each item's heard take, or one item's every take.
    Status readParts() {
        if (ids_.empty()) return refuse("no items");
        for (const Id id : ids_) {
            const model::Item* it = s_.items.find(id);
            if (!it) return refuse("no item " + id.str());
            SUPPLE_TRY(checkUnlocked(s_, id, "/items"));
            if (it->track != item(ids_.front()).track)
                return refuse("the items are on different tracks");
            std::vector<Id> takes;
            if (lone_)
                takes = it->takes;
            else if (it->activeTake)
                takes = {*it->activeTake};
            if (takes.empty()) return refuse(id.str() + " has no take");
            for (const Id t : takes) {
                const model::Take* source = s_.takes.find(t);
                if (!source || !model::takeIsMidi(*source) || !s_.midi.find(*source->source))
                    return refuse(id.str() + " is not MIDI");
                parts_.push_back({id, t});
            }
        }
        if (parts_.size() < 2 && !from_) return refuse("one item with one take: nothing to merge");
        return {};
    }

    Status readFollow() {
        const auto word = [](model::ClipFollow f) {
            return f == model::ClipFollow::Chords ? "chords" : "key";
        };
        const auto followOf = [&](const Part& p) { return take(p.take).follow; };
        follow_ = followOf(parts_.front());
        if (std::ranges::all_of(parts_, [&](const Part& p) { return followOf(p) == follow_; }))
            return {};
        for (const Part& p : parts_)
            if (followOf(p) == model::ClipFollow::None || !follows())
                return refuseFollow(
                    "some of the takes follow the project's context and some do not, so merging "
                    "would change how some notes sound");
        const auto other =
            std::ranges::find_if(parts_, [&](const Part& p) { return followOf(p) != follow_; });
        return refuseFollow(other->item.str() + " follows by " + word(followOf(*other)) +
                            " and the others by " + word(follow_));
    }

    void findSpan() {
        base_ = *std::ranges::min_element(ids_, {}, [&](Id id) { return startOf(id); });
        last_ = *std::ranges::max_element(ids_, {},
                                          [&](Id id) { return model::itemEndBeat(s_, item(id)); });
        start_ = std::min(startOf(base_), from_.value_or(startOf(base_)));
        end_ = model::itemEndBeat(s_, item(last_));
        heard_ = item(base_).activeTake.value_or(item(base_).takes.front());
    }

    // A note of the first source that is chased at its start keeps its true start,
    // before the result's: the lead-in, in beats.
    void readLeadIn() {
        baseNotes_ = model::soundingNotes(s_, base_, -1e18, 1e18);
        double lead = 0;
        for (const auto& note : baseNotes_) lead = std::max(lead, start_ - note.songBeat);
        leadIn_ = std::ceil(std::max(0.0, lead - 1e-9) * 960.0) / 960.0;
    }

    // The takes' contexts over what they play, on the result's source beats. A lone
    // item's layered takes read from the lead-in on one axis and must all agree.
    Status readContext() {
        std::vector<Part> order = parts_;
        std::ranges::stable_sort(order, {}, [&](const Part& p) { return startOf(p.item); });
        for (const Part& p : order) {
            auto points = contextOf(p);
            if (!points) return std::move(points).error();
            if (lone_) {
                if (&p == &order.front())
                    context_ = std::move(*points);
                else if (!sameContext(*points, context_))
                    return refuseFollow(p.take.str() +
                                        " has a different context from the item's other takes over "
                                        "its span, so layering them would change how some notes "
                                        "sound");
                continue;
            }
            // A later source's point at a beat replaces an earlier one's of its type.
            for (model::ContextPoint& point : *points) {
                std::erase_if(context_, [&](const model::ContextPoint& q) {
                    return q.beat == point.beat && q.type == point.type;
                });
                context_.push_back(std::move(point));
            }
        }
        std::ranges::stable_sort(
            context_, {}, [](const model::ContextPoint& p) { return std::pair{p.beat, p.type}; });
        return {};
    }
    static bool sameContext(const std::vector<model::ContextPoint>& a,
                            const std::vector<model::ContextPoint>& b) {
        const auto key = [](const model::ContextPoint& p) {
            return std::tie(p.beat, p.type, p.tonic, p.scale, p.symbol);
        };
        return std::ranges::equal(a, b, {}, key, key);
    }
    Result<std::vector<model::ContextPoint>> contextOf(const Part& p) const {
        const model::Take& t = take(p.take);
        const double rate = t.playrate > 0 ? t.playrate : 1.0;
        const bool lead = lone_ || p.item == base_;
        const double from = t.contextPhase + t.startOffset;
        bool cut = false;
        auto points =
            model::contextOver(t, from - (lead ? (leadIn_ + startOf(p.item) - start_) * rate : 0.0),
                               from + model::itemLengthBeats(s_, item(p.item)) * rate, &cut);
        if (cut)
            return refuseFollow(p.take.str() +
                                " has a context too long to carry into the result (more points "
                                "than a take holds)");
        const double origin = lead ? 0.0 : leadIn_ + (startOf(p.item) - start_);
        for (model::ContextPoint& point : points)
            point.beat = roundToGrid(origin + point.beat / rate);
        return points;
    }

    midi::Sequence merge() const {
        midi::Sequence out;
        out.ppq = 960;
        std::vector<PlayedControl> controls;
        for (const Part& p : parts_) {
            const midi::Sequence& source = s_.midi.find(*take(p.take).source)->sequence;
            const double shift = startOf(p.item) - start_ + leadIn_;
            const std::size_t before = out.notes.size(), others = controls.size();
            if (follows() && p.item == base_ && p.take == heard_)
                addWithLeadIn(source, shift, out, controls);
            else
                heardMidi(s_, item(p.item), take(p.take), source, shift, out, nullptr, &controls);
            for (std::size_t i = others; i < controls.size(); ++i)
                controls[i].item = static_cast<std::uint64_t>(&p - parts_.data());
            if (!writeGain_) continue;
            const double gain = model::noteGain(item(p.item).gainDb, take(p.take));
            if (gain == 0) out.notes.resize(before);
            for (std::size_t i = before; i < out.notes.size(); ++i)
                out.notes[i].velocity = static_cast<std::uint8_t>(
                    std::lround(model::noteStrength(out.notes[i].velocity, gain) * 127));
        }
        writeControls(std::move(controls), out);
        out.length = std::llround((end_ - start_ + leadIn_) * out.ppq);
        out.canonicalize();
        return out;
    }
    // The first source's notes at their true starts; its controls and sysex as
    // heardMidi places them.
    void addWithLeadIn(const midi::Sequence& source, double shift, midi::Sequence& out,
                       std::vector<PlayedControl>& controls) const {
        midi::Sequence placed;
        placed.ppq = out.ppq;
        heardMidi(s_, item(base_), take(heard_), source, shift, placed, nullptr, &controls);
        out.sysex.insert(out.sysex.end(), placed.sysex.begin(), placed.sysex.end());
        for (const auto& h : baseNotes_) {
            midi::Note note = source.notes[h.note];
            note.start = std::llround((h.songBeat - start_ + leadIn_) * out.ppq);
            note.length =
                std::max<std::int64_t>(0, std::llround((h.endBeat - h.songBeat) * out.ppq));
            out.notes.push_back(note);
        }
    }

    Status write(midi::Sequence merged) {
        model::Take result = take(heard_);
        result.music.reset();  // the merged notes have several sources
        result.rackCapture.reset();
        result.source =
            txn_.create(model::MidiSource{std::move(merged), false}, take(heard_).source);
        result.startOffset = leadIn_;
        result.playrate = 1;
        // Without a follow the notes sit at places the old context did not describe.
        result.context = std::move(context_);
        result.contextPeriod.reset();
        result.contextPhase = 0.0;
        result.follow = follow_;
        model::fitTakeContext(result, model::TakeHome::Item);
        if (writeGain_) result.gainDb = 0;
        result.stretchMarkers.clear();
        result.transients.reset();
        result.warpPeers.clear();
        auto copied = copyTake(s_, txn_, heard_, std::move(result));
        if (!copied) return std::move(copied).error();
        model::Item kept = item(base_);
        kept.takes = {*copied};
        kept.activeTake = *copied;
        kept.loop = false;
        if (writeGain_) kept.gainDb = 0;
        kept.fadeOut = item(last_).fadeOut;
        model::placeItem(s_, kept, start_, end_ - start_);
        for (const Id id : ids_) {
            const auto& takes = item(id).takes;
            SUPPLE_TRY(checkTakesLeave(s_, takes, "/items"));
            if (id == base_)
                model::removeTakes(txn_, takes);
            else
                model::removeItem(txn_, id);
        }
        txn_.put<model::Item>(base_, std::move(kept));
        return {};
    }

    struct Heard {
        std::int64_t tick;
        int channel, pitch;
        Id item;
        double beat;
        auto key() const { return std::tie(tick, channel, pitch); }
        bool operator<(const Heard& o) const { return key() < o.key(); }
    };
    static void addHeard(const model::Session& s, Id id, std::vector<Heard>& out) {
        const model::Item& it = *s.items.find(id);
        if (model::noteGain(it.gainDb, *s.takes.find(*it.activeTake)) == 0) return;
        const double start = model::itemSpan(s, *s.items.find(id)).startBeat;
        for (const model::SoundingNote& h : model::soundingNotes(s, id, -1e18, 1e18)) {
            const double beat = std::max(h.songBeat, start);
            out.push_back({std::llround(beat * 960.0), h.channel + 1,
                           h.channel == 9 ? h.written : h.sounds.pitch, id, beat});
        }
    }
    // Every heard note's start, channel and sounding pitch as before. A lone item's
    // layered takes add notes by design, so there the heard take's must be among them.
    Status checkSound() const {
        std::vector<Heard> before, after;
        for (const Id id : ids_) addHeard(s_, id, before);
        addHeard(txn_.preview(), base_, after);
        std::sort(before.begin(), before.end());
        std::sort(after.begin(), after.end());
        const auto firstOnly = [](const std::vector<Heard>& a, const std::vector<Heard>& b) {
            std::vector<Heard> only;
            std::set_difference(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(only));
            return only.empty() ? std::optional<Heard>() : only.front();
        };
        if (const auto missing = firstOnly(before, after))
            return refuseFollow("merging would change how the note at beat " +
                                json::formatDouble(missing->beat) + " of " + missing->item.str() +
                                " sounds");
        if (lone_) return {};
        if (const auto extra = firstOnly(after, before))
            return refuseFollow("merging would add a sounding note at beat " +
                                json::formatDouble(extra->beat) + " of " + base_.str());
        return {};
    }

    const model::Session& s_;
    model::EditTxn& txn_;
    const std::vector<Id>& ids_;
    const std::optional<double> from_;
    const bool lone_;
    std::vector<Part> parts_;
    model::ClipFollow follow_ = model::ClipFollow::None;  // every take's
    Id base_, last_, heard_;  // the earliest item, the one that ends last, base's heard take
    double start_ = 0, end_ = 0, leadIn_ = 0;
    bool writeGain_ = false;  // their gains differ, and the result has one: they go into its notes
    std::vector<model::SoundingNote> baseNotes_;
    std::vector<model::ContextPoint> context_;
};

}  // namespace

Status mergeMidi(const model::Session& s, model::EditTxn& txn, const std::vector<Id>& ids,
                 std::optional<double> from) {
    return MidiMerger(s, txn, ids, from).run();
}

}  // namespace supple::engine::detail

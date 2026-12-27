// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// take.bake: writes what a following take sounds as into its notes.
#include <algorithm>
#include <cmath>
#include <map>

#include "commands/command_helpers.h"
#include "launcher/clip_context.h"
#include "launcher/clip_follow.h"
#include "midi/heard_midi.h"
#include "music/music_midi.h"
#include "supple/midi/midi.h"
#include "supple/model/follow.h"
#include "supple/model/struck_keys.h"
#include "supple/model/take_owner.h"

namespace supple::engine {
namespace {

// One heard note as a bake wrote it: the pitch it was written as, where it is heard (in 1/960
// beats of the song) and the pitch it sounded as.
struct BakedPitch {
    std::int64_t was = 0, at = 0, pitch = 0;
};
struct TakeBakeArgs {
    std::string take;
    // What history records, so a replay on another branch writes what the user heard: each heard
    // note, in `soundingNotes` order, with the note it was written as and where. A replay that
    // finds other notes there is refused (take.bake_replay). Leave it out: the command reads it.
    std::optional<std::vector<BakedPitch>> pitches;
};
struct TakeBakeResult {
    detail::FollowedInfo followed;
    bool unrolled = false;
};

schema::Schema<TakeBakeArgs> takeBakeArgsSchema() {
    return schema::object<TakeBakeArgs>("take_bake_args")
        .field("take", &TakeBakeArgs::take, idArg("tk", "Take"))
        .field(
            "pitches", &TakeBakeArgs::pitches,
            schema::arrayOf(schema::object<BakedPitch>("baked_pitch")
                                .field("was", &BakedPitch::was, schema::integer().range(0, 127))
                                .field("at", &BakedPitch::at)
                                .field("pitch", &BakedPitch::pitch, schema::integer().range(0, 127))
                                .build())
                .doc("Recorded by history, not given: each heard note's written pitch, where "
                     "it is heard and the pitch it sounded as, so a replay writes what was "
                     "heard. A replay that finds other notes is take.bake_replay."))
        .build();
}

class TakeBaker {
  public:
    TakeBaker(const TakeBakeArgs& args, Context& ctx)
        : args_(args), ctx_(ctx), app_(app(ctx)), s_(app_.view()) {}

    Result<TakeBakeResult> run() {
        SUPPLE_TRY(find());
        // What sounds, and the answer, read before anything is written.
        std::vector<detail::ClipNote> notes;
        TakeBakeResult result;
        result.followed = detail::followedBlock(s_, owner_, "/take", notes);
        heard_ = model::soundingNotes(s_, owner_, -1e18, 1e18);
        auto baked = bakedPitches();
        if (!baked) return std::move(baked).error();
        std::vector<std::int64_t> sounded;
        for (const BakedPitch& b : *baked) sounded.push_back(b.pitch);
        // Every pass, and every fragment held into the item's start, sounding as
        // its note keeps needs no more than new pitches; else the item is
        // written out.
        const model::LeadPitches lead =
            model::leadPitches(heard_, sounded, itemStart_, source_->sequence.notes.size());
        result.unrolled = !(lead.alike && lead.fragmentsAlike);
        if (result.unrolled)
            writeOut(sounded);
        else
            writePitches(lead.keep);
        writeContext(result.unrolled);
        removeUnusedSources();
        for (const auto& n : fitNotes_) ctx_.warn(n.code, n.message, "/take");
        app_.txn().modify<model::Take>(take_,
                                       [](model::Take& k) { k.follow = model::ClipFollow::None; });
        // History records the notes it wrote over, and the pitches.
        if (!args_.pitches) {
            TakeBakeArgs resolved = args_;
            resolved.pitches = std::move(*baked);
            ctx_.setResolvedArgs(takeBakeArgsSchema().encode(resolved));
        }
        for (const auto& n : notes) ctx_.warn(n.code, n.message, n.path);
        return result;
    }

  private:
    Status find() {
        auto id = existing<model::Take>(s_, args_.take, "/take");
        if (!id) return std::move(id).error();
        SUPPLE_TRY(checkUnlockedTake(s_, *id, "/take"));
        take_ = *id;
        original_ = s_.takes.find(take_);
        const auto owner = model::takeOwner(s_, take_);
        if (original_->follow == model::ClipFollow::None || !owner ||
            owner->kind != model::Kind::Item)
            return Error("take.not_following",
                         args_.take + " does not follow: it sounds as written", "/take",
                         "set follow first (take.set {follow: \"key\"}), or there is nothing "
                         "to bake");
        owner_ = *owner;
        item_ = s_.items.find(owner_);
        if (item_->activeTake != take_)
            return Error("take.not_active",
                         args_.take + " is not the active take of " + owner_.str() +
                             ": what sounds is the active take's",
                         "/take", "take.activate it first, then bake");
        source_ = s_.midi.find(*original_->source);
        if (!source_)
            return Error("take.source", "the take's MIDI source is missing", "/take",
                         "undo to a version that has it");
        itemStart_ = model::itemSpan(s_, *item_).startBeat;
        itemBeats_ = model::itemLengthBeats(s_, *item_);
        return {};
    }

    // What each heard note sounds as. A replay writes what the user heard, if
    // these are the notes it heard.
    Result<std::vector<BakedPitch>> bakedPitches() const {
        std::vector<BakedPitch> baked;
        for (const auto& h : heard_)
            baked.push_back({h.written, std::llround(std::max(h.songBeat, itemStart_) * 960.0),
                             h.channel == 9 ? h.written : h.sounds.pitch});
        if (!args_.pitches) return baked;
        if (!std::ranges::equal(*args_.pitches, baked, [](const auto& recorded, const auto& now) {
                return recorded.was == now.was && recorded.at == now.at;
            }))
            return Error("take.bake_replay",
                         "the notes heard here are not the notes the bake was recorded over (" +
                             std::to_string(args_.pitches->size()) + " recorded, " +
                             std::to_string(heard_.size()) + " sound here)",
                         "/pitches", "run take.bake without pitches");
        return *args_.pitches;
    }

    // The source `take` writes into: a pooled one is first made its own copy.
    Id ownSource(Id take, Id source) {
        const model::MidiSource& original = *s_.midi.find(source);
        if (!original.pooled) return source;
        model::MidiSource own = original;
        own.pooled = false;
        const Id copy = app_.txn().create(std::move(own), source);
        app_.txn().modify<model::Take>(take, [&](model::Take& k) { k.source = copy; });
        replaced_.push_back(source);
        return copy;
    }

    void writePitches(const std::vector<std::optional<std::int64_t>>& keep) {
        const Id source = ownSource(take_, *original_->source);
        app_.txn().modify<model::MidiSource>(source, [&](model::MidiSource& m) {
            bakePressures(m.sequence, keep);
            for (std::size_t i = 0; i < m.sequence.notes.size() && i < keep.size(); ++i)
                if (keep[i] && m.sequence.notes[i].channel != 9)
                    m.sequence.notes[i].pitch = static_cast<std::uint8_t>(*keep[i]);
            m.sequence.canonicalize();
            music_code::preserveMidi(s_, *original_, *source_, m);
        });
    }

    // A key's pressure goes where its note does. One without a note never sounded, and could
    // press another once the keys are these.
    void bakePressures(midi::Sequence& seq,
                       const std::vector<std::optional<std::int64_t>>& keep) const {
        model::StruckKeys struck(seq.controls);
        if (!struck) return;
        for (std::size_t i = 0; i < seq.notes.size(); ++i)
            struck.add(seq.notes[i].channel, seq.notes[i].pitch,
                       static_cast<double>(seq.notes[i].start), i);
        std::erase_if(seq.controls, [&](midi::Control& c) {
            if (c.kind != midi::ControlKind::PolyPressure || c.channel == 9) return false;
            const auto tick = static_cast<double>(c.tick);
            const auto note = item_->loop ? struck.around(c.channel, c.number, tick)
                                          : struck.at(c.channel, c.number, tick);
            if (note && *note < keep.size() && keep[*note])
                c.number = static_cast<std::uint8_t>(*keep[*note]);
            return !note;
        });
    }

    // The item note by note, each at its place, with the loop off: a render
    // after equals the render before.
    void writeOut(const std::vector<std::int64_t>& sounded) {
        auto& txn = app_.txn();
        const midi::Sequence& written = source_->sequence;
        midi::Sequence out;
        out.ppq = written.ppq;
        out.length = std::llround(itemBeats_ * written.ppq);
        detail::heardMidi(s_, *item_, *original_, written, 0.0, out);  // controls and sysex
        out.notes = model::soundingNoteList(s_, owner_, written.ppq, &sounded);
        model::followPressures(out.controls, heard_, itemStart_, written.ppq, &sounded);
        replaceNotes(take_, *original_->source, std::move(out));
        // The other takes are laid out alike, by plain repetition, so every take
        // keeps the item's length and loop state.
        for (const Id id : item_->takes) {
            const model::Take* other = s_.takes.find(id);
            if (id == take_ || !other || !model::takeIsMidi(*other)) continue;
            const model::MidiSource* source = s_.midi.find(*other->source);
            if (!source) continue;
            midi::Sequence plain;
            plain.ppq = source->sequence.ppq;
            detail::heardMidi(s_, *item_, *other, source->sequence, 0.0, plain);
            plain.length = std::llround(itemBeats_ * plain.ppq);
            replaceNotes(id, *other->source, std::move(plain));
        }
        for (const Id id : item_->takes)
            if (const model::Take* take = s_.takes.find(id); take && model::takeIsMidi(*take))
                resetPlace(id, take->playrate > 0 ? take->playrate : 1.0);
        txn.modify<model::Item>(owner_, [](model::Item& it) { it.loop = false; });
    }

    void replaceNotes(Id take, Id source, midi::Sequence notes) {
        notes.canonicalize();
        app_.txn().modify<model::MidiSource>(ownSource(take, source), [&](model::MidiSource& m) {
            m.sequence = std::move(notes);
            m.musicBase.reset();
        });
    }

    // Offset and rate go back to 0 and 1 with the context rescaled to match, so
    // every written note keeps its context beat, for the display and for a
    // follow that is turned on again.
    void resetPlace(Id take, double rate) {
        app_.txn().modify<model::Take>(take, [&](model::Take& k) {
            for (model::ContextPoint& p : k.context) p.beat /= rate;
            if (k.contextPeriod) *k.contextPeriod /= rate;
            k.contextPhase = (k.contextPhase + k.startOffset) / rate;
            k.startOffset = 0;
            k.playrate = 1.0;
            fit(k);
        });
    }

    void fit(model::Take& take) {
        for (auto& n : model::fitTakeContext(take, model::TakeHome::Item))
            fitNotes_.push_back(std::move(n));
    }

    // The take now says what its notes are written in: the song's context under
    // the item, from where the earliest heard note sounds, on the take's own
    // axis (a note's place is its song distance from there times the rate).
    void writeContext(bool unrolled) {
        const double rate = !unrolled && original_->playrate > 0 ? original_->playrate : 1.0;
        const double offset = unrolled ? 0.0 : original_->startOffset;
        double from = itemStart_;
        if (!unrolled)
            for (const auto& h : heard_) from = std::min(from, h.songBeat);
        const detail::ContextTaken taken =
            detail::contextUnder(s_, from, itemStart_ + itemBeats_ - from, false);
        const bool key = std::ranges::any_of(
            taken.points, [](const auto& p) { return p.type == model::ContextType::Key; });
        for (const detail::ClipNote& n : detail::unreadableNotes(taken, "/take"))
            ctx_.warn(n.code, n.message, n.path);
        app_.txn().modify<model::Take>(take_, [&](model::Take& k) {
            k.context.clear();
            k.contextPeriod.reset();
            k.contextPhase = 0;
            if (!key) return;
            k.context = taken.points;
            // Rounded up to the 1/960 grid (less the slack a place is read with), so
            // a note on the grid is before a point exactly when it is before the
            // song's change; rounding to the nearest could put a note a hair before
            // a change into the new key.
            for (model::ContextPoint& p : k.context) {
                const double beat = offset + (from + p.beat - itemStart_) * rate;
                p.beat =
                    std::max(0.0, std::ceil((beat - model::kPlaceSlack * rate) * 960.0) / 960.0);
            }
            keepLastOfEachPlace(k.context);
            fit(k);
        });
    }

    // Points of a type can round onto one beat (a rate below 1 spreads song beats
    // 1/960 apart over less than a grid step). Every note at or after that beat is
    // past all of them in the song and reads the last; the fit would keep the first.
    static void keepLastOfEachPlace(std::vector<model::ContextPoint>& points) {
        std::map<std::pair<int, double>, std::size_t> last;
        const auto place = [](const model::ContextPoint& p) {
            return std::pair{static_cast<int>(p.type), p.beat};
        };
        for (std::size_t i = 0; i < points.size(); ++i) last[place(points[i])] = i;
        std::vector<model::ContextPoint> kept;
        for (std::size_t i = 0; i < points.size(); ++i)
            if (last[place(points[i])] == i) kept.push_back(std::move(points[i]));
        points = std::move(kept);
    }

    void removeUnusedSources() {
        const model::Session after = app_.txn().preview();
        for (const Id old : replaced_)
            if (std::none_of(after.takes.begin(), after.takes.end(),
                             [&](const auto& t) { return t.value->source == old; }))
                app_.txn().remove<model::MidiSource>(old);
    }

    const TakeBakeArgs& args_;
    Context& ctx_;
    EngineApp& app_;
    const model::Session s_;
    Id take_, owner_;
    const model::Take* original_ = nullptr;
    const model::Item* item_ = nullptr;
    const model::MidiSource* source_ = nullptr;
    double itemStart_ = 0, itemBeats_ = 0;
    std::vector<model::SoundingNote> heard_;
    std::vector<Id> replaced_;  // pooled sources a take no longer reads
    std::vector<model::ClipContextNote> fitNotes_;
};

}  // namespace

void registerTakeBakeCommand(cmd::Registry& registry) {
    Command<TakeBakeArgs, TakeBakeResult> c("take.bake", Kind::Edit);
    c.summary = "Write a following take's sounding pitches into its notes, and stop following.";
    c.description =
        "A take that follows the project's key or chords stores its notes as written and maps "
        "them as they sound. take.bake writes what sounds into the notes and sets follow to "
        "none and replaces the take's context with the song's under the item (what the notes "
        "are written in now; none when the song has no key there), so turning follow on "
        "again sounds as before and moves with a later song edit; a render after equals the "
        "render before. A pooled source is first made the take's own copy. When every pass of "
        "a "
        "looped item sounds alike the loop stays; otherwise the item is unrolled (loop off, "
        "its passes written out, each note at its place, its other takes repeated alike) and "
        "the answer says unrolled: true. followed is what was baked, as item.add's. Errors: "
        "take.not_following (follow is none), take.not_active (the take is not its item's "
        "active take: what sounds is the active take's). One undo step. pitches is recorded by "
        "history, not given.";
    c.tags = {"take", "midi"};
    c.examples = {{"Write what sounds into the notes", j(R"({"take":"tk_1"})"),
                   j(R"({"followed":"<any>","unrolled":false})"), "song_following"}};
    c.args = takeBakeArgsSchema();
    c.result = schema::object<TakeBakeResult>("take_bake_result")
                   .field("followed", &TakeBakeResult::followed, detail::followedSchema())
                   .field("unrolled", &TakeBakeResult::unrolled)
                   .build();
    c.errors = {
        {"take.not_following", "the take's follow is none: its notes sound as written",
         "set follow first (take.set {follow: \"key\"}), or there is nothing to bake"},
        {"take.not_active", "the take is not its item's active take",
         "take.activate it first: what sounds is the active take's"},
        {"take.bake_replay", "the recorded pitches do not match the heard notes",
         "run take.bake without pitches"},
        {"take.source", "the take's MIDI source is missing", "undo to a version that has it"}};
    c.run = [](const TakeBakeArgs& a, Context& ctx) -> Result<TakeBakeResult> {
        return TakeBaker(a, ctx).run();
    };
    addChecked(registry, std::move(c));
}

}  // namespace supple::engine

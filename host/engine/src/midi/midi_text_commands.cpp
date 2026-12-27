// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// midi.write and midi.get: an item's or a clip's notes as notation.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>

#include "commands/command_helpers.h"
#include "commands/owner_args.h"
#include "launcher/clip_context.h"
#include "launcher/clip_follow.h"
#include "midi/heard_midi.h"
#include "midi/midi_context.h"
#include "music/music_midi.h"
#include "supple/model/context.h"
#include "supple/model/follow.h"
#include "supple/model/launcher.h"
#include "supple/model/source_mapping.h"

namespace supple::engine {
namespace {

struct MidiWriteArgs {
    std::string item;
    std::string notation;
    bool discardTurns = false;
};

struct MidiWriteResult {
    std::optional<std::string> follows;  // key | chords, when the written take follows
};

struct MidiGetArgs {
    std::string item;
    bool sounding = false;  // what sounds, not what is written
    std::optional<double> from,
        to;  // song beats, with sounding: the heard notes of that range
};

// The key and the chords heard over a MIDI item's span, each from the bar of
// the item where it starts (item bars are the notation's; project bars are the
// arrange view's). A run of the key or the chords. On an item: the bar of the
// item and of the project where it starts. On a clip, which has no place in
// time: the clip's bar and its beat from the clip's start (ADR-0098).
struct ContextRun {
    std::int64_t itemBar = 1;
    std::optional<std::int64_t> projectBar;
    std::optional<double> beat;
    std::string what;
};

struct MidiContext {
    std::vector<ContextRun> keys, chords;
    std::optional<std::string> text;  // a clip's lead sheet in clip bars
};

struct MidiGetResult {
    std::string text;
    std::optional<std::int64_t> ignoredTurns;
    std::optional<MidiContext> context;
    std::optional<std::string> follow;       // a clip's or a following take's: none, key or chords
    std::optional<std::string> takeContext;  // a take's lead sheet, in the take's bars
    std::optional<std::int64_t> soundingDiffers;  // heard notes whose key differs from written
    std::optional<bool> differsByPass;  // sounding on a looped item: only its first pass answered
};

// The 1-based bar of the item that holds `itemBeat` (beats from the item's
// start).
std::int64_t itemBarOf(const std::function<midi::Meter(int)>& meterAt, double itemBeat) {
    double beat = 0;
    for (int bar = 1; bar < 1000000; ++bar) {
        const auto meter = meterAt(bar);
        beat += meter.numerator * 4.0 / meter.denominator;
        if (itemBeat < beat - 1e-9) return bar;
    }
    return 1000000;
}

std::optional<MidiContext> midiContext(const model::Session& s, const model::Item& item) {
    const double start = model::itemSpan(s, item).startBeat;
    const double end = start + model::itemLengthBeats(s, item);
    const auto meterAt = meterContext(s, start);
    auto run = [&](double from, bool holding, std::string what) {
        const double at = holding ? start : from;
        return ContextRun{itemBarOf(meterAt, at - start), s.timeMap->barBeat(at).bar, std::nullopt,
                          std::move(what)};
    };
    MidiContext out;
    // By beat; the one holding at the item's start leads, later ones fall inside.
    auto collect = [&](model::ContextType type, std::vector<ContextRun>& runs) {
        std::vector<std::pair<double, Id>> inside;
        for (const auto& e : s.context)
            if (e.value->type == type && e.value->beat > start && e.value->beat < end)
                inside.push_back({e.value->beat, e.id});
        std::sort(inside.begin(), inside.end());
        auto words = [&](const model::ContextPoint& p) {
            if (type == model::ContextType::Key) return model::keyWords(p);
            if (p.symbol.empty()) return std::string("(no chord)");
            return p.symbol + (model::parseChordPoint(p) ? "" : "?");
        };
        const auto holding = type == model::ContextType::Key ? model::keyPointAt(s, start)
                                                             : model::chordPointAt(s, start);
        if (holding)
            if (const auto* p = s.context.find(*holding))
                runs.push_back(run(start, true, words(*p)));
        for (const auto& [beat, id] : inside)
            runs.push_back(run(beat, false, words(*s.context.find(id))));
    };
    collect(model::ContextType::Key, out.keys);
    collect(model::ContextType::Chord, out.chords);
    if (out.keys.empty() && out.chords.empty()) return std::nullopt;
    return out;
}

// A clip's context as midi.get answers it: the runs by clip bar and beat, and
// the lead sheet text. Nothing for a clip with no context.
std::optional<MidiContext> midiContext(const model::Session& s, const model::Clip& clip) {
    if (clip.context.empty()) return std::nullopt;
    const auto meterAt = meterContext(s, 0);
    MidiContext out;
    for (const model::ContextPoint& p : clip.context) {
        ContextRun run;
        run.itemBar = itemBarOf(meterAt, p.beat);
        run.beat = std::round(p.beat * 960.0) / 960.0;
        if (p.type == model::ContextType::Key) {
            run.what = model::keyWords(p);
            out.keys.push_back(std::move(run));
        } else {
            run.what =
                p.symbol.empty() ? "(no chord)" : p.symbol + (model::parseChordPoint(p) ? "" : "?");
            out.chords.push_back(std::move(run));
        }
    }
    out.text = detail::clipContextText(s, clip);
    return out;
}

std::string followName(model::ClipFollow follow) {
    return follow == model::ClipFollow::Key      ? "key"
           : follow == model::ClipFollow::Chords ? "chords"
                                                 : "none";
}

// A clip records the chord symbols of its text as its chords: they replace
// the ones it had when they differ. Its keys stay, and a text without symbols
// leaves its context alone.
void recordChords(Context& ctx, const model::Session& s, model::EditTxn& txn, Id id,
                  const std::vector<notation::ChordSymbol>& symbols, int ppq, double startOffset,
                  double playrate) {
    const auto isChord = [](const model::ContextPoint& p) {
        return p.type == model::ContextType::Chord;
    };
    const model::Clip& clip = *s.clips.find(id);
    auto made = detail::chordsFromSymbols(s, symbols, ppq, startOffset, playrate, clip.length);
    for (const auto& n : made.notes) ctx.warn(n.code, n.message, n.path);
    std::vector<model::ContextPoint> had;
    std::copy_if(clip.context.begin(), clip.context.end(), std::back_inserter(had), isChord);
    const auto grid = [](double beat) { return std::llround(beat * 960.0); };
    const bool same = std::equal(had.begin(), had.end(), made.points.begin(), made.points.end(),
                                 [&](const model::ContextPoint& a, const model::ContextPoint& b) {
                                     return grid(a.beat) == grid(b.beat) && a.symbol == b.symbol;
                                 });
    if (same || made.points.empty()) return;
    const std::size_t count = made.points.size();
    model::Clip next = clip;
    std::erase_if(next.context, isChord);
    std::move(made.points.begin(), made.points.end(), std::back_inserter(next.context));
    model::fitClipContext(next);
    txn.put<model::Clip>(id, std::move(next));
    ctx.warn("clip.chords_set",
             "the clip's chords are now the notation's " + std::to_string(count) + " chord symbol" +
                 (count == 1 ? "" : "s") +
                 (had.empty() ? "" : " (replacing its " + std::to_string(had.size()) + ")") +
                 "; its keys are kept",
             "/notation");
}

// The owner keeps its length, so notation that runs past it is stored and never
// plays: say so.
void warnBeyondLength(Context& ctx, const model::Session& s, Id owner, const midi::Sequence& seq,
                      double playrate) {
    const model::Clip* clip = s.clips.find(owner);
    const double room = clip ? clip->length : model::itemLengthBeats(s, *s.items.find(owner));
    const double written = seq.ppq > 0 ? double(seq.length) / seq.ppq / playrate : 0;
    if (!(room > 0) || written <= room + 1e-6) return;
    char buf[240];
    std::snprintf(buf, sizeof buf,
                  "the notation runs %.4g beats and %s is %.4g beats long: what lies "
                  "past its end is kept but does not play",
                  written, owner.str().c_str(), room);
    ctx.warn("midi.beyond_length", buf, "/notation");
}

Result<MidiWriteResult> midiWrite(const MidiWriteArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const model::Session s = app.view();
    auto id = existingOwner(s, a.item, "/item");
    if (!id) return std::move(id).error();
    SUPPLE_TRY(checkUnlocked(s, *id));
    const auto active = ownerActiveTake(s, *id);
    const model::Take* take = active ? s.takes.find(*active) : nullptr;
    if (!take || !take->source || take->source->kind != model::Kind::Midi)
        return Error("midi.not_midi", a.item + " has no MIDI take", "/item",
                     "use item.add or clip.add with notation");
    auto compiled = compileNotationFull(s, a.notation, ownerStartBeat(s, *id));
    if (!compiled) return std::move(compiled).error();
    const model::MidiSource& old = *s.midi.find(*take->source);
    if (!a.discardTurns && old.sequence.turnedNotes())
        return Error(
            "midi.turn", "This performance has knob turns. Use the piano roll to keep them.",
            "/notation", "use midi.edit or explicitly replace them with discard_turns:true");
    compiled->source.pooled = old.pooled;
    if (old.pooled || take->startOffset == 0)
        music_code::preserveMidi(s, *take, old, compiled->source);
    model::EditTxn& txn = app.txn();
    // A source of its own starts at the item's start again, and the take's
    // context beat there stays what it was (the context is anchored to the
    // source).
    if (!old.pooled)
        txn.modify<model::Take>(*active, [](model::Take& tk) {
            if (!tk.context.empty()) tk.contextPhase += tk.startOffset;
            tk.startOffset = 0;
        });
    const double rate = take->playrate > 0 ? take->playrate : 1.0;
    if (id->kind == model::Kind::Clip && !compiled->chords.empty())
        recordChords(ctx, s, txn, *id, compiled->chords, compiled->source.sequence.ppq,
                     old.pooled ? take->startOffset : 0.0, rate);
    warnBeyondLength(ctx, s, *id, compiled->source.sequence, rate);
    txn.put<model::MidiSource>(*take->source, std::move(compiled->source));
    MidiWriteResult result;
    if (take->follow != model::ClipFollow::None) result.follows = followName(take->follow);
    return result;
}

void addMidiWrite(cmd::Registry& registry) {
    Command<MidiWriteArgs, MidiWriteResult> c("midi.write", Kind::Edit, cmd::Exposure::McpTool);
    c.summary =
        "Replace an item's or clip's MIDI with notation (keeping its "
        "place and length).";
    c.mcpHint =
        "Notation beyond the existing length is stored but will not play "
        "past the end.";
    c.description =
        "The item or clip keeps its length: notation longer than it "
        "is stored but does not "
        "play past its end, and midi.beyond_length warns. Lengthen "
        "it first (item.set "
        "length, clip.set length), or write the notation to fit. The "
        "notes are stored as "
        "written: on a take that follows (take.set {follow}) its "
        "context and follow stay, "
        "so the new notes sound as the context says, and the "
        "answer's follows says key or "
        "chords. Chord symbols in the text do not change a take's "
        "context (take.set does). "
        "Notation has no knob turns. Use midi.edit on turned notes. "
        "Replacing them with "
        "notation requires discard_turns:true.";
    c.tags = {"midi"};
    c.errors = {{"midi.turn", "the original performance contains knob turns",
                 "use midi.edit to preserve them, or discard_turns:true to remove them"}};
    c.args = schema::object<MidiWriteArgs>("midi_write_args")
                 .field("item", &MidiWriteArgs::item, ownerIdArg())
                 .field("notation", &MidiWriteArgs::notation)
                 .field("discard_turns", &MidiWriteArgs::discardTurns,
                        schema::boolean().doc("Allow replacing notes that carry knob turns."))
                 .defaultValue(false)
                 .build();
    c.result = schema::object<MidiWriteResult>("midi_write_result")
                   .field("follows", &MidiWriteResult::follows)
                   .build();
    c.examples = {{"Rewrite the bass line",
                   j(R"({"item": "it_1", "notation": "voice bass; 1: C2:e C2:e r:q G1:h"})"),
                   j("{}"), "song_with_item"}};
    c.sets = cmd::Sets::Together;
    c.run = midiWrite;
    addChecked(registry, std::move(c));
}

// Answers midi.get: the notes a take holds as written, or as they are heard.
class NotationReader {
  public:
    NotationReader(const model::Session& s, const MidiGetArgs& args, Id owner,
                   const model::Take& take)
        : s_(s),
          args_(args),
          owner_(owner),
          take_(take),
          written_(s.midi.find(*take.source)->sequence),
          clip_(s.clips.find(owner)),
          item_(clip_ ? nullptr : s.items.find(owner)),
          start_(ownerStartBeat(s, owner)) {}

    Result<MidiGetResult> read() {
        if (clip_)
            result_.follow = followName(clip_->follow);
        else if (take_.follow != model::ClipFollow::None)
            readFollowing();
        else if (args_.sounding)
            heard_ = placed(ranged() ? soundingInRange() : firstPass(everySounding()), !ranged());
        const midi::Sequence& shown = heard_ ? *heard_ : written_;
        if (const auto turned = shown.turnedNotes())
            result_.ignoredTurns = static_cast<std::int64_t>(turned);
        notation::DecompileOptions options;
        options.meterAt = meterContext(s_, start_);
        const double ppq = shown.ppq > 0 ? static_cast<double>(shown.ppq) : 960.0;
        options.placeAt = [this, ppq](std::int64_t tick) { return namePlace(tick, ppq); };
        auto text = notation::decompile(shown, options);
        if (!text) return std::move(text).error();
        result_.text = std::move(*text);
        result_.context = clip_ ? midiContext(s_, *clip_) : midiContext(s_, *item_);
        return std::move(result_);
    }

  private:
    using Notes = std::vector<model::SoundingNote>;

    bool ranged() const { return args_.from || args_.to; }
    Notes everySounding() const { return model::soundingNotes(s_, owner_, -1e18, 1e18); }
    Notes soundingInRange() const {
        return model::soundingNotes(s_, owner_, args_.from.value_or(-1e18),
                                    args_.to.value_or(1e18));
    }
    model::SourceBeatMapping mapping() const {
        return {take_.startOffset, take_.playrate > 0 ? take_.playrate : 1.0,
                written_.ppq > 0 ? static_cast<double>(written_.length) / written_.ppq : 0.0};
    }
    // Up to the end of the first pass, or of the first whole one of an item that begins before its
    // source.
    Notes firstPass(Notes notes) const {
        const int first = mapping().shownPass(item_ && item_->loop);
        std::erase_if(notes, [&](const model::SoundingNote& h) { return h.pass > first; });
        return notes;
    }
    static std::int64_t differing(const Notes& notes) {
        return std::count_if(notes.begin(), notes.end(), [](const model::SoundingNote& h) {
            return h.channel != 9 && h.sounds.pitch != h.written;
        });
    }

    void readFollowing() {
        const Notes all = everySounding();
        result_.follow = followName(take_.follow);
        result_.takeContext = detail::takeContextText(detail::takeBarMap(s_, start_), take_);
        result_.soundingDiffers = differing(all);
        if (!args_.sounding) return;
        const Notes answered = ranged() ? soundingInRange() : firstPass(all);
        result_.soundingDiffers = differing(answered);
        heard_ = placed(answered, !ranged());
        if (ranged()) return;
        // Only the first pass is answered: say when a later one sounds otherwise.
        std::vector<std::int64_t> pitches;
        for (const auto& h : all) pitches.push_back(h.channel == 9 ? h.written : h.sounds.pitch);
        if (!model::leadPitches(all, pitches, start_, written_.notes.size()).alike)
            result_.differsByPass = true;
    }

    // `notes` in item time, each at the pitch and place it is heard, with the
    // controls the item plays: of one pass, when only the first is answered.
    midi::Sequence placed(const Notes& notes, bool onePass) const {
        midi::Sequence out;
        out.ppq = written_.ppq;
        out.length = std::llround(model::itemLengthBeats(s_, *item_) * written_.ppq);
        detail::heardMidi(s_, *item_, take_, written_, 0.0, out);
        out.notes.clear();
        if (onePass && item_->loop && written_.ppq > 0 && written_.length > 0) {
            const model::SourceBeatMapping at = mapping();
            const std::int64_t end =
                std::llround(at.itemBeat(0, at.shownPass(true) + 1, true) * written_.ppq);
            std::erase_if(out.controls, [&](const midi::Control& c) { return c.tick >= end; });
            std::erase_if(out.sysex, [&](const midi::Sysex& x) { return x.tick >= end; });
            out.length = std::min(out.length, end);
        }
        if (take_.follow != model::ClipFollow::None)
            model::followPressures(out.controls, everySounding(), start_, out.ppq);
        for (const auto& h : notes) {
            midi::Note note = written_.notes[h.note];
            if (note.channel != 9) note.pitch = static_cast<std::uint8_t>(h.sounds.pitch);
            note.start = std::llround((std::max(h.songBeat, start_) - start_) * written_.ppq);
            note.length = std::max<std::int64_t>(
                0, std::llround((h.endBeat - start_) * written_.ppq) - note.start);
            out.notes.push_back(note);
        }
        out.canonicalize();
        return out;
    }

    // The key and chord that name the note at `tick`, read as the piano roll's
    // labels read them: a clip's own, a following take's own while its written
    // notes are shown, else the song's.
    harmony::Place namePlace(std::int64_t tick, double ppq) const {
        const double beat = static_cast<double>(tick) / ppq;
        if (heard_) return model::songNamePlace(s_, start_ + beat);
        if (!clip_) return model::writtenNamePlace(s_, take_, start_, beat);
        const auto sounds =
            detail::clipSoundingBeats(s_, *clip_, take_, static_cast<int>(ppq), tick);
        if (!sounds.empty()) return model::clipNamePlace(*clip_, sounds.front());
        const double content = model::notePlace(take_, 0.0, beat).songBeat;
        return model::clipNamePlace(
            *clip_, std::clamp(content, 0.0, std::max(0.0, clip_->length - 1.0 / 960.0)));
    }

    const model::Session& s_;
    const MidiGetArgs& args_;
    Id owner_;
    const model::Take& take_;
    const midi::Sequence& written_;
    const model::Clip* clip_;
    const model::Item* item_;
    double start_;
    std::optional<midi::Sequence> heard_;  // in item time, when asked for what sounds
    MidiGetResult result_;
};

Result<MidiGetResult> midiGet(const MidiGetArgs& a, Context& ctx) {
    const model::Session s = app(ctx).view();
    auto id = existingOwner(s, a.item, "/item");
    if (!id) return std::move(id).error();
    const auto active = ownerActiveTake(s, *id);
    const model::Take* take = active ? s.takes.find(*active) : nullptr;
    if (!take || !take->source || take->source->kind != model::Kind::Midi)
        return Error("midi.not_midi", a.item + " has no MIDI take", "/item",
                     "choose an item with a MIDI take from track.list or create one with "
                     "item.add notation");
    if ((a.from || a.to) && !a.sounding)
        return Error("midi.range_args", "from and to go with sounding", "/from",
                     "give sounding: true, or leave from and to out");
    if (a.sounding && id->kind == model::Kind::Clip)
        return Error("midi.sounding_clip",
                     a.item + " is a clip: what it sounds as depends on where it is launched",
                     "/sounding",
                     "launch.state says how a launched clip follows; lay it on the "
                     "timeline (item.add {clip}) to read what sounds");
    return NotationReader(s, a, *id, *take).read();
}

void addMidiGet(cmd::Registry& registry) {
    Command<MidiGetArgs, MidiGetResult> c("midi.get", Kind::Query, cmd::Exposure::McpTool);
    c.summary = "Read an item's or clip's MIDI as notation, with its key and chords.";
    c.mcpHint = "For a following take, sounding:true gives the notes as played.";
    c.description =
        "Pitch names follow the key and chord that hold at each note's start (a "
        "chord tone "
        "by its degree: G# over E, never Ab; none: the default spelling). "
        "context lists the "
        "key and the chords over the item's span, each from "
        "the bar of the item (item_bar, the notation's) and of the project "
        "(project_bar) "
        "where it starts; the first of each is the one already holding at the "
        "item's "
        "start. Omitted when the project has no key or chords there. A clip has "
        "no place "
        "in time: its pitch names follow its own key and chords, and its context "
        "is the "
        "key and chords it was written against: runs by clip bar (item_bar, no "
        "project_bar) and beat from its start, and text, its lead sheet in clip "
        "bars "
        "(clip.set {context} takes it back). follow (none, key, chords) is a "
        "clip's.";
    c.tags = {"midi"};
    c.args = schema::object<MidiGetArgs>("midi_get_args")
                 .field("item", &MidiGetArgs::item, ownerIdArg())
                 .field("sounding", &MidiGetArgs::sounding,
                        schema::boolean().doc("Answer what sounds (a following take's notes "
                                              "as they play), in item time, not what is "
                                              "written. A clip is refused: midi.sounding_clip."))
                 .defaultValue(false)
                 .field("from", &MidiGetArgs::from,
                        schema::number().doc("With sounding: the first song beat; the heard "
                                             "notes of from..to answer, passes as they fall."))
                 .field("to", &MidiGetArgs::to,
                        schema::number().doc("With sounding: the end song beat."))
                 .build();
    auto runSchema = schema::object<ContextRun>("context_run")
                         .field("item_bar", &ContextRun::itemBar)
                         .field("project_bar", &ContextRun::projectBar)
                         .field("beat", &ContextRun::beat)
                         .field("what", &ContextRun::what)
                         .build();
    c.result = schema::object<MidiGetResult>("midi_get")
                   .field("text", &MidiGetResult::text)
                   .field("ignored_turns", &MidiGetResult::ignoredTurns,
                          schema::integer().doc("Notes whose knob turns the notation "
                                                "omits. Read them with midi.notes."))
                   .field("context", &MidiGetResult::context,
                          schema::object<MidiContext>("midi_context")
                              .field("keys", &MidiContext::keys, schema::arrayOf(runSchema))
                              .field("chords", &MidiContext::chords, schema::arrayOf(runSchema))
                              .field("text", &MidiContext::text)
                              .build())
                   .field("follow", &MidiGetResult::follow)
                   .field("take_context", &MidiGetResult::takeContext)
                   .field("sounding_differs", &MidiGetResult::soundingDiffers)
                   .field("differs_by_pass", &MidiGetResult::differsByPass)
                   .build();
    c.errors = {
        {"midi.sounding_clip", "a clip has no place in time, so what it sounds as is not defined",
         "ask launch.state how it follows, or lay it on the timeline first"},
        {"midi.range_args", "from and to go with sounding",
         "give sounding: true, or leave from and to out"}};
    c.examples = {
        {"Read the bass line", j(R"({"item": "it_1"})"), j(R"({"text": "<any>"})"),
         "song_with_item"},
        {"Read what a following take sounds as", j(R"({"item": "it_1", "sounding": true})"),
         j(R"({"text": "<any>", "context": "<any>", "follow": "key",
                             "take_context": "1: key C major ~:w\n", "sounding_differs": 2})"),
         "song_following"}};
    c.run = midiGet;
    addChecked(registry, std::move(c));
}

}  // namespace

void registerMidiTextCommands(cmd::Registry& registry) {
    addMidiWrite(registry);
    addMidiGet(registry);
}

}  // namespace supple::engine

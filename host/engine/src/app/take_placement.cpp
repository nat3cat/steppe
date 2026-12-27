// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "app/take_placement.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <tuple>
#include <utility>
#include "app/recording_check.h"
#include "midi/item_controls.h"
#include "midi/resting_controllers.h"
#include "music/music_midi.h"
#include "playback/plan_notes.h"
#include "recording/recorded_together.h"
#include "recording/song_map.h"
#include "supple/audio/wav_stream.h"
#include "supple/midi/parameter_order.h"
#include "supple/model/active_take.h"
#include "supple/model/audio_warp.h"
#include "supple/model/comp.h"
#include "supple/model/freeze.h"
#include "supple/model/groups.h"
#include "supple/model/take_copy.h"

namespace supple::engine {
namespace fs = std::filesystem;

std::vector<RecordingWarning> recordingWarnings(const RecordedTake& r) {
    std::vector<RecordingWarning> out;
    for (const auto& e : r.warnings)
        out.push_back({e.code, e.message, e.path, e.hint, r.track.str(), r.file.string()});
    return out;
}
using model::Id;

namespace {

// A recording's runs on the timeline, and the items and takes they become
// (ADR-0014, ADR-0068).
struct Stretch {
    std::int64_t from, to;  // of the timeline
    // The parts of one stretch that midi_overdub lays into several items: a note is the part's it
    // began in. The rest of a stretch leaves out the notes held before it, and a note of a part may
    // ring on past its end.
    bool goesOn = false;
    std::int64_t rings = 0;
    // How much later than the stretch ends what is held is let go of.
    std::int64_t holds = 0;
};
// What a run holds of MIDI: notes paired from their ons and offs (a retrigger ends the previous
// one, and one still held ends with the run), the other channel messages as controls. At places of
// the timeline: a note's own start and length, and a control's tick, are not set.
struct Performance {
    struct Note {
        std::int64_t on, off;
        midi::Note note;
    };
    struct Control {
        std::int64_t at;
        midi::Control control;
        bool hasRest, atRest;  // RestingControllers
        // Of a key's pressure that came while a note of the key sounded: where that began, and
        // where the key is struck again.
        std::int64_t struck = 0;
        std::optional<std::int64_t> again = {};
    };
    std::vector<Note> notes;
    std::vector<Control> controls;
    // Where those of the runs before it were left. None in a step of an older history, which gives
    // what it gave: its passes begin without, and end with a pedal still down, and a pressure stays
    // on its tick.
    std::optional<std::vector<Control>> before;
};
struct Run {
    std::int64_t from, to;      // file frames
    std::size_t index;          // into the segments (a MIDI event's run)
    RecordedLoop began, ended;  // the loops whose wraps made its two ends, if any
    detail::SongMap map;
    std::int64_t start, end;  // of the timeline
    std::int64_t begins;      // where it is heard from
    Performance played;
};
struct Pass {
    std::size_t run;             // into the runs
    bool whole;                  // it covers the whole item
    std::vector<Stretch> heard;  // where it plays, in time order
};
struct ItemPlan {
    std::int64_t start, end;
    std::vector<Pass> takes;  // in the order they were played
};

Performance performanceOf(const RecordedTake& r, const Run& run) {
    using Address = std::tuple<Id, int, int, int>;  // route, voice, channel, key
    Performance out;
    std::map<Address, std::pair<std::int64_t, int>> open;
    struct Key {
        std::int64_t struck = 0;
        bool down = false;
        std::vector<std::size_t> pressed = {};  // since then, of the controls
    };
    std::map<std::tuple<Id, int, int>, Key> keys;
    auto close = [&](Address key, std::int64_t at, int offVelocity) {
        auto it = open.find(key);
        if (it == open.end()) return;
        midi::Note n;
        n.channel = static_cast<std::uint8_t>(std::get<2>(key));
        n.pitch = static_cast<std::uint8_t>(std::get<3>(key));
        n.velocity = static_cast<std::uint8_t>(it->second.second);
        n.offVelocity = static_cast<std::uint8_t>(offVelocity);
        out.notes.push_back({it->second.first, at, n});
        open.erase(it);
    };
    for (const RecordedMidiEvent& ev : r.midi) {
        if (ev.run != run.index) continue;
        const int status = ev.bytes[0] & 0xf0, b2 = ev.bytes[2];
        const Address key{ev.route, ev.voice, ev.bytes[0] & 0x0f, ev.bytes[1]};
        const auto played = [&]() -> Key& {
            return keys[{ev.route, ev.bytes[0] & 0x0f, ev.bytes[1]}];
        };
        if (status == 0x90 && b2 > 0) {
            close(key, ev.timeline, 0);
            open[key] = {ev.timeline, b2};
            for (const std::size_t c : played().pressed) out.controls[c].again = ev.timeline;
            played() = {ev.timeline, true};
        } else if (status == 0x80 || status == 0x90) {
            close(key, ev.timeline, status == 0x80 ? b2 : 0);
            played().down = false;
        } else {
            out.controls.push_back({ev.timeline, detail::controlOf(ev.bytes),
                                    detail::RestingControllers::hasRest(ev.bytes),
                                    detail::RestingControllers::atRest(ev.bytes)});
            if (status == 0xa0 && played().down) {
                out.controls.back().struck = played().struck;
                played().pressed.push_back(out.controls.size() - 1);
            }
        }
    }
    while (!open.empty()) close(open.begin()->first, run.end, 0);  // still held
    return out;
}

// Whether a control lets go of a pedal, the bend or a pressure. Whatever plays later is held or
// bent for good if that is left out.
bool letsGo(const midi::Control& c) {
    switch (c.kind) {
        case midi::ControlKind::CC:
            return c.number >= 64 && c.number <= 69 && c.value < 64;
        case midi::ControlKind::ChannelPressure:
        case midi::ControlKind::PolyPressure:
        case midi::ControlKind::PitchBend:
            return c.value == 0;
        case midi::ControlKind::ProgramChange:
            return false;
    }
    return false;
}

// Where the controllers were at `at` of a run, but for those at rest. What was played after it was
// played with them: a pedal that was down by then, say.
std::vector<Performance::Control> leftAt(const Performance& played, std::int64_t at) {
    std::vector<Performance::Control> left;
    if (!played.before) return left;
    const auto move = [&left](const Performance::Control& c) {
        const bool cc = c.control.kind == midi::ControlKind::CC;
        std::erase_if(left, [&](const Performance::Control& was) {
            return cc && c.control.number == 121  // a reset of all of them
                       ? was.hasRest && was.control.channel == c.control.channel
                       : detail::sameController(was.control, c.control);
        });
        // Steps up and down and modes are no places, and a key's pressure ends with it.
        if ((cc && (c.control.number == 96 || c.control.number == 97 || c.control.number >= 120)) ||
            c.control.kind == midi::ControlKind::PolyPressure || c.atRest)
            return;
        left.push_back(c);
    };
    for (const Performance::Control& c : *played.before) move(c);
    for (const Performance::Control& c : played.controls)
        if (c.at < at) move(c);
    return left;
}

// Whether a pedal is down at `at` that keeps what was struck sounding.
bool sustainedAt(const Performance& played, std::int64_t at) {
    const auto left = leftAt(played, at);
    return std::any_of(left.begin(), left.end(), [](const Performance::Control& c) {
        const midi::Control& of = c.control;
        return of.kind == midi::ControlKind::CC && of.value >= 64 &&
               (of.number == 64 || of.number == 66 || of.number == 69);
    });
}

// What of a note is heard in `in`, if anything.
std::optional<Stretch> heardOf(const Performance::Note& note, const Stretch& in) {
    if (note.on >= in.to || (in.goesOn && note.on < in.from)) return std::nullopt;
    const Stretch out{std::max(note.on, in.from), std::min(note.off, in.to + in.rings)};
    return out.to > out.from ? std::optional(out) : std::nullopt;
}

// Adds what of `played` is heard in `in`. `tick` is where a place of the timeline lies in `seq`,
// which repeats every `loop` ticks (0: it doesn't).
template <class TickOf>
void appendRecorded(midi::Sequence& seq, const Performance& played, const Stretch& in, TickOf tick,
                    std::int64_t loop = 0) {
    const auto fold = [loop](std::int64_t at) {
        return loop > 0 ? ((at % loop) + loop) % loop : at;
    };
    for (const Performance::Note& p : played.notes) {
        const auto heard = heardOf(p, in);
        if (!heard) continue;
        midi::Note n = p.note;
        const std::int64_t start = tick(heard->from);
        n.start = fold(start);
        n.length = std::max<std::int64_t>(1, tick(heard->to) - start);
        if (loop > 0) n.length = std::min(n.length, loop);
        seq.notes.push_back(std::move(n));
    }
    const auto add = [&](const midi::Control& of, std::int64_t at) {
        seq.controls.push_back(of);
        seq.controls.back().tick = fold(at);
    };
    detail::HeardControls held;  // each with the place it was moved to, not folded
    const auto hear = [&held](midi::Control c, std::int64_t at) {
        c.tick = at;
        held.hear(c);
    };
    const std::int64_t begins = played.before ? tick(in.from) : 0;
    // What the notes already there move themselves stays theirs. A pedal that is held from the item
    // before into this one goes on until they move it.
    const std::vector<midi::Control> theirs = seq.controls;
    const auto stays = [&](const midi::Control& c) {
        const midi::Control* last = nullptr;
        for (const midi::Control& own : theirs)
            if (detail::sameController(own, c) && (!in.goesOn || own.tick <= fold(begins)))
                last = !last || own.tick >= last->tick ? &own : last;
        return last && (!in.goesOn || last->tick == fold(begins) ||
                        !detail::RestingControllers::atRest(detail::controlEvent(*last).midi));
    };
    for (const Performance::Control& p : leftAt(played, in.from)) {
        if (stays(p.control)) continue;
        hear(p.control, begins);
        add(p.control, begins);
    }
    for (const Performance::Control& p : played.controls) {
        if (p.at < in.from || p.at >= in.to) continue;
        std::int64_t at = tick(p.at);
        hear(p.control, at);
        // At a note's start a pressure is that note's: one of the note before goes a tick earlier.
        if (played.before && p.again && tick(*p.again) == at &&
            --at < tick(std::max(p.struck, in.from)))
            continue;
        add(p.control, at);
    }
    // What is still held as it ends is let go of there, as the notes are.
    if (!played.before) return;
    const std::int64_t ends = tick(in.to + in.holds), last = fold(ends - 1);
    const std::vector<midi::Control> left = held.held();
    if (loop > 0)
        // What was still held as the loop came round is down at its beginning, too.
        for (const midi::Control& c : left) {
            const auto begun = [&](const midi::Control& own) {
                return own.tick <= 0 && detail::sameController(own, c);
            };
            if (c.tick < ends - 1 - last && std::none_of(theirs.begin(), theirs.end(), begun) &&
                !detail::letGo({c}).empty())
                add(c, 0);
        }
    for (midi::Control c : detail::letGo(left)) {
        c.tick = loop > 0 ? last + 1 : ends;  // (the end of a loop is its beginning)
        seq.controls.push_back(c);
    }
}

void finish(midi::Sequence& seq, const std::vector<Run>& runs) {
    if (!runs.empty() && runs.front().played.before) midi::spreadParameters(seq.controls);
    seq.canonicalize();
}

// --- take stacking ---------------------------------------------------------------------

std::pair<std::int64_t, std::int64_t> itemSamples(const model::Session& s, const model::Item& it,
                                                  double rate) {
    const model::ItemSpan span = model::itemSpan(s, it);
    return {time::samplesAt(span.startSec, rate), time::samplesAt(span.endSec, rate)};
}

// Where a pass goes when recording over an item makes a take of it: the item under the plan's
// first heard sample and, when it is a piece of a comp run, the whole run (every piece gets the
// take, so the run stays take-compatible). No pieces: the pass is laid as a new item, and
// `skipped` says so when that doubles an item the user may expect to have recorded into.
struct StackTarget {
    Id target;
    std::vector<Id> pieces;
    std::int64_t coreStart = 0, coreEnd = 0;  // the run's extent, crossfades taken out
    std::optional<RecordingWarning> skipped;
};

// What stacking needs besides the transaction: take.comp, to make a partial pass heard where it
// was recorded (it returns the command's warnings through its second argument), and the tracks this
// commit records, to say when an edit group is left behind.
struct StackEnv {
    const CompTake& comp;
    std::vector<Id> recorded;
};

StackTarget stackTarget(const model::Session& s, const RecordedTake& r, const ItemPlan& ip,
                        double rate, bool midi) {
    StackTarget out;
    auto skip = [&](Id item, const std::string& why) {
        out.skipped = RecordingWarning{
            "record.stack_skipped",
            "the pass is a new item, not a take of " + item.str() + ": " + why,
            "/item",
            "unlock it or take it out of its loop to record into it, or record.set "
            "{stack_takes: false} to lay every pass as an item",
            r.track.str(),
            r.file.string()};
    };
    std::optional<Id> target, overlapping;
    for (const auto& e : s.items) {
        const model::Item& it = *e.value;
        if (it.track != r.track || it.lane) continue;  // a fixed lane's items are not played
        const auto [from, to] = itemSamples(s, it, rate);
        if (from <= ip.start && ip.start < to) {
            if (!target) target = e.id;
        } else if (from < ip.end && to > ip.start && !overlapping) {
            overlapping = e.id;
        }
    }
    if (!target) {
        if (overlapping) skip(*overlapping, "the pass starts before it and runs into it");
        return out;
    }
    auto holds = [&](const model::Item& it) {  // 1: audio, 2: MIDI, 0: neither
        const model::Take* active = model::activeTake(s, &it);
        if (!active || !active->source) return 0;
        return active->source->kind == model::Kind::Midi    ? 2
               : active->source->kind == model::Kind::Media ? 1
                                                            : 0;
    };
    std::vector<Id> pieces{*target};
    {
        const auto [from, to] = itemSamples(s, *s.items.find(*target), rate);
        out.coreStart = from;
        out.coreEnd = to;
    }
    if (auto run = model::compRun(s, *target, {}); run && run->size() > 1) {
        pieces.clear();
        for (const auto& p : *run) pieces.push_back(p.item);
        out.coreStart = run->front().coreStart;
        out.coreEnd = run->back().coreEnd;
    }
    for (Id piece : pieces) {
        const model::Item& it = *s.items.find(piece);
        if (model::frozenOwner(s, piece)) {
            skip(piece, "it is frozen");
            return out;
        }
        if (it.locked) {
            skip(piece, "it is locked");
            return out;
        }
        if (it.loop) {
            skip(piece, "it loops");
            return out;
        }
        if (holds(it) != (midi ? 2 : 1)) {
            skip(piece, midi ? "it holds audio or nothing" : "it holds MIDI or nothing");
            return out;
        }
    }
    out.target = *target;
    out.pieces = std::move(pieces);
    return out;
}

// What stays hidden in the file when the pass runs past the end of the stacked run.
void warnBeyond(const model::Session& s, const RecordedTake& r, const ItemPlan& ip, double rate,
                const StackTarget& st, RecordedInfo& info) {
    const auto [from, to] = itemSamples(s, *s.items.find(st.pieces.back()), rate);
    (void)from;
    if (ip.end <= to) return;
    info.warnings.push_back(
        {"record.take_beyond_item",
         "the pass runs " + std::to_string(static_cast<double>(ip.end - to) / rate) +
             " s beyond the end of " + st.pieces.back().str() +
             "; that part stays in the take's file, hidden",
         "/item", "item.set {length} or item.trim reveals it", r.track.str(), r.file.string()});
}

// What a pass makes heard: each pass over [lo, hi) of the timeline, a newer one over an older one,
// cut to the run [from, to). A stretch no pass covers is not listed (it keeps what it played);
// neighbours of one pass are one stretch.
struct Heard {
    std::int64_t lo, hi;
    std::size_t pass;
};

std::vector<Heard> paintPasses(const std::vector<Pass>& passes, std::int64_t from,
                               std::int64_t to) {
    std::set<std::int64_t> cuts{from, to};
    for (const Pass& pass : passes)
        for (const Stretch& s : pass.heard)
            for (const std::int64_t at : {s.from, s.to})
                if (at > from && at < to) cuts.insert(at);
    std::vector<Heard> out;
    for (auto it = cuts.begin(); std::next(it) != cuts.end(); ++it) {
        const std::int64_t a = *it, b = *std::next(it);
        std::optional<std::size_t> newest;
        for (std::size_t k = 0; k < passes.size(); ++k)
            for (const Stretch& s : passes[k].heard)
                if (s.from <= a && b <= s.to) newest = k;
        if (!newest) continue;
        if (!out.empty() && out.back().hi == a && out.back().pass == *newest)
            out.back().hi = b;
        else
            out.push_back({a, b, *newest});
    }
    return out;
}

// Where the new takes are heard: over the whole run when a pass (or the newest pass over each
// stretch) covers it, else through take.comp, so that the stretch the pass covers plays the new
// take and everything outside it plays what it played before, crossfaded at the seams, in the same
// transaction. `made[piece]` are the new takes of each piece in pass order, `base` the take count
// before them (the index of the first).
Result<std::size_t> hearPasses(const StackEnv& env, model::EditTxn& t, const model::Session& s,
                               const StackTarget& st, const ItemPlan& ip, double rate,
                               const std::vector<std::vector<Id>>& made, std::size_t base,
                               bool midi, std::vector<RecordingWarning>& warnings) {
    const std::vector<Heard> heard = paintPasses(ip.takes, st.coreStart, st.coreEnd);
    std::size_t newest = 0;
    for (const Heard& h : heard) newest = std::max(newest, h.pass);
    if (heard.empty()) return ip.takes.size() - 1;
    // One pass over the whole of a lone item: its take, no comp. Over a comp's pieces it goes
    // through take.comp too, whose single span joins the neighbours that now play one take (kept
    // apart they would swell by 3 dB across each old equal-power seam).
    if (heard.size() == 1 && heard[0].lo <= st.coreStart && heard[0].hi >= st.coreEnd &&
        st.pieces.size() == 1) {
        for (std::size_t k = 0; k < st.pieces.size(); ++k)
            t.modify<model::Item>(st.pieces[k],
                                  [&](model::Item& x) { x.activeTake = made[k][heard[0].pass]; });
        return heard[0].pass;
    }
    if (!env.comp) {  // no command bus: the whole run plays the newest pass heard
        for (std::size_t k = 0; k < st.pieces.size(); ++k)
            t.modify<model::Item>(st.pieces[k],
                                  [&](model::Item& x) { x.activeTake = made[k][newest]; });
        return newest;
    }
    auto args = json::Value::object();
    args["item"] = st.target.str();
    args["bypass_groups"] =
        true;  // the pass is this track's; its group's other tracks are not comped
    if (midi) {
        args["crossfade"] = 0.0;
    }
    // Audio gives no crossfade: take.comp keeps the seams the pass does not touch as they are and
    // gives the ones it makes the run's own (10 ms, cos, for a lone item).
    auto spans = json::Value::array();
    for (const Heard& h : heard) {
        spans.push_back(
            json::Value::object({{"from", s.timeMap->beatAt(static_cast<double>(h.lo) / rate)},
                                 {"to", s.timeMap->beatAt(static_cast<double>(h.hi) / rate)},
                                 {"index", static_cast<std::int64_t>(base + h.pass)}}));
    }
    args["spans"] = std::move(spans);
    auto done = env.comp(std::move(args), warnings);
    if (!done) {
        Error e = std::move(done).error();
        e.message = "recording over " + st.target.str() + ": " + e.message;
        return e;
    }
    return newest;
}

// A pass over a track of an edit group that other tracks of the group did not record: their take
// counts are now one behind, so a group take.comp that plays the new index is refused.
void warnGroup(const model::Session& s, const RecordedTake& r, const ItemPlan& ip,
               const StackEnv& env, RecordedInfo& info) {
    std::string behind;
    for (const Id track : model::linkedTracks(s, r.track, "edit")) {
        if (track == r.track ||
            std::find(env.recorded.begin(), env.recorded.end(), track) != env.recorded.end())
            continue;
        const double rate = s.project->sampleRate;
        const bool has = std::any_of(s.items.begin(), s.items.end(), [&](const auto& e) {
            if (e.value->track != track || e.value->lane) return false;
            const auto [from, to] = itemSamples(s, *e.value, rate);
            return from < ip.end && to > ip.start;
        });
        if (!has) continue;
        if (!behind.empty()) behind += ", ";
        behind += track.str() + " (" + model::trackLabel(s, track) + ")";
    }
    if (behind.empty()) return;
    info.warnings.push_back(
        {"record.stack_group",
         r.track.str() + " is in an edit group, and " + behind +
             " did not record: their take counts are now one behind, so a group take.comp that "
             "plays the new take index is refused (comp.group_takes)",
         "/item",
         "arm every track of the group to record them together, or comp the tracks one by one "
         "with bypass_groups",
         r.track.str(), r.file.string()});
}

// A recording whose track is frozen (it takes no new items) or was removed is not placed. The
// warning names the file, which stays where it was recorded with its journal (neither is released),
// so that project.recover can place it with its timeline position and loop passes; the other tracks
// of the commit are placed as usual. A MIDI take has no file when its journal could not be created.
RecordedInfo notPlaced(const model::Session& s, const RecordedTake& r) {
    RecordedInfo info;
    info.warnings = recordingWarnings(r);
    const std::string id = r.track.str(), file = r.file.string();
    const bool frozen = !r.elsewhere && s.tracks.contains(r.track);
    const std::string why = frozen ? id + " (" + model::trackLabel(s, r.track) + ") is frozen"
                            : r.elsewhere
                                ? id + " of branch '" + r.in.branch + "' is not on this branch"
                                : id + " was removed while it recorded";
    std::string kept, hint;
    if (!file.empty()) {
        kept = "; it is kept: " + file;
        hint = frozen ? "track.unfreeze " + id +
                            ", then project.recover places it where it was played "
                            "(project.recoverable lists it)"
               : r.elsewhere
                   ? "branch.switch {name: \"" + r.in.branch +
                         "\"}, then project.recover places it where it was played, or here "
                         "project.recover {files, track} on another track "
                         "(project.recoverable lists it)"
                   : "project.recover {files, track} places it on another track "
                     "(project.recoverable lists it)";
    } else {
        kept = ", and no file holds it";
        hint = frozen ? "track.unfreeze " + id + ", then record again"
                      : "record again on another track";
    }
    info.warnings.push_back({frozen ? "record.frozen_skipped" : "record.track_removed",
                             why + ", so its recording was not placed" + kept, "/track", hint, id,
                             file});
    info.track = r.track.str();
    info.file = r.file.string();
    const double rate = r.sampleRate > 0 ? r.sampleRate : s.project->sampleRate;
    info.seconds = static_cast<double>(r.frames) / rate;
    info.lostFrames = static_cast<std::int64_t>(r.overflowFrames);
    return info;
}

// --- midi_overdub -----------------------------------------------------------------------

// The track's MIDI items that a pass may lie over, and what keeps one from taking its notes. A
// take that follows the project's context is left alone (ADR-0098, following is playback): a pass
// never changes what it sounds and never loses what was played.
struct Under {
    enum class Kept : std::uint8_t { No, Follows, Locked };
    Id item;
    std::int64_t from, to;
    Kept kept;
};

// Where in the song the material of an item's take begins: after its start if the take begins
// before its notes (a negative offset).
std::int64_t materialFrom(const model::Session& s, const model::Item& it, const model::Take& take,
                          double rate) {
    const double beat = model::itemSpan(s, it).startBeat - take.startOffset / take.playrate;
    return time::samplesAt(s.timeMap->secondsAt(beat), rate);
}

std::vector<Under> itemsUnder(const model::Session& s, Id track, double rate) {
    std::vector<Under> out;
    for (const auto& e : s.items) {
        const model::Item& it = *e.value;
        if (it.track != track || it.lane) continue;  // a fixed lane's items are not played
        const model::Take* active = model::activeTake(s, &it);
        if (!active || !active->source || active->source->kind != model::Kind::Midi) continue;
        auto [from, to] = itemSamples(s, it, rate);
        // Code that is run again puts its notes where it put them, so nothing goes before those.
        if (active->startOffset < 0 && !it.loop &&
            (active->music || s.midi.find(*active->source)->musicBase))
            from = std::min(to, materialFrom(s, it, *active, rate));
        out.push_back({e.id, from, to,
                       active->follow != model::ClipFollow::None ? Under::Kept::Follows
                       : it.locked                               ? Under::Kept::Locked
                                                                 : Under::Kept::No});
    }
    return out;
}

// The item a step of an older history merged a whole pass into: the one under its first heard
// position `at`. None when there is none, or when it follows (`kept` names it).
std::optional<Id> overdubTarget(const model::Session& s, Id track, std::int64_t at, double rate,
                                std::optional<Under>& kept) {
    const double atBeat = s.timeMap->beatAt(static_cast<double>(at) / rate);
    for (const auto& e : s.items) {
        const model::Item& it = *e.value;
        if (it.track != track || !it.activeTake) continue;
        const model::Take* old = s.takes.find(*it.activeTake);
        if (!old || !old->source || old->source->kind != model::Kind::Midi) continue;
        const model::ItemSpan span = model::itemSpan(s, it);
        if (atBeat < span.startBeat || atBeat >= s.timeMap->beatAt(span.endSec)) continue;
        if (old->follow == model::ClipFollow::None) return e.id;
        kept = Under{e.id, 0, 0, Under::Kept::Follows};
        return std::nullopt;
    }
    return std::nullopt;
}

// Where passes are merged: the takes of `items`, which play take number `take` of the same notes,
// and as further takes of `pieces`, the comp those items are of (or the items alone).
struct Merge {
    std::vector<Id> items, pieces;
    std::size_t take = 0;
};

const midi::Sequence& notesOf(const model::Session& s, Id take) {
    return s.midi.find(*s.takes.find(take)->source)->sequence;
}

std::size_t activeIndex(const model::Session& s, Id item) {
    const model::Item& it = *s.items.find(item);
    return static_cast<std::size_t>(std::find(it.takes.begin(), it.takes.end(), *it.activeTake) -
                                    it.takes.begin());
}

Merge mergeInto(const model::Session& s, Id item) {
    Merge out{{item}, {item}, activeIndex(s, item)};
    if (auto run = model::compRun(s, item, {}); run && run->size() > 1) {
        out.pieces.clear();
        for (const auto& p : *run) out.pieces.push_back(p.item);
        // A piece that can't be edited keeps its takes; the rest then is no comp any more.
        if (std::any_of(out.pieces.begin(), out.pieces.end(),
                        [&](Id p) { return s.items.find(p)->locked; }))
            out.pieces = {item};
    }
    return out;
}

// Whether what goes into `b` is one take with what goes into `a`.
bool together(const model::Session& s, const Merge& a, const Merge& b) {
    if (a.items.front() == b.items.front()) return true;
    return a.pieces == b.pieces && a.take == b.take &&
           notesOf(s, *s.items.find(a.items.front())->activeTake) ==
               notesOf(s, *s.items.find(b.items.front())->activeTake);
}

// Moves what a sequence has before tick 0 there, and everything else with it. Returns how far.
std::int64_t startAtZero(midi::Sequence& seq) {
    std::int64_t by = 0;
    for (const auto& n : seq.notes) by = std::max(by, -n.start);
    for (const auto& c : seq.controls) by = std::max(by, -c.tick);
    if (by == 0) return 0;
    for (auto& n : seq.notes) n.start += by;
    for (auto& c : seq.controls) c.tick += by;
    for (auto& x : seq.sysex) x.tick += by;
    seq.length += by;
    return by;
}

// Layers the passes onto the take the items of `into` play, as one new take (the old one stays for
// undo and take switching).
Result<std::vector<RecordedInfo>> overdubMidi(model::EditTxn& t, const model::Session& s,
                                              const RecordedTake& r, const std::vector<Run>& runs,
                                              const std::vector<Pass>& passes, double rate,
                                              const Merge& into, const Placement& how) {
    const bool whole = how.overdubAll;
    const model::Item& it = *s.items.find(into.items.front());
    const model::Take* old = s.takes.find(*it.activeTake);
    const model::ItemSpan span = model::itemSpan(s, it);
    midi::Sequence seq = notesOf(s, *it.activeTake);
    const double ppq = seq.ppq;
    auto tick = [&](std::int64_t sample) {
        const double beat = s.timeMap->beatAt(static_cast<double>(sample) / rate);
        return static_cast<std::int64_t>(
            std::llround(((beat - span.startBeat) * old->playrate + old->startOffset) * ppq));
    };
    // An older step left what was played in a loop's repeats behind the loop's end.
    const std::int64_t loop = whole && it.loop ? seq.length : 0;
    const auto from = static_cast<std::int64_t>(std::llround(span.startSec * rate));
    const auto to = static_cast<std::int64_t>(std::llround(span.endSec * rate));
    for (const Pass& pass : passes)
        for (Stretch heard : pass.heard) {
            if (!whole) heard = {std::max(from, heard.from), std::min(to, heard.to)};
            appendRecorded(seq, runs[pass.run].played, heard, tick, loop);
        }
    const std::int64_t earlier = startAtZero(seq);
    finish(seq, runs);
    std::vector<RecordedInfo> infos;
    for (const Id piece : into.pieces) {
        const model::Item& of = *s.items.find(piece);
        const Id was = of.takes[into.take];
        const auto& previous = *s.midi.find(*s.takes.find(was)->source);
        model::MidiSource src;
        src.sequence = seq;
        music_code::preserveMidi(s, *s.takes.find(was), previous, src);
        const auto read = [&, source = t.create(std::move(src), was)](model::Take& x) {
            x.source = source;
            // Later in the source by as much as that begins earlier in the song.
            const double beats = static_cast<double>(earlier) / ppq;
            x.startOffset += beats;
            if (!x.context.empty()) x.contextPhase -= beats;
        };
        if (how.playedOnly) {
            t.modify<model::Take>(was, read);
            continue;
        }
        model::Take take = *s.takes.find(was);
        read(take);
        take.name = (old->name.empty() ? std::string("MIDI") : old->name) + " overdub";
        auto copied = copyTake(s, t, was, std::move(take));
        if (!copied) return copied.error();
        const Id tk = *copied;
        const bool played =
            std::find(into.items.begin(), into.items.end(), piece) != into.items.end();
        t.modify<model::Item>(piece, [&](model::Item& x) {
            x.takes.push_back(tk);
            if (played) x.activeTake = tk;
        });
        if (!played) continue;
        RecordedInfo info;
        info.warnings = recordingWarnings(r);
        info.track = r.track.str();
        info.item = piece.str();
        info.take = tk.str();
        info.takes = {tk.str()};
        info.seconds = static_cast<double>(r.frames) / rate;
        info.lostFrames = static_cast<std::int64_t>(r.overflowFrames);
        infos.push_back(std::move(info));
    }
    // Its routes, settled here and never refused (ADR-0096): a
    // recording always commits, and the routes past the limit are named.
    if (infos.empty()) return infos;
    for (const model::RouteNotCopied& d : settleCopiedRoutes(t, true))
        infos.front().warnings.push_back({"modulation.not_copied", d.message,
                                          "/modulations/" + d.original.str(), "", r.track.str(), "",
                                          d.reason});
    return infos;
}

// The item that was left alone, for the info of what lies beside it.
RecordingWarning keptBeside(const RecordedTake& r, const Under& kept) {
    if (kept.kept == Under::Kept::Locked)
        return {"record.stack_skipped",
                "the item " + kept.item.str() +
                    " is locked, so the played notes are a new item beside it, not merged into it",
                "/item",
                "item.set {locked: false} to record into it",
                r.track.str(),
                r.file.string()};
    return {"record.follow_kept",
            "the item " + kept.item.str() +
                " follows the project's context, so the played notes are a new item "
                "beside it, not merged into it: it sounds as before",
            "/item",
            "take.bake it first to overdub into what it sounds as, or keep both layered",
            r.track.str(),
            r.file.string()};
}

RecordedInfo infoOf(const RecordedTake& r, const ItemPlan& ip, double rate) {
    RecordedInfo info;
    info.track = r.track.str();
    if (!r.isMidi) info.file = r.file.string();
    info.seconds = static_cast<double>(ip.end - ip.start) / rate;
    info.lostFrames = static_cast<std::int64_t>(r.overflowFrames);  // events, for MIDI
    info.warnings = recordingWarnings(r);
    return info;
}

// Makes the take of a pass (into ItemPlan::takes) for the item `piece`, or for a new one (none).
using MakeTake = std::function<model::Take(std::size_t pass, std::optional<Id> piece)>;

// The passes as new takes of every piece of `st`: each reads the recording by the same timeline
// mapping, so before the pass starts and after it ends a take is silent, and the pieces of a run
// still continue one another. What the passes cover is then heard through those takes, and
// everything outside keeps what it played (hearPasses).
Result<RecordedInfo> stackPasses(model::EditTxn& t, const model::Session& s, const RecordedTake& r,
                                 const ItemPlan& ip, double rate, const StackTarget& st,
                                 const StackEnv& env, const MakeTake& make) {
    RecordedInfo info = infoOf(r, ip, rate);
    info.stacked = true;
    const std::size_t base = s.items.find(st.target)->takes.size();
    bool followed = false;
    std::vector<std::vector<Id>> made(st.pieces.size());
    for (std::size_t m = 0; m < st.pieces.size(); ++m) {
        const model::Item& it = *s.items.find(st.pieces[m]);
        for (std::size_t k = 0; k < ip.takes.size(); ++k)
            made[m].push_back(t.create(make(k, st.pieces[m]), st.pieces[m]));
        const auto [from, to] = itemSamples(s, it, rate);
        if (r.isMidi && from < ip.end && to > ip.start && it.activeTake)
            if (const model::Take* was = s.takes.find(*it.activeTake))
                followed = followed || was->follow != model::ClipFollow::None;
        t.modify<model::Item>(st.pieces[m], [&](model::Item& x) {
            x.takes.insert(x.takes.end(), made[m].begin(), made[m].end());
        });
    }
    std::vector<RecordingWarning> compWarnings;
    auto newest = hearPasses(env, t, s, st, ip, rate, made, base, r.isMidi, compWarnings);
    if (!newest) return std::move(newest).error();
    for (auto& w : compWarnings) {
        w.track = r.track.str();
        w.file = r.file.string();
        info.warnings.push_back(std::move(w));
    }
    for (std::size_t m = 0; m < st.pieces.size(); ++m)
        if (st.pieces[m] == st.target) {
            info.item = st.target.str();
            for (Id tk : made[m]) info.takes.push_back(tk.str());
            info.take = made[m][*newest].str();
        }
    if (followed)
        info.warnings.push_back(
            {"record.follow_kept",
             "the item " + st.target.str() +
                 " followed the project's context: the pass is its new take, heard where it was "
                 "recorded, and the following take stays as another take, untouched",
             "/item", "take.activate the following take to hear it again", r.track.str(),
             r.file.string()});
    warnBeyond(s, r, ip, rate, st, info);
    warnGroup(s, r, ip, env, info);
    return info;
}

// The passes as takes of a new item.
RecordedInfo addItem(model::EditTxn& t, const model::Session& s, const RecordedTake& r,
                     const ItemPlan& ip, double rate, const MakeTake& make) {
    model::Item item;
    item.track = r.track;
    model::placeItemSeconds(s, item, static_cast<double>(ip.start) / rate,
                            static_cast<double>(ip.end) / rate);  // in the track's timebase
    RecordedInfo info = infoOf(r, ip, rate);
    std::optional<Id> active;
    for (std::size_t k = 0; k < ip.takes.size(); ++k) {
        const Id take = t.create(make(k, {}));
        item.takes.push_back(take);
        info.takes.push_back(take.str());
        if (ip.takes[k].whole) active = take;  // the newest whole pass...
    }
    item.activeTake = active.value_or(item.takes.back());  // ...or the last one
    info.take = item.activeTake->str();
    info.item = t.create(std::move(item)).str();
    return info;
}

// The runs on the timeline: one per loop pass and per seek, or one.
std::vector<Run> runsOf(const RecordedTake& r, double rate) {
    std::vector<RecordedSegment> segs = r.segments;
    if (segs.empty()) segs.push_back({0, r.startSample});
    std::vector<Run> runs;
    for (std::size_t k = 0; k < segs.size(); ++k) {
        const RecordedSegment* next = k + 1 < segs.size() ? &segs[k + 1] : nullptr;
        const std::int64_t to = next ? std::min(r.frames, next->fileFrame) : r.frames;
        if (to <= segs[k].fileFrame) continue;
        Run run{segs[k].fileFrame,
                to,
                k,
                {},
                {},
                detail::songMap(segs, r.anchors, k, rate),
                0,
                0,
                0,
                {}};
        run.start = std::llround(run.map.songAt(static_cast<double>(run.from)));
        run.end = std::llround(run.map.songAt(static_cast<double>(run.to)));
        run.begins = k == 0 ? std::max(run.start, r.begins.value_or(run.start)) : run.start;
        if (segs[k].loop) run.began = *segs[k].loop;
        if (next && next->loop) run.ended = *next->loop;
        if (r.isMidi) {
            run.played = performanceOf(r, run);
            if (r.begins)
                run.played.before = runs.empty() ? std::vector<Performance::Control>()
                                                 : leftAt(runs.back().played, INT64_MAX);
        }
        runs.push_back(std::move(run));
    }
    return runs;
}

// Whether the take says which loop's wrap began each run. A step of an older history doesn't, and
// placing it again has to give what it gave: takes of the loop the recording started in.
bool namesLoops(const RecordedTake& r) {
    return std::any_of(r.segments.begin(), r.segments.end(),
                       [](const RecordedSegment& run) { return run.loop.has_value(); });
}

// The loops that wrapped, the one that did so last at the end.
std::vector<RecordedLoop> wrappedLoops(const std::vector<Run>& runs) {
    std::vector<RecordedLoop> out;
    for (const Run& run : runs)
        for (const RecordedLoop& loop : {run.began, run.ended}) {
            if (!loop.active()) continue;
            std::erase(out, loop);
            out.push_back(loop);
        }
    return out;
}

// What of `whole` none of `taken` covers.
std::vector<Stretch> outside(Stretch whole, const std::vector<Stretch>& taken) {
    std::vector<Stretch> left{whole};
    for (const Stretch& t : taken) {
        std::vector<Stretch> next;
        for (const Stretch& s : left)
            for (const Stretch& part :
                 {Stretch{s.from, std::min(s.to, t.from)}, Stretch{std::max(s.from, t.to), s.to}})
                if (part.to > part.from) next.push_back(part);
        left = std::move(next);
    }
    return left;
}

// The items: the range of each loop, with a take per pass over it, and an item for each stretch a
// run played outside of them; within the punch range and never before the timeline's start
// (material outside stays in the file, skipped by the take). Two items over one another would both
// sound, so of two loops that overlap the later one has the common part, with the passes of both.
std::vector<ItemPlan> itemsOf(const RecordedTake& r, const std::vector<Run>& runs,
                              const TransportRange& punch, double rate) {
    const auto punchFrom = static_cast<std::int64_t>(std::llround(punch.start * rate));
    const auto punchTo = static_cast<std::int64_t>(std::llround(punch.end * rate));
    const auto clip = [&](ItemPlan& ip) {
        if (punch.enabled) {
            ip.start = std::max(ip.start, punchFrom);
            ip.end = std::min(ip.end, punchTo);
        }
        ip.start = std::max<std::int64_t>(ip.start, 0);
        return ip.end > ip.start;
    };
    const bool names = namesLoops(r);
    // The song may stand between two samples as it wraps, and a run then begins a sample late: one
    // of the recording's, which are up to four of the song's at a playrate.
    const std::int64_t rounded = !names ? 0 : r.atPlayrate ? std::llround(model::kMaxPlayrate) : 1;
    std::vector<ItemPlan> items;
    const auto addPasses = [&](Stretch range) {
        ItemPlan ip{range.from, range.to, {}};
        if (!clip(ip)) return;
        for (std::size_t k = 0; k < runs.size(); ++k) {
            std::int64_t from = runs[k].begins, to = runs[k].end;
            if (to <= std::max(from, ip.start) || from >= ip.end) continue;
            if (from <= ip.start + rounded) from = ip.start;
            if (to >= ip.end - rounded) to = ip.end;
            ip.takes.push_back({k, from == ip.start && to == ip.end, {{from, to}}});
        }
        if (!ip.takes.empty()) items.push_back(std::move(ip));
    };
    const auto addRun = [&](std::size_t k, Stretch part) {
        ItemPlan ip{part.from, part.to, {}};
        if (!clip(ip)) return;
        ip.takes.push_back({k, true, {{ip.start, ip.end}}});
        items.push_back(std::move(ip));
    };
    std::vector<RecordedLoop> loops;
    if (names)
        loops = wrappedLoops(runs);
    else if (runs.size() > 1 && r.loop.active())
        loops = {r.loop};
    std::vector<Stretch> taken;
    for (auto loop = loops.rbegin(); loop != loops.rend(); ++loop) {
        for (const Stretch& part : outside({loop->start, loop->end}, taken)) addPasses(part);
        taken.push_back({loop->start, loop->end});
    }
    if (!names && !loops.empty()) return items;
    for (std::size_t k = 0; k < runs.size(); ++k) {
        Stretch played{runs[k].begins, runs[k].end};
        if (runs[k].ended.active()) played.to = std::min(played.to, runs[k].ended.end);
        // The way into the loop the recording started with is no pass of it.
        if (k == 0 && r.loop.active() && runs[k].ended == r.loop)
            played.from = std::max(played.from, r.loop.start);
        for (const Stretch& part : outside(played, taken)) addRun(k, part);
    }
    if (names)
        std::stable_sort(items.begin(), items.end(),
                         [](const ItemPlan& a, const ItemPlan& b) { return a.start < b.start; });
    return items;
}

// Adds the passes of `more`, which begins no earlier than `ip`: one that is in both is one take.
void join(ItemPlan& ip, ItemPlan more) {
    ip.end = std::max(ip.end, more.end);
    for (Pass& pass : more.takes) {
        const auto at =
            std::lower_bound(ip.takes.begin(), ip.takes.end(), pass.run,
                             [](const Pass& p, std::size_t run) { return p.run < run; });
        if (at == ip.takes.end() || at->run != pass.run) {
            ip.takes.insert(at, std::move(pass));
            continue;
        }
        for (const Stretch& s : pass.heard)
            if (at->heard.back().to == s.from)
                at->heard.back().to = s.to;
            else
                at->heard.push_back(s);
    }
}

// The project's media source for a recorded file. A known hash may reuse one; a file whose hash is
// not known yet gets an empty one, and is listed in `unhashed`.
Id sourceOf(model::EditTxn& t, const model::Session& s, const RecordedTake& r, double rate,
            const Placement& how, PlacedTakes& out) {
    std::error_code ec;
    const fs::path relative = how.media.empty() ? fs::path() : fs::relative(r.file, how.media, ec);
    const bool inside = !ec && !relative.empty() && *relative.begin() != "..";
    const std::string path = inside ? relative.generic_string() : r.file.string();
    std::string hash = r.hash;
    if (hash.empty() && how.knownHash) hash = how.knownHash(path);
    if (const auto known = model::mediaSourceWithHash(s, hash)) return *known;
    model::MediaSource md;
    md.path = path;
    md.hash = hash;
    md.format = "wav";
    md.sampleRate = rate;  // the device's (resampled to the plan's rate on playback)
    if (const auto head = audio::inspectWavStream(r.file))
        md.channels = static_cast<int>(head->channels);
    md.frames = r.frames;
    md.recording = r.recording;
    const Id source = t.create(std::move(md));
    if (hash.empty()) out.unhashed.emplace_back(source, r);
    return source;
}

std::string passName(std::string name, const ItemPlan& ip, std::size_t pass) {
    return ip.takes.size() > 1 ? name + " pass " + std::to_string(pass + 1) : std::move(name);
}

// How a run's file is read: from `frame` at the song's `song` on, at a speed, along `points` if the
// song's own speed changed too much for one.
struct Reading {
    double frame = 0, song = 0, speed = 1;
    std::vector<RecordedAnchor> points;
};

// A machine's sways, and is kept as it is where that puts every frame within a millisecond of where
// it was played. The project's own playrate is undone as it was.
Reading readingOf(const Run& run, double rate, const RecordedTake& take) {
    const auto from = static_cast<double>(run.from), to = static_cast<double>(run.to);
    const double begins = run.map.songAt(from), ends = run.map.songAt(to);
    std::vector<RecordedAnchor> line{{run.from, begins}};
    for (const RecordedAnchor& p : run.map.points())
        if (p.fileFrame > run.from && p.fileFrame < run.to) line.push_back(p);
    line.push_back({run.to, ends});
    // How far the song was behind and ahead of a straight reading.
    const auto missed = [&](const Reading& reading) {
        double behind = 0, ahead = 0;
        for (const RecordedAnchor& p : line) {
            const double off = p.timeline - reading.song -
                               (static_cast<double>(p.fileFrame) - reading.frame) / reading.speed;
            behind = std::min(behind, off);
            ahead = std::max(ahead, off);
        }
        return std::pair{behind, ahead};
    };
    if (take.atPlayrate) {
        constexpr double kStraight = .02;  // frames: less than anyone's sample
        constexpr double kTape = .00002, kStretcher = .0005;
        constexpr double kDigits = 1e10;  // the song's clock has no more
        Reading out{
            from, begins, std::round((to - from) / (ends - begins) * kDigits) / kDigits, {}};
        const auto [behind, ahead] = missed(out);
        if (std::max(-behind, ahead) > kStraight)
            out.points = detail::thinned(line, rate * (take.tape ? kTape : kStretcher));
        return out;
    }
    Reading out{from, static_cast<double>(run.start), 1, {}};
    if (const auto [behind, ahead] = missed(out); std::max(-behind, ahead) <= rate * 0.001)
        return out;
    out.speed = (to - from) / static_cast<double>(run.end - run.start);
    const auto [behind, ahead] = missed(out);
    if (ahead - behind <= rate * 0.004)
        out.song += (behind + ahead) / 2;  // as far off on both sides
    else
        out.points = detail::thinned(line, rate * 0.0005);
    return out;
}

MakeTake audioTakes(const model::Session& s, const RecordedTake& r, const std::vector<Run>& runs,
                    const ItemPlan& ip, double rate, Id source) {
    std::vector<Reading> readings;
    for (const Pass& pass : ip.takes) readings.push_back(readingOf(runs[pass.run], rate, r));
    return
        [&, rate, source, readings = std::move(readings)](std::size_t k, std::optional<Id> piece) {
            const Reading& reading = readings[k];
            const auto start = static_cast<double>(
                piece ? itemSamples(s, *s.items.find(*piece), rate).first : ip.start);
            model::Take take;
            take.source = source;
            take.playrate = reading.speed;
            if (r.tape) take.preservePitch = false;
            take.startOffset = (reading.frame + (start - reading.song) * reading.speed) /
                               rate;  // < 0: silence first
            for (const RecordedAnchor& p : reading.points)
                take.stretchMarkers.push_back(
                    {static_cast<double>(p.fileFrame) / rate, (p.timeline - start) / rate, 0});
            if (!model::validateWarpMap(take)) take.stretchMarkers.clear();
            if (!take.stretchMarkers.empty()) take.startOffset = model::audioSourceAt(take, 0);
            take.name = passName(r.file.stem().string(), ip, k);
            return take;
        };
}

// A source per take in the project's PPQ, with what was played; `layered`: one, with all passes.
// Those for the pieces of a comp run start at the run's start and differ in their offsets, as
// item.split leaves them.
MakeTake midiTakes(model::EditTxn& t, const model::Session& s, const RecordedTake& r,
                   const std::vector<Run>& runs, const ItemPlan& ip, double rate,
                   const StackTarget* stacked, bool layered) {
    double origin = s.timeMap->beatAt(static_cast<double>(ip.start) / rate);
    std::int64_t end = ip.end;
    if (stacked) {
        origin = model::itemSpan(s, *s.items.find(stacked->pieces.front())).startBeat;
        // What was played past the item is kept.
        end = std::max(end, itemSamples(s, *s.items.find(stacked->pieces.back()), rate).second);
    }
    const auto tick = [&s, rate, origin](std::int64_t sample) {
        const double beat = s.timeMap->beatAt(static_cast<double>(sample) / rate) - origin;
        return static_cast<std::int64_t>(std::llround(beat * s.project->ppq));
    };
    std::vector<midi::Sequence> played;
    for (const Pass& pass : ip.takes) {
        if (played.empty() || !layered) {
            played.emplace_back();
            played.back().ppq = s.project->ppq;
            played.back().length = tick(end);
        }
        for (const Stretch& heard : pass.heard)
            appendRecorded(played.back(), runs[pass.run].played, heard, tick);
    }
    for (midi::Sequence& seq : played) finish(seq, runs);
    const std::string& track = s.tracks.find(r.track)->name;
    return [&, played = std::move(played), origin,
            name = (track.empty() ? r.track.str() : track) + " MIDI"](std::size_t k,
                                                                      std::optional<Id> piece) {
        model::MidiSource source;
        source.sequence = played[k];
        model::Take take;
        take.source = t.create(std::move(source), piece);
        if (piece) take.startOffset = model::itemSpan(s, *s.items.find(*piece)).startBeat - origin;
        take.name = passName(name, ip, k);
        return take;
    };
}

// Where an item plan goes: onto an existing item, as takes or merged into its notes, or an item of
// its own.
struct Place {
    ItemPlan plan;
    StackTarget over;
    std::optional<Merge> into;    // midi_overdub
    std::optional<Under> kept;    // an item under it the overdub left alone
    bool layered = false;         // midi_overdub: the passes are one take
    std::vector<ItemPlan> apart;  // the items it makes if it can't go `into` one
};

// Which controls of a recording count where nothing else was played: those a later note was played
// with, or all if there is no note, and those that let go of what an earlier part leaves down.
class LoneControls {
  public:
    explicit LoneControls(const std::vector<Run>& runs) : runs_(runs) {
        for (std::size_t k = 0; k < runs.size(); ++k)
            for (const Performance::Note& note : runs[k].played.notes)
                last_ = std::max(last_.value_or(Moment{}), Moment{k, note.on});
    }
    // `at`: a control's place among those of run `k`; `from`: where its part begins.
    bool counts(std::size_t k, std::size_t at, std::int64_t from) const {
        const Performance::Control& c = runs_[k].played.controls[at];
        if (!last_ || Moment{k, c.at} <= *last_) return true;
        if (!letsGo(c.control)) return false;
        for (std::size_t run = k + 1; run-- > 0;) {
            const auto& controls = runs_[run].played.controls;
            for (std::size_t i = run == k ? at : controls.size(); i-- > 0;) {
                const midi::Control& was = controls[i].control;
                if (detail::sameController(was, c.control))
                    return !letsGo(was) && (run != k || controls[i].at < from);
            }
        }
        return false;
    }

  private:
    using Moment = std::pair<std::size_t, std::int64_t>;  // run, song
    const std::vector<Run>& runs_;
    std::optional<Moment> last_;  // where the last note begins
};

// midi_overdub: `ip` cut at the items under it. What lies over one goes into it, and what was
// played before, between and past them is an item of its own; a note is where it began. Controls
// alone make one if they count (LoneControls).
std::vector<Place> overdubPlaces(const model::Session& s, const std::vector<Run>& runs,
                                 const std::vector<Under>& under, const ItemPlan& ip) {
    const LoneControls lone(runs);
    std::vector<Place> places;
    for (std::int64_t at = ip.start; at < ip.end;) {
        const auto free = std::find_if(under.begin(), under.end(), [&](const Under& u) {
            return u.kept == Under::Kept::No && u.from <= at && at < u.to;
        });
        std::int64_t to = ip.end;
        if (free != under.end())
            to = std::min(to, free->to);
        else
            for (const Under& u : under)
                if (u.kept == Under::Kept::No && u.from > at) to = std::min(to, u.from);
        Place place;
        place.plan = {at, to, {}};
        bool controls = false;
        std::vector<Stretch> notes;
        for (const Pass& pass : ip.takes) {
            Pass part{pass.run, pass.whole, {}};
            const Performance& played = runs[pass.run].played;
            for (const Stretch& h : pass.heard) {
                Stretch in{std::max(h.from, at), std::min(h.to, to), h.goesOn || h.from < at, 0};
                if (in.to <= in.from) continue;
                in.rings = h.to - in.to;
                part.heard.push_back(in);
                for (const auto& note : played.notes)
                    if (const auto heard = heardOf(note, in)) notes.push_back(*heard);
                // What was struck in the part before rings on through this one.
                controls = controls || (in.goesOn && sustainedAt(played, in.from));
                const auto& moved = played.controls;
                for (std::size_t i = 0; i < moved.size() && !controls; ++i)
                    controls = moved[i].at >= in.from && moved[i].at < in.to &&
                               (free != under.end() || lone.counts(pass.run, i, in.from));
            }
            if (!part.heard.empty()) place.plan.takes.push_back(std::move(part));
        }
        at = to;
        if (notes.empty() && !controls) continue;
        ItemPlan own = std::move(place.plan);
        for (const Stretch& note : notes) own.end = std::max(own.end, note.to);
        // Its item lets go at its end of what is still held. If the next part goes on with it, that
        // begins with it, so nothing comes up in between.
        for (Pass& pass : own.takes)
            for (Stretch& h : pass.heard)
                if (h.rings > 0) h.holds = own.end - h.to;
        if (free != under.end()) {
            place.into = mergeInto(s, free->item);
            place.apart = {own};
            place.plan = std::move(own);
            place.plan.end = to;
            for (Pass& pass : place.plan.takes)
                for (Stretch& h : pass.heard) h.rings = h.holds = 0;  // the item cuts its notes
        } else {
            place.layered = true;
            place.plan = std::move(own);
            for (const Stretch& note : notes)
                for (const Under& u : under)
                    if (!place.kept && u.kept != Under::Kept::No && u.from <= note.from &&
                        note.from < u.to)
                        place.kept = u;
        }
        places.push_back(std::move(place));
    }
    return places;
}

// All passes over one item, or over the pieces of one comp, go into it together.
std::vector<Place> placesOf(const model::Session& s, const RecordedTake& r,
                            const std::vector<Run>& runs, std::vector<ItemPlan> items, double rate,
                            bool overdub, const Placement& how) {
    const bool names = namesLoops(r);
    const std::vector<Under> under =
        overdub && how.overdubAll ? itemsUnder(s, r.track, rate) : std::vector<Under>{};
    std::vector<Place> places;
    const auto add = [&](Place place) {
        const auto same = std::find_if(places.begin(), places.end(), [&](const Place& p) {
            return place.into ? p.into && together(s, *p.into, *place.into)
                              : !place.over.pieces.empty() && p.over.pieces == place.over.pieces;
        });
        if (same == places.end()) {
            places.push_back(std::move(place));
            return;
        }
        if (place.into && std::find(same->into->items.begin(), same->into->items.end(),
                                    place.into->items.front()) == same->into->items.end())
            same->into->items.push_back(place.into->items.front());
        join(same->plan, std::move(place.plan));
        std::move(place.apart.begin(), place.apart.end(), std::back_inserter(same->apart));
    };
    for (ItemPlan& ip : items) {
        if (overdub && how.overdubAll) {
            for (Place& place : overdubPlaces(s, runs, under, ip)) add(std::move(place));
            continue;
        }
        Place place;
        place.plan = std::move(ip);
        const ItemPlan& plan = place.plan;
        if (overdub) {
            const std::int64_t at = names
                                        ? std::max(runs[plan.takes.front().run].begins, plan.start)
                                        : runs.front().start;
            if (const auto into = overdubTarget(s, r.track, at, rate, place.kept))
                place.into = Merge{{*into}, {*into}, activeIndex(s, *into)};
            if (place.into) place.apart.push_back(plan);
            if (place.into && !names) {
                // An older step layered every run, whatever the loop and the punch cut.
                place.plan.takes.clear();
                for (std::size_t k = 0; k < runs.size(); ++k)
                    place.plan.takes.push_back({k, true, {{INT64_MIN, INT64_MAX}}});
                // Every plan asks for the same place here, so this is the first of them.
                place.apart.insert(place.apart.end(), std::next(items.begin()), items.end());
                places.clear();
                places.push_back(std::move(place));
                return places;
            }
        } else if (how.stack) {
            place.over = stackTarget(s, r, plan, rate, r.isMidi);
        }
        add(std::move(place));
    }
    return places;
}

// `ip` with its passes layered into one take.
ItemPlan oneTake(const ItemPlan& ip) { return {ip.start, ip.end, {ip.takes.back()}}; }

// midi_overdub into `place.into`. A looping item repeats what is merged into it. Where that is more
// than a track may hold, the commit would be refused with every other recording of the pass, so
// the notes are laid as items of their own.
Result<std::vector<RecordedInfo>> layOverdub(model::EditTxn& t, const model::Session& s,
                                             const RecordedTake& r, const std::vector<Run>& runs,
                                             const Place& place, double rate,
                                             const Placement& how) {
    const bool whole = how.overdubAll;
    const std::vector<Id>& items = place.into->items;
    const bool repeats =
        std::any_of(items.begin(), items.end(), [&](Id it) { return s.items.find(it)->loop; });
    const model::EditTxn before = t;
    auto merged = overdubMidi(t, s, r, runs, place.plan.takes, rate, *place.into, how);
    if (!merged || !repeats) return merged;
    const Status valid = model::checkInvariants(t.preview());
    if (valid || valid.error().code != "midi.budget") return merged;
    t = before;
    std::vector<RecordedInfo> out;
    for (const ItemPlan& plan : place.apart) {
        out.push_back(addItem(t, s, r, whole ? oneTake(plan) : plan, rate,
                              midiTakes(t, s, r, runs, plan, rate, nullptr, whole)));
        out.back().warnings.push_back(
            {"record.loop_kept",
             "the loop of " + items.front().str() +
                 " would repeat more events than a track may hold, so the played notes are a new "
                 "item beside it, not merged into it: it sounds as before",
             "/item", "shorten the item or thin the controllers to overdub into its loop",
             r.track.str(), r.file.string()});
    }
    return out;
}
}  // namespace

Result<PlacedTakes> placeTakes(model::EditTxn& t, const model::Session& s,
                               const std::vector<RecordedTake>& takes, const Placement& how) {
    PlacedTakes out;
    StackEnv env{how.comp, {}};
    for (const auto& r : takes)
        if (const model::Track* tr = s.tracks.find(r.track); tr && !tr->freeze && !r.elsewhere)
            env.recorded.push_back(r.track);
    for (const RecordedTake& r : takes) {
        const double rate = r.sampleRate > 0 ? r.sampleRate : s.project->sampleRate;
        if (r.frames <= 0) continue;
        // A track removed since has nowhere to put it, and a frozen one takes no new items
        // (validateFrozenEdit refuses the whole commit): leave its recording out with a warning,
        // keep the file, and place every other track's.
        const model::Track* track = r.elsewhere ? nullptr : s.tracks.find(r.track);
        if (!track || track->freeze) {
            out.infos.push_back(notPlaced(s, r));
            continue;
        }
        const std::vector<Run> runs = runsOf(r, rate);
        // Files that were recorded together are read at the same speeds.
        std::vector<Run> reads = runsOf(detail::longestOf(takes, r), rate);
        if (reads.size() < runs.size()) reads = runs;
        std::vector<ItemPlan> items = itemsOf(r, runs, how.punch, rate);
        if (items.empty() || (r.isMidi && r.midi.empty())) continue;
        // midi_overdub keeps its own rule: it merges into the items under it. The other modes make
        // a take of the item where the pass starts when asked to.
        const bool overdub = r.isMidi && track->record.mode == model::RecordMode::MidiOverdub;
        const std::vector<Place> places =
            placesOf(s, r, runs, std::move(items), rate, overdub, how);
        const Id source = r.isMidi ? Id{} : sourceOf(t, s, r, rate, how, out);
        for (const Place& place : places) {
            const ItemPlan& ip = place.plan;
            const StackTarget& target = place.over;
            if (place.into) {
                auto laid = layOverdub(t, s, r, runs, place, rate, how);
                if (!laid) return std::move(laid).error();
                std::move(laid->begin(), laid->end(), std::back_inserter(out.infos));
                continue;
            }
            const bool stacked = !target.pieces.empty();
            const MakeTake make = r.isMidi ? midiTakes(t, s, r, runs, ip, rate,
                                                       stacked ? &target : nullptr, place.layered)
                                           : audioTakes(s, r, reads, ip, rate, source);
            if (stacked) {
                auto info = stackPasses(t, s, r, ip, rate, target, env, make);
                if (!info) return std::move(info).error();
                out.infos.push_back(std::move(*info));
                continue;
            }
            RecordedInfo info = addItem(t, s, r, place.layered ? oneTake(ip) : ip, rate, make);
            if (target.skipped) info.warnings.push_back(*target.skipped);
            if (place.kept) info.warnings.push_back(keptBeside(r, *place.kept));
            out.infos.push_back(std::move(info));
        }
    }
    return out;
}

std::vector<Id> itemsReplacedBy(const model::Session& s, const RecordedTake& r,
                                const TransportRange& punch) {
    std::vector<Id> out;
    const model::Track* track = s.tracks.find(r.track);
    if (!track || track->freeze) return out;
    for (const ItemPlan& ip : itemsOf(r, runsOf(r, r.sampleRate), punch, r.sampleRate)) {
        const StackTarget over = stackTarget(s, r, ip, r.sampleRate, r.isMidi);
        out.insert(out.end(), over.pieces.begin(), over.pieces.end());
    }
    return out;
}

Status passBounds(const model::Session& s, const RecordedTake& r) {
    if (r.frames <= 0) return okStatus();
    auto side = detail::recordingInfo(r);
    if (side.sampleRate == 0) side.sampleRate = s.project->sampleRate;
    return recordingBounds(s, side, static_cast<std::uint64_t>(r.frames));
}
}  // namespace supple::engine

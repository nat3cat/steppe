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
#include "music_midi.h"
#include "supple/audio/wav_stream.h"
#include "supple/model/comp.h"
#include "supple/model/freeze.h"
#include "supple/model/groups.h"
#include "supple/model/take_copy.h"

namespace supple::engine {
namespace fs = std::filesystem;
using model::Id;

namespace {

// A recording's runs on the timeline, and the items and takes they become
// (ADR-0015, ADR-0016).
struct Run {
    std::int64_t from, to, t0;  // file frames [from, to) heard from timeline t0
    std::size_t index;          // into the segments (a MIDI event's run)
};
struct TakePlan {
    std::int64_t fileFrame;  // at the item's start (audio)
    bool whole;              // the run covers the whole item
    std::size_t run;         // into the runs
};
struct ItemPlan {
    std::int64_t start, end;
    std::vector<TakePlan> takes;
};

// Adds run `run`'s recorded MIDI heard in [from, to) to `seq`: notes paired
// from note-on/off (a retrigger ends the previous one; still held at the
// run's end: ended there, or at `to`), other channel messages as controls.
template <class TickOf>
void appendRecorded(midi::Sequence& seq, const RecordedTake& r, std::size_t run, std::int64_t from,
                    std::int64_t to, std::int64_t runEnd, TickOf tick) {
    using Address = std::tuple<Id, int, int, int>;  // route, voice, channel, key
    std::map<Address, std::pair<std::int64_t, int>> open;
    auto close = [&](Address key, std::int64_t at, int offVelocity) {
        auto it = open.find(key);
        if (it == open.end()) return;
        const auto [on, velocity] = it->second;
        open.erase(it);
        const auto first = std::max(on, from);
        const auto last = std::min(at, to);
        if (last <= first) return;
        midi::Note n;
        n.start = tick(first);
        n.length = std::max<std::int64_t>(1, tick(last) - n.start);
        n.channel = static_cast<std::uint8_t>(std::get<2>(key));
        n.pitch = static_cast<std::uint8_t>(std::get<3>(key));
        n.velocity = static_cast<std::uint8_t>(velocity);
        n.offVelocity = static_cast<std::uint8_t>(offVelocity);
        seq.notes.push_back(n);
    };
    for (const RecordedMidiEvent& ev : r.midi) {
        if (ev.run != run) continue;
        const int status = ev.bytes[0] & 0xf0, ch = ev.bytes[0] & 0x0f;
        const int b1 = ev.bytes[1], b2 = ev.bytes[2];
        const Address key{ev.route, ev.voice, ch, b1};
        if (status == 0x90 && b2 > 0) {
            close(key, ev.timeline, 0);
            open[key] = {ev.timeline, b2};
        } else if (status == 0x80 || status == 0x90) {
            close(key, ev.timeline, status == 0x80 ? b2 : 0);
        } else if (ev.timeline >= from && ev.timeline < to) {
            midi::Control c;
            c.tick = tick(ev.timeline);
            c.channel = static_cast<std::uint8_t>(ch);
            switch (status) {
                case 0xb0:
                    c.kind = midi::ControlKind::CC;
                    c.number = static_cast<std::uint8_t>(b1);
                    c.value = b2;
                    break;
                case 0xc0:
                    c.kind = midi::ControlKind::ProgramChange;
                    c.value = b1;
                    break;
                case 0xd0:
                    c.kind = midi::ControlKind::ChannelPressure;
                    c.value = b1;
                    break;
                case 0xa0:
                    c.kind = midi::ControlKind::PolyPressure;
                    c.number = static_cast<std::uint8_t>(b1);
                    c.value = b2;
                    break;
                default:  // 0xe0
                    c.kind = midi::ControlKind::PitchBend;
                    c.value = ((b2 << 7) | b1) - 8192;
                    break;
            }
            seq.controls.push_back(c);
        }
    }
    while (!open.empty()) close(open.begin()->first, runEnd, 0);  // still held
}

std::optional<std::vector<RecordingWarning>> recordingWarnings(const RecordedTake& r) {
    if (r.warnings.empty()) return {};
    std::vector<RecordingWarning> out;
    for (const auto& e : r.warnings)
        out.push_back({e.code, e.message, e.path, e.hint, r.track.str(), r.file.string()});
    return out;
}

// --- take stacking (ADR-0103) ----------------------------------------------------------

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
        const model::Take* active = it.activeTake ? s.takes.find(*it.activeTake) : nullptr;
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
    if (!info.warnings) info.warnings.emplace();
    info.warnings->push_back(
        {"record.take_beyond_item",
         "the pass runs " + std::to_string(static_cast<double>(ip.end - to) / rate) +
             " s beyond the end of " + st.pieces.back().str() +
             "; that part stays in the take's file, hidden",
         "/item", "item.set {length} or item.trim reveals it", r.track.str(), r.file.string()});
}

// What a pass makes heard (ADR-0103): each pass over [lo, hi) of the timeline, a newer one over an
// older one, cut to the run [from, to). A stretch no pass covers is not listed (it keeps what it
// played); neighbours of one pass are one stretch.
struct Heard {
    std::int64_t lo, hi;
    std::size_t pass;
};

std::vector<Heard> paintPasses(const std::vector<std::pair<std::int64_t, std::int64_t>>& passes,
                               std::int64_t from, std::int64_t to) {
    std::set<std::int64_t> cuts{from, to};
    for (const auto& [lo, hi] : passes)
        for (const std::int64_t at : {lo, hi})
            if (at > from && at < to) cuts.insert(at);
    std::vector<Heard> out;
    for (auto it = cuts.begin(); std::next(it) != cuts.end(); ++it) {
        const std::int64_t a = *it, b = *std::next(it);
        std::optional<std::size_t> newest;
        for (std::size_t k = 0; k < passes.size(); ++k)
            if (passes[k].first <= a && b <= passes[k].second) newest = k;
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
                               const StackTarget& st, const ItemPlan& ip,
                               const std::vector<Run>& runs, double rate,
                               const std::vector<std::vector<Id>>& made, std::size_t base,
                               bool midi, std::vector<RecordingWarning>& warnings) {
    std::vector<std::pair<std::int64_t, std::int64_t>> passes;
    for (const TakePlan& plan : ip.takes) {
        const Run& run = runs[plan.run];
        passes.emplace_back(std::max(run.t0, ip.start),
                            std::min(run.t0 + (run.to - run.from), ip.end));
    }
    const std::vector<Heard> heard = paintPasses(passes, st.coreStart, st.coreEnd);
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
    if (!info.warnings) info.warnings.emplace();
    info.warnings->push_back(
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
// of the commit are placed as usual.
RecordedInfo notPlaced(const model::Session& s, const RecordedTake& r) {
    RecordedInfo info;
    info.warnings = recordingWarnings(r);
    if (!info.warnings) info.warnings.emplace();
    const std::string id = r.track.str(), file = r.file.string();
    const std::string kept = ", so its recording was not placed; it is kept: " + file;
    if (s.tracks.contains(r.track))
        info.warnings->push_back({"record.frozen_skipped",
                                  id + " (" + model::trackLabel(s, r.track) + ") is frozen" + kept,
                                  "/track",
                                  "track.unfreeze " + id +
                                      ", then project.recover places it where it was played "
                                      "(project.recoverable lists it)",
                                  id, file});
    else
        info.warnings->push_back({"record.track_removed",
                                  id + " was removed while it recorded" + kept, "/track",
                                  "project.recover {files, track} places it on another track "
                                  "(project.recoverable lists it)",
                                  id, file});
    info.track = r.track.str();
    info.file = r.file.string();
    const double rate = r.sampleRate > 0 ? r.sampleRate : s.project->sampleRate;
    info.seconds = static_cast<double>(r.frames) / rate;
    info.lostFrames = static_cast<std::int64_t>(r.overflowFrames);
    return info;
}

// midi_overdub (ADR-0016): the recording merges into the MIDI item under its
// first heard position, as a new take (the old one stays for undo and take
// switching). False when there is no such item (a new item is made then), or when its active
// take follows the project's context (ADR-0098, following is playback): a pass never changes
// what a following take sounds and never loses what was played, so the notes are committed as new
// items and `*kept` names the item that was left alone.
Result<bool> overdubMidi(model::EditTxn& t, const model::Session& s, const RecordedTake& r,
                         const std::vector<Run>& runs, double rate, std::vector<RecordedInfo>& out,
                         std::optional<Id>* kept) {
    if (runs.empty()) return false;
    const double atBeat = s.timeMap->beatAt(static_cast<double>(runs.front().t0) / rate);
    for (const auto& e : s.items) {
        const model::Item& it = *e.value;
        if (it.track != r.track || !it.activeTake) continue;
        const model::Take* old = s.takes.find(*it.activeTake);
        if (!old || !old->source || old->source->kind != model::Kind::Midi) continue;
        const model::ItemSpan span = model::itemSpan(s, it);
        const double itemEndBeat = s.timeMap->beatAt(span.endSec);
        if (atBeat < span.startBeat || atBeat >= itemEndBeat) continue;
        if (old->follow != model::ClipFollow::None) {
            *kept = e.id;
            return false;
        }
        const auto& previous = *s.midi.find(*old->source);
        midi::Sequence seq = previous.sequence;
        const double ppq = seq.ppq;
        auto tick = [&](std::int64_t sample) {
            const double beat = s.timeMap->beatAt(static_cast<double>(sample) / rate);
            return std::llround(((beat - span.startBeat) * old->playrate + old->startOffset) * ppq);
        };
        const auto from = static_cast<std::int64_t>(std::llround(span.startSec * rate));
        const auto to = static_cast<std::int64_t>(std::llround(span.endSec * rate));
        for (const Run& run : runs)  // every pass layers onto the same take
            appendRecorded(seq, r, run.index, from, to, run.t0 + (run.to - run.from), tick);
        seq.canonicalize();
        model::MidiSource src;
        src.sequence = std::move(seq);
        music_code::preserveMidi(s, *old, previous, src);
        const Id mi = t.create(std::move(src));
        model::Take take = *old;
        take.source = mi;
        take.name = (old->name.empty() ? std::string("MIDI") : old->name) + " overdub";
        auto copied = copyTake(s, t, *it.activeTake, std::move(take));
        if (!copied) return copied.error();
        const Id tk = *copied;
        t.modify<model::Item>(e.id, [&](model::Item& x) {
            x.takes.push_back(tk);
            x.activeTake = tk;
        });
        // Its routes, settled here and never refused (ADR-0096 M5): a
        // recording always commits, and the routes past the limit are named.
        const auto notCopied = settleCopiedRoutes(t, true);
        RecordedInfo info;
        info.warnings = recordingWarnings(r);
        for (const model::RouteNotCopied& d : notCopied) {
            if (!info.warnings) info.warnings.emplace();
            info.warnings->push_back({"modulation.not_copied", d.message,
                                      "/modulations/" + d.original.str(), "", r.track.str(), "",
                                      d.reason});
        }
        info.track = r.track.str();
        info.item = e.id.str();
        info.take = tk.str();
        info.takes = {tk.str()};
        info.seconds = static_cast<double>(r.frames) / rate;
        info.lostFrames = static_cast<std::int64_t>(r.overflowFrames);
        out.push_back(std::move(info));
        return true;
    }
    return false;
}

// MIDI (ADR-0016): a source per take in the project's PPQ from the item start.

void warn(RecordedInfo& info, RecordingWarning warning) {
    if (!info.warnings) info.warnings.emplace();
    info.warnings->push_back(std::move(warning));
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

// Makes the take of a pass (into ItemPlan::takes) for `piece`, or for a new item (null).
using MakeTake = std::function<model::Take(std::size_t pass, const model::Item* piece)>;

// The passes as new takes of every piece of `st`: each reads the recording by the same timeline
// mapping, so before the pass starts and after it ends a take is silent, and the pieces of a run
// still continue one another. What the passes cover is then heard through those takes, and
// everything outside keeps what it played (hearPasses).
Result<RecordedInfo> stackPasses(model::EditTxn& t, const model::Session& s, const RecordedTake& r,
                                 const std::vector<Run>& runs, const ItemPlan& ip, double rate,
                                 const StackTarget& st, const StackEnv& env, const MakeTake& make) {
    RecordedInfo info = infoOf(r, ip, rate);
    info.stacked = true;
    const std::size_t base = s.items.find(st.target)->takes.size();
    bool followed = false;
    std::vector<std::vector<Id>> made(st.pieces.size());
    for (std::size_t m = 0; m < st.pieces.size(); ++m) {
        const model::Item& it = *s.items.find(st.pieces[m]);
        for (std::size_t k = 0; k < ip.takes.size(); ++k) made[m].push_back(t.create(make(k, &it)));
        const auto [from, to] = itemSamples(s, it, rate);
        if (r.isMidi && from < ip.end && to > ip.start && it.activeTake)
            if (const model::Take* was = s.takes.find(*it.activeTake))
                followed = followed || was->follow != model::ClipFollow::None;
        t.modify<model::Item>(st.pieces[m], [&](model::Item& x) {
            x.takes.insert(x.takes.end(), made[m].begin(), made[m].end());
        });
    }
    std::vector<RecordingWarning> compWarnings;
    auto newest = hearPasses(env, t, s, st, ip, runs, rate, made, base, r.isMidi, compWarnings);
    if (!newest) return std::move(newest).error();
    for (auto& w : compWarnings) {
        w.track = r.track.str();
        w.file = r.file.string();
        warn(info, std::move(w));
    }
    for (std::size_t m = 0; m < st.pieces.size(); ++m)
        if (st.pieces[m] == st.target) {
            info.item = st.target.str();
            for (Id tk : made[m]) info.takes.push_back(tk.str());
            info.take = made[m][*newest].str();
        }
    if (followed)
        warn(info,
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
        const Id take = t.create(make(k, nullptr));
        item.takes.push_back(take);
        info.takes.push_back(take.str());
        if (ip.takes[k].whole) active = take;  // the newest whole pass...
    }
    item.activeTake = active.value_or(item.takes.back());  // ...or the last one
    info.take = item.activeTake->str();
    info.item = t.create(std::move(item)).str();
    return info;
}

// The runs on the timeline (ADR-0015): one per loop pass, or one.
std::vector<Run> runsOf(const RecordedTake& r) {
    std::vector<RecordedSegment> segs = r.segments;
    if (segs.empty()) segs.push_back({0, r.startSample});
    std::vector<Run> runs;
    for (std::size_t k = 0; k < segs.size(); ++k) {
        const std::int64_t to =
            std::min(r.frames, k + 1 < segs.size() ? segs[k + 1].fileFrame : r.frames);
        if (to > segs[k].fileFrame) runs.push_back({segs[k].fileFrame, to, segs[k].timeline, k});
    }
    return runs;
}

// The items: the loop range for passes (one take per pass), else one per run; within the punch
// range and never before the timeline's start (material outside stays in the file, skipped by the
// take).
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
    const auto takeOf = [&](const ItemPlan& ip, std::size_t k, bool whole) {
        return TakePlan{runs[k].from + (ip.start - runs[k].t0), whole, k};
    };
    std::vector<ItemPlan> items;
    if (runs.size() > 1 && r.loop.end > r.loop.start) {
        ItemPlan ip{r.loop.start, r.loop.end, {}};
        if (!clip(ip)) return items;
        for (std::size_t k = 0; k < runs.size(); ++k) {
            const std::int64_t from = runs[k].t0, to = from + (runs[k].to - runs[k].from);
            if (to > ip.start && from < ip.end)
                ip.takes.push_back(takeOf(ip, k, from <= ip.start && to >= ip.end));
        }
        if (!ip.takes.empty()) items.push_back(std::move(ip));
        return items;
    }
    for (std::size_t k = 0; k < runs.size(); ++k) {
        ItemPlan ip{runs[k].t0, runs[k].t0 + (runs[k].to - runs[k].from), {}};
        if (!clip(ip)) continue;
        ip.takes.push_back(takeOf(ip, k, true));
        items.push_back(std::move(ip));
    }
    return items;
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
    const Id source = t.create(std::move(md));
    if (hash.empty()) out.unhashed.emplace_back(source, r);
    return source;
}

std::string passName(std::string name, const ItemPlan& ip, std::size_t pass) {
    return ip.takes.size() > 1 ? name + " pass " + std::to_string(pass + 1) : std::move(name);
}

MakeTake audioTakes(const model::Session& s, const RecordedTake& r, const std::vector<Run>& runs,
                    const ItemPlan& ip, double rate, Id source) {
    return [&, rate, source](std::size_t k, const model::Item* piece) {
        const Run& run = runs[ip.takes[k].run];
        const std::int64_t start = piece ? itemSamples(s, *piece, rate).first : ip.start;
        model::Take take;
        take.source = source;
        take.startOffset =
            static_cast<double>(run.from + (start - run.t0)) / rate;  // < 0: silence first
        take.name = passName(r.file.stem().string(), ip, k);
        return take;
    };
}

// Each take has a source of its own with what was played. Those for the pieces of a comp run start
// at the run's start and differ in their offsets, as item.split leaves them.
MakeTake midiTakes(model::EditTxn& t, const model::Session& s, const RecordedTake& r,
                   const std::vector<Run>& runs, const ItemPlan& ip, double rate,
                   const StackTarget* stacked) {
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
    for (const TakePlan& plan : ip.takes) {
        const Run& run = runs[plan.run];
        midi::Sequence seq;
        seq.ppq = s.project->ppq;
        seq.length = tick(end);
        appendRecorded(seq, r, run.index, ip.start, ip.end, run.t0 + (run.to - run.from), tick);
        seq.canonicalize();
        played.push_back(std::move(seq));
    }
    const std::string& track = s.tracks.find(r.track)->name;
    return [&, played = std::move(played), origin,
            name = (track.empty() ? r.track.str() : track) + " MIDI"](std::size_t k,
                                                                      const model::Item* piece) {
        model::MidiSource source;
        source.sequence = played[k];
        model::Take take;
        take.source = t.create(std::move(source));
        if (piece) take.startOffset = model::itemSpan(s, *piece).startBeat - origin;
        take.name = passName(name, ip, k);
        return take;
    };
}
}  // namespace

Result<PlacedTakes> placeTakes(model::EditTxn& t, const model::Session& s,
                               const std::vector<RecordedTake>& takes, const Placement& how) {
    PlacedTakes out;
    StackEnv env{how.comp, {}};
    for (const auto& r : takes)
        if (const model::Track* tr = s.tracks.find(r.track); tr && !tr->freeze)
            env.recorded.push_back(r.track);
    for (const RecordedTake& r : takes) {
        const double rate = r.sampleRate > 0 ? r.sampleRate : s.project->sampleRate;
        if (r.frames <= 0) continue;
        // A track removed since has nowhere to put it, and a frozen one takes no new items
        // (validateFrozenEdit refuses the whole commit): leave its recording out with a warning,
        // keep the file, and place every other track's.
        const model::Track* track = s.tracks.find(r.track);
        if (!track || track->freeze) {
            out.infos.push_back(notPlaced(s, r));
            continue;
        }
        const std::vector<Run> runs = runsOf(r);
        const std::vector<ItemPlan> items = itemsOf(r, runs, how.punch, rate);
        if (items.empty() || (r.isMidi && r.midi.empty())) continue;
        // midi_overdub keeps its own rule: it merges into the item under it. The other modes make
        // a take of that item when asked to (ADR-0103).
        const bool overdub = r.isMidi && track->record.mode == model::RecordMode::MidiOverdub;
        std::optional<Id> kept;  // a following item the overdub left alone
        if (overdub) {
            auto merged = overdubMidi(t, s, r, runs, rate, out.infos, &kept);
            if (!merged) return std::move(merged).error();
            if (*merged) continue;
        }
        const Id source = r.isMidi ? Id{} : sourceOf(t, s, r, rate, how, out);
        for (const ItemPlan& ip : items) {
            StackTarget target;
            if (how.stack && !overdub) target = stackTarget(s, r, ip, rate, r.isMidi);
            const bool stacked = !target.pieces.empty();
            const MakeTake make =
                r.isMidi ? midiTakes(t, s, r, runs, ip, rate, stacked ? &target : nullptr)
                         : audioTakes(s, r, runs, ip, rate, source);
            if (stacked) {
                auto info = stackPasses(t, s, r, runs, ip, rate, target, env, make);
                if (!info) return std::move(info).error();
                out.infos.push_back(std::move(*info));
                continue;
            }
            RecordedInfo info = addItem(t, s, r, ip, rate, make);
            if (target.skipped) warn(info, std::move(*target.skipped));
            if (kept)
                warn(info,
                     {"record.follow_kept",
                      "the item " + kept->str() +
                          " follows the project's context, so the played notes are a new item "
                          "beside it, not merged into it: it sounds as before",
                      "/item",
                      "take.bake it first to overdub into what it sounds as, or keep both layered",
                      r.track.str(), r.file.string()});
            out.infos.push_back(std::move(info));
        }
    }
    return out;
}

Status passBounds(const model::Session& s, const RecordedTake& r) {
    if (r.frames <= 0) return okStatus();
    detail::RecordingInfo side{
        r.track,    r.startSample, r.sampleRate == 0 ? s.project->sampleRate : r.sampleRate,
        r.segments, r.loop.start,  r.loop.end};
    side.punch = r.punch;
    return recordingBounds(s, side, static_cast<std::uint64_t>(r.frames));
}
}  // namespace supple::engine

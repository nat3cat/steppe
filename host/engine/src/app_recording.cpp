// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Committing recorded takes: placing, stacking (ADR-0103) and overdubbing.
#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <functional>
#include <iterator>
#include <mutex>
#include <set>
#include <string_view>
#include <tuple>
#include "app_internal.h"
#include "music_midi.h"
#include "rack_runtime.h"
#include "recording_files.h"
#include "supple/audio/wav_stream.h"
#include "supple/base/sha256.h"
#include "supple/engine/app.h"
#include "supple/model/comp.h"
#include "supple/model/freeze.h"
#include "supple/model/groups.h"
#include "supple/model/numeric.h"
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

}  // namespace

Status recordingBounds(const model::Session& s, const detail::RecordingInfo& side,
                       std::uint64_t frames, double fileRate) {
    auto invalid = [](std::string path) {
        return Error("record.sidecar", "recording positions exceed the finite timeline range",
                     std::move(path), "restore valid recording positions or skip this file");
    };
    if (side.punch) {
        const auto& punch = *side.punch;
        if (punch.start < 0 || punch.end < 0 || punch.start > detail::kRecordingClockLimit ||
            punch.end > detail::kRecordingClockLimit || (punch.enabled && punch.end <= punch.start))
            return invalid("/punch");
    }
    if (!std::isfinite(side.sampleRate) || side.sampleRate < 8000 || side.sampleRate > 384000 ||
        (fileRate > 0 && side.sampleRate != fileRate) || frames > INT64_MAX)
        return invalid("/sample_rate");
    auto run = [&](std::int64_t start, std::uint64_t count, const std::string& path) -> Status {
        const long double end = static_cast<long double>(start) + static_cast<long double>(count);
        if (std::abs(end) > model::kSampleLimit ||
            !model::checkedSamples(
                static_cast<long double>(start) / static_cast<long double>(side.sampleRate),
                side.sampleRate, path))
            return invalid(path);
        // A negative start is valid latency preroll; only its positive end enters the session.
        if (end > 0 && !model::checkedSeconds(
                           s, static_cast<double>(end / static_cast<long double>(side.sampleRate)),
                           path, side.sampleRate))
            return invalid(path);
        return {};
    };
    if (side.segments.empty()) return run(side.startSample, frames, "/start_sample");
    if (!model::checkedSeconds(s, static_cast<double>(side.loopStart) / side.sampleRate, "/loop/0",
                               side.sampleRate) ||
        !model::checkedSeconds(s, static_cast<double>(side.loopEnd) / side.sampleRate, "/loop/1",
                               side.sampleRate))
        return invalid("/loop");
    for (std::size_t i = 0; i < side.segments.size(); ++i) {
        const auto& seg = side.segments[i];
        const auto from = static_cast<std::uint64_t>(seg.fileFrame);
        const auto to =
            i + 1 < side.segments.size()
                ? std::min(frames, static_cast<std::uint64_t>(side.segments[i + 1].fileFrame))
                : frames;
        if (from < to) SUPPLE_TRY(run(seg.timeline, to - from, "/segments/" + std::to_string(i)));
    }
    return {};
}

namespace {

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
using CompFn = std::function<Result<json::Value>(json::Value, std::vector<RecordingWarning>&)>;
struct StackEnv {
    CompFn comp;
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

// The pass as new takes of every piece of `st` (audio): each reads the recording by the same
// timeline mapping, so before the pass starts and after it ends a take is silent, and the pieces of
// a run still continue one another. What the pass covers is then heard through those takes and
// everything outside it keeps what it played (hearPasses).
Result<RecordedInfo> stackAudio(model::EditTxn& t, const model::Session& s, const RecordedTake& r,
                                const std::vector<Run>& runs, const ItemPlan& ip, double rate,
                                Id source, const StackTarget& st, const StackEnv& env) {
    RecordedInfo info;
    info.warnings = recordingWarnings(r);
    const std::size_t base = s.items.find(st.target)->takes.size();
    std::vector<std::vector<Id>> made(st.pieces.size());
    for (std::size_t m = 0; m < st.pieces.size(); ++m) {
        const Id piece = st.pieces[m];
        const model::Item& it = *s.items.find(piece);
        const auto [from, to] = itemSamples(s, it, rate);
        (void)to;
        for (std::size_t k = 0; k < ip.takes.size(); ++k) {
            const Run& run = runs[ip.takes[k].run];
            model::Take take;
            take.source = source;
            take.startOffset = static_cast<double>(run.from + (from - run.t0)) / rate;
            take.name = r.file.stem().string();
            if (ip.takes.size() > 1) take.name += " pass " + std::to_string(k + 1);
            made[m].push_back(t.create(std::move(take)));
        }
        t.modify<model::Item>(piece, [&](model::Item& x) {
            for (Id tk : made[m]) x.takes.push_back(tk);
        });
    }
    std::vector<RecordingWarning> compWarnings;
    auto newest = hearPasses(env, t, s, st, ip, runs, rate, made, base, false, compWarnings);
    if (!newest) return std::move(newest).error();
    if (!compWarnings.empty()) {
        if (!info.warnings) info.warnings.emplace();
        for (auto& w : compWarnings) {
            w.track = r.track.str();
            w.file = r.file.string();
            info.warnings->push_back(std::move(w));
        }
    }
    for (std::size_t m = 0; m < st.pieces.size(); ++m)
        if (st.pieces[m] == st.target) {
            info.item = st.target.str();
            for (Id tk : made[m]) info.takes.push_back(tk.str());
            info.take = made[m][*newest].str();
        }
    warnBeyond(s, r, ip, rate, st, info);
    warnGroup(s, r, ip, env, info);
    info.track = r.track.str();
    info.file = r.file.string();
    info.stacked = true;
    info.seconds = static_cast<double>(ip.end - ip.start) / rate;
    info.lostFrames = static_cast<std::int64_t>(r.overflowFrames);
    return info;
}

// The same for a MIDI pass: a source with the played notes (from the start of the run, one copy for
// each piece with its own start offset, as item.split leaves them), a take of each piece.
Result<RecordedInfo> stackMidi(model::EditTxn& t, const model::Session& s, const RecordedTake& r,
                               const std::vector<Run>& runs, const ItemPlan& ip, double rate,
                               const StackTarget& st, const StackEnv& env) {
    RecordedInfo info;
    info.warnings = recordingWarnings(r);
    const model::Track* tr = s.tracks.find(r.track);
    const int ppq = s.project->ppq;
    const double runStart = model::itemSpan(s, *s.items.find(st.pieces.front())).startBeat;
    const std::int64_t runEnd = itemSamples(s, *s.items.find(st.pieces.back()), rate).second;
    auto tick = [&](std::int64_t sample) {
        return static_cast<std::int64_t>(
            std::llround((s.timeMap->beatAt(static_cast<double>(sample) / rate) - runStart) * ppq));
    };
    std::vector<midi::Sequence> played;
    for (const TakePlan& plan : ip.takes) {
        const Run& run = runs[plan.run];
        midi::Sequence seq;
        seq.ppq = ppq;
        seq.length = std::max(tick(runEnd), tick(ip.end));  // what lies past the item is kept
        appendRecorded(seq, r, run.index, ip.start, ip.end, run.t0 + (run.to - run.from), tick);
        seq.canonicalize();
        played.push_back(std::move(seq));
    }
    bool followed = false;
    const std::size_t base = s.items.find(st.target)->takes.size();
    std::vector<std::vector<Id>> made(st.pieces.size());
    for (std::size_t m = 0; m < st.pieces.size(); ++m) {
        const Id piece = st.pieces[m];
        const model::Item& it = *s.items.find(piece);
        const auto [from, to] = itemSamples(s, it, rate);
        const double shift = model::itemSpan(s, it).startBeat - runStart;
        for (std::size_t k = 0; k < played.size(); ++k) {
            model::MidiSource src;
            src.sequence = played[k];
            model::Take take;
            take.source = t.create(std::move(src));
            take.startOffset = shift;
            take.name = (tr && !tr->name.empty() ? tr->name : r.track.str()) + " MIDI";
            if (played.size() > 1) take.name += " pass " + std::to_string(k + 1);
            made[m].push_back(t.create(std::move(take)));
        }
        const bool touched = from < ip.end && to > ip.start;
        if (touched && it.activeTake)
            if (const model::Take* was = s.takes.find(*it.activeTake))
                followed = followed || was->follow != model::ClipFollow::None;
        t.modify<model::Item>(piece, [&](model::Item& x) {
            for (Id tk : made[m]) x.takes.push_back(tk);
        });
    }
    std::vector<RecordingWarning> compWarnings;
    auto newest = hearPasses(env, t, s, st, ip, runs, rate, made, base, true, compWarnings);
    if (!newest) return std::move(newest).error();
    if (!compWarnings.empty()) {
        if (!info.warnings) info.warnings.emplace();
        for (auto& w : compWarnings) {
            w.track = r.track.str();
            w.file = r.file.string();
            info.warnings->push_back(std::move(w));
        }
    }
    for (std::size_t m = 0; m < st.pieces.size(); ++m)
        if (st.pieces[m] == st.target) {
            info.item = st.target.str();
            for (Id tk : made[m]) info.takes.push_back(tk.str());
            info.take = made[m][*newest].str();
        }
    if (followed) {
        if (!info.warnings) info.warnings.emplace();
        info.warnings->push_back(
            {"record.follow_kept",
             "the item " + st.target.str() +
                 " followed the project's context: the pass is its new take, heard where it was "
                 "recorded, and the following take stays as another take, untouched",
             "/item", "take.activate the following take to hear it again", r.track.str(),
             r.file.string()});
    }
    warnBeyond(s, r, ip, rate, st, info);
    warnGroup(s, r, ip, env, info);
    info.track = r.track.str();
    info.stacked = true;
    info.seconds = static_cast<double>(ip.end - ip.start) / rate;
    info.lostFrames = static_cast<std::int64_t>(r.overflowFrames);
    return info;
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

Status commitMidiTake(model::EditTxn& t, const model::Session& s, const RecordedTake& r,
                      const std::vector<Run>& runs, const std::vector<ItemPlan>& items, double rate,
                      std::vector<RecordedInfo>& out, bool stack, const StackEnv& env) {
    const model::Track* tr = s.tracks.find(r.track);
    std::optional<Id> kept;  // a following item the overdub left alone
    if (tr && tr->record.mode == model::RecordMode::MidiOverdub) {
        auto overdub = overdubMidi(t, s, r, runs, rate, out, &kept);
        if (!overdub) return overdub.error();
        if (*overdub) return {};
    }
    const int ppq = s.project->ppq;
    // midi_overdub keeps its own rule (above); the other modes make a take of the item under the
    // pass when asked to (ADR-0103).
    const bool stacking = stack && !(tr && tr->record.mode == model::RecordMode::MidiOverdub);
    for (const ItemPlan& ip : items) {
        std::optional<RecordingWarning> skipped;
        if (stacking) {
            StackTarget target = stackTarget(s, r, ip, rate, true);
            if (!target.pieces.empty()) {
                auto stacked = stackMidi(t, s, r, runs, ip, rate, target, env);
                if (!stacked) return std::move(stacked).error();
                out.push_back(std::move(*stacked));
                continue;
            }
            skipped = std::move(target.skipped);
        }
        model::Item item;
        item.track = r.track;
        const double start = static_cast<double>(ip.start) / rate;
        const double end = static_cast<double>(ip.end) / rate;
        model::placeItemSeconds(s, item, start, end);  // in the track's timebase
        const double startBeat = s.timeMap->beatAt(start);
        auto tick = [&](std::int64_t sample) {
            return static_cast<std::int64_t>(std::llround(
                (s.timeMap->beatAt(static_cast<double>(sample) / rate) - startBeat) * ppq));
        };
        RecordedInfo info;
        info.warnings = recordingWarnings(r);
        if (skipped) {
            if (!info.warnings) info.warnings.emplace();
            info.warnings->push_back(std::move(*skipped));
        }
        if (kept) {
            if (!info.warnings) info.warnings.emplace();
            info.warnings->push_back(
                {"record.follow_kept",
                 "the item " + kept->str() +
                     " follows the project's context, so the played notes are a new item "
                     "beside it, not merged into it: it sounds as before",
                 "/item",
                 "take.bake it first to overdub into what it sounds as, or keep both layered",
                 r.track.str(), r.file.string()});
        }
        std::optional<Id> active;
        for (std::size_t k = 0; k < ip.takes.size(); ++k) {
            const Run& run = runs[ip.takes[k].run];
            midi::Sequence seq;
            seq.ppq = ppq;
            seq.length = tick(ip.end);
            appendRecorded(seq, r, run.index, ip.start, ip.end, run.t0 + (run.to - run.from), tick);
            seq.canonicalize();
            model::MidiSource src;
            src.sequence = std::move(seq);
            const Id mi = t.create(std::move(src));
            model::Take take;
            take.source = mi;
            take.name = (tr && !tr->name.empty() ? tr->name : r.track.str()) + " MIDI";
            if (ip.takes.size() > 1) take.name += " pass " + std::to_string(k + 1);
            const Id tk = t.create(std::move(take));
            item.takes.push_back(tk);
            info.takes.push_back(tk.str());
            if (ip.takes[k].whole) active = tk;  // the newest whole pass...
        }
        if (!active) active = item.takes.back();  // ...or the last one
        item.activeTake = active;
        const Id it = t.create(std::move(item));
        info.track = r.track.str();
        info.item = it.str();
        info.take = active->str();
        info.seconds = end - start;
        info.lostFrames = static_cast<std::int64_t>(r.overflowFrames);  // events, for MIDI
        out.push_back(std::move(info));
    }
    return {};
}

}  // namespace

Result<std::vector<RecordedInfo>> EngineApp::commitTakes(const std::vector<RecordedTake>& takes,
                                                         std::string_view label, bool mayStack) {
    // A refusal leaves the project as it was and the recordings where they are, with their
    // journals: say so.
    const bool recorded = std::any_of(takes.begin(), takes.end(), [](const RecordedTake& r) {
        return r.frames > 0 || !r.midi.empty();
    });
    // A pass whose own placement is out of bounds is unusable as it is, to project.recover too:
    // its files are kept, nothing more is promised.
    {
        const model::Session initial = view();
        for (const auto& r : takes) {
            if (r.frames <= 0) continue;
            const double rate = r.sampleRate == 0 ? initial.project->sampleRate : r.sampleRate;
            detail::RecordingInfo side{r.track,    r.startSample, rate,
                                       r.segments, r.loop.start,  r.loop.end};
            side.punch = r.punch;
            if (auto bounds = recordingBounds(initial, side, static_cast<std::uint64_t>(r.frames));
                !bounds) {
                Error e = std::move(bounds).error();
                e.message += " (the recordings are kept where they were made)";
                return e;
            }
        }
    }
    auto done = commitTakesNow(takes, label, mayStack);
    // project.recover (mayStack false) is what the suffix points at: not on its own refusal.
    if (!done && recorded && mayStack) {
        Error e = std::move(done).error();
        e.message += " (the recording is kept: project.recover places it)";
        return e;
    }
    return done;
}

Result<std::vector<RecordedInfo>> EngineApp::commitTakesNow(const std::vector<RecordedTake>& takes,
                                                            std::string_view label, bool mayStack) {
    // Decided once, here, and stored in record.commit's arguments, so that a replay (another
    // branch, redo, a merge) builds the same project whatever the setting is then (ADR-0103).
    const bool stack = mayStack && stackRecordedTakes_;
    std::vector<std::pair<Id, RecordedTake>> pendingHashes;
    const model::Session initial = view();  // commitTakes checked the passes' bounds
    auto txnId = beginTransaction({cmd::Origin::Type::Internal, "engine", ""}, label);
    if (!txnId) return std::move(txnId).error();
    // Every error return below leaves the project as it was: an open transaction would answer
    // history.nested to every later edit. (commitTransaction closes it itself, whatever it
    // returns.)
    struct Rollback {
        EngineApp& app;
        std::uint64_t id;
        bool armed = true;
        ~Rollback() {
            if (armed) (void)app.rollbackTransaction(id);
        }
    } rollback{*this, *txnId};
    std::vector<RecordedInfo> out;
    // One undo step, with contiguous groups retaining each recording's punch.
    // record.commit already has a top-level punch: no argument/schema change.
    const fs::path media =
        projectDir().empty() ? fs::path() : projectDir() / head().project->mediaDir;
    auto punchFor = [&](const RecordedTake& take) {
        if (!take.punch) return transport_.punch();
        const auto& p = *take.punch;
        const double rate = take.sampleRate > 0 ? take.sampleRate : initial.project->sampleRate;
        return TransportRange{p.enabled, static_cast<double>(p.start) / rate,
                              static_cast<double>(p.end) / rate};
    };
    for (std::size_t first = 0; first < takes.size();) {
        const auto punch = punchFor(takes[first]);
        auto last = first + 1;
        while (last < takes.size()) {
            const auto other = punchFor(takes[last]);
            if (other.enabled != punch.enabled || other.start != punch.start ||
                other.end != punch.end)
                break;
            ++last;
        }
        const std::vector<RecordedTake> group(takes.begin() + static_cast<std::ptrdiff_t>(first),
                                              takes.begin() + static_cast<std::ptrdiff_t>(last));
        auto placed = placeTakes(group, punch, &pendingHashes, stack);
        if (!placed) return std::move(placed).error();
        out.insert(out.end(), std::make_move_iterator(placed->begin()),
                   std::make_move_iterator(placed->end()));
        history_.record("record.commit", detail::recordCommitArgs(group, punch, media, stack));
        first = last;
    }
    if (takes.empty())
        history_.record("record.commit",
                        detail::recordCommitArgs(takes, transport_.punch(), media, stack));
    rollback.armed = false;
    SUPPLE_TRY(commitTransaction(*txnId));
    // A pass's own warnings went out as record.warning events as it was placed. The commit's
    // (where a take went: take stacking's, the take.comp's it made) follow now that the takes are
    // in the project, so a client sees every one whatever stopped the recording: a command from
    // any client, or the engine halting (ADR-0103).
    {
        std::set<std::tuple<std::string, std::string, std::string>> sent;
        for (const RecordedTake& r : takes)
            for (const Error& e : r.warnings) sent.insert({r.track.str(), e.code, e.message});
        for (const RecordedInfo& info : out) {
            if (!info.warnings) continue;
            for (const RecordingWarning& w : *info.warnings) {
                const std::string track = w.track.empty() ? info.track : w.track;
                if (!sent.insert({track, w.code, w.message}).second) continue;
                auto ev = json::Value::object({{"code", w.code},
                                               {"message", w.message},
                                               {"path", w.path},
                                               {"hint", w.hint},
                                               {"track", track},
                                               {"file", w.file.empty() ? info.file : w.file}});
                if (w.reason)  // the code's cause, as a command's has
                    ev["reason"] = std::string(model::reasonWord(*w.reason));
                emit("record.warning", std::move(ev));
            }
        }
    }
    // The takes are in the project now; owned journals go once a saved
    // file or autosave holds them (ADR-0080/0082). One that was not placed
    // keeps its journal: that is what project.recover reads.
    std::set<std::string> unplaced;
    for (const RecordedInfo& info : out)
        if (info.item.empty()) unplaced.insert(info.file);
    for (const RecordedTake& r : takes)
        if (unplaced.contains(r.file.string()))
            continue;
        else if (r.isMidi && !r.file.empty())
            recordingJournalsPending_.push_back(r.file);
        else if (!r.isMidi && !r.journal.empty())
            recordingJournalsPending_.push_back(r.journal);
    for (auto& [source, pendingTake] : pendingHashes) {
        // The worker opens the file and reads it; a first save closes the stream while it
        // moves the file, and the worker goes on from the new place (detail::HashRead).
        auto reader = std::make_shared<detail::HashRead>(pendingTake.file);
        std::erase_if(hashReads_, [](const auto& weak) { return weak.expired(); });
        hashReads_.push_back(reader);
        const model::MediaSource expected = *head().media.find(source);
        pendingTake.sampleRate = expected.sampleRate;
        const auto generation = projectGeneration();
        const auto branch = versions().branch();
        auto* dispatcher = commands_;
        const std::size_t chunk = options_.hashChunkBytes ? options_.hashChunkBytes : 65536;
        startJob([this, dispatcher, source, expected, take = std::move(pendingTake), reader,
                  generation, branch, chunk,
                  chunkHook = options_.hashChunkHook](supple::StopToken stop) mutable {
            Result<std::string> result =
                Error("file.open", "cannot open recording for hashing", take.file.string(),
                      "restore a readable file and reimport it to retry hashing");
            Sha256 digest;
            std::vector<std::uint8_t> buffer(chunk);
            std::uint64_t seen = 0, chunks = 0;
            for (;;) {
                if (chunks++ > 0 && chunkHook) chunkHook();
                std::unique_lock lock(reader->mutex);
                reader->wake.wait(lock, [&] { return !reader->held; });
                if (stop.stop_requested()) {
                    reader->in.close();
                    return;
                }
                if (seen != reader->generation) {  // first time, or the file moved
                    seen = reader->generation;
                    digest = Sha256();
                    reader->in.close();
                    reader->in.clear();
                    reader->in.open(reader->path, std::ios::binary);
                    if (!reader->in) break;  // result stays the open error
                }
                reader->in.read(reinterpret_cast<char*>(buffer.data()), buffer.size());
                digest.update(
                    std::span(buffer.data(), static_cast<std::size_t>(reader->in.gcount())));
                if (reader->in.eof()) {
                    result = "sha256:" + sha256Hex(digest.finish());
                    reader->in.close();
                    break;
                }
                if (!reader->in) {
                    result =
                        Error("file.read", "cannot read recording for hashing", take.file.string(),
                              "restore a readable file and reimport it to retry hashing");
                    reader->in.close();
                    break;
                }
            }
            if (stop.stop_requested()) return;
            dispatcher->post("record.hash",
                             [this, source, expected, take = std::move(take),
                              result = std::move(result), generation, branch]() mutable -> Status {
                                 if (projectGeneration() != generation) return {};
                                 if (!result) return std::move(result).error();
                                 finalizeRecordingHash(source, expected, std::move(take),
                                                       std::move(*result), branch, generation);
                                 return {};
                             });
        });
    }
    return out;
}

Result<std::vector<RecordedInfo>> EngineApp::placeTakes(
    const std::vector<RecordedTake>& takes, const TransportRange& punch,
    std::vector<std::pair<Id, RecordedTake>>* pendingHashes, bool stack) {
    std::vector<RecordedInfo> out;
    const bool live = pendingHashes != nullptr;  // else record.commit replays them
    const model::Session s = view();
    // take.comp makes a pass that covers part of an item heard where it was recorded; the commit's
    // own transaction is the one it writes into (ADR-0103).
    StackEnv env;
    for (const auto& r : takes)
        if (const model::Track* tr = s.tracks.find(r.track); tr && !tr->freeze)
            env.recorded.push_back(r.track);
    if (stack && commands_ && commands_->registry().find("take.comp"))
        env.comp = [this](json::Value args,
                          std::vector<RecordingWarning>& warnings) -> Result<json::Value> {
            cmd::Context ctx = makeContext({cmd::Origin::Type::Internal, "record", ""});
            ctx.provide<const cmd::Registry>(commands_->registry());
            auto done = commands_->registry().find("take.comp")->invoke(args, ctx);
            for (const auto& w : ctx.warnings())
                warnings.push_back({w.code, w.message, w.path, {}, {}, {}});
            return done;
        };
    if (!live)  // commitTakes checked them before its transaction
        for (const auto& r : takes) {
            if (r.frames <= 0) continue;
            const double rate = r.sampleRate == 0 ? s.project->sampleRate : r.sampleRate;
            detail::RecordingInfo side{r.track,    r.startSample, rate,
                                       r.segments, r.loop.start,  r.loop.end};
            SUPPLE_TRY(recordingBounds(s, side, static_cast<std::uint64_t>(r.frames)));
        }
    // Relative to the media folder when there is one (a saved project's or the
    // scratch folder), so a first save can move the files and keep the paths.
    const fs::path media = projectDir().empty() ? fs::path() : projectDir() / s.project->mediaDir;
    // The project's media source for a recorded file. Known hashes may reuse a source; freshly
    // closed files commit now with an empty hash and complete their metadata in the background.
    auto sourceOf = [&](const RecordedTake& r, double rate) {
        model::EditTxn& t = txn();
        // Replayed before its hash was known here: the branch's own source
        // for the file may have it by now.
        std::string hash = r.hash;
        std::error_code relError;
        const fs::path relative =
            media.empty() ? fs::path() : fs::relative(r.file, media, relError);
        const std::string mediaPath = !relError && !relative.empty() && *relative.begin() != ".."
                                          ? relative.generic_string()
                                          : r.file.string();
        if (!live && hash.empty())
            versions().forEachVersion([&](const model::Version& v) {
                for (const auto& e : v.session->media)
                    if (hash.empty() && e.value->path == mediaPath) hash = e.value->hash;
            });
        Id source;
        if (const auto known = model::mediaSourceWithHash(s, hash)) {
            source = *known;
        } else {
            model::MediaSource md;
            md.path = mediaPath;
            md.hash = hash;
            md.format = "wav";
            md.sampleRate = rate;  // the device's (resampled to the plan's rate on playback)
            md.channels = 0;
            if (auto head = audio::inspectWavStream(r.file))
                md.channels = static_cast<int>(head->channels);
            md.frames = r.frames;
            source = t.create(std::move(md));
            if (hash.empty() && commands_ && live) pendingHashes->emplace_back(source, r);
        }
        return source;
    };
    for (const RecordedTake& r : takes) {
        if (live)
            for (const Error& e : r.warnings) {
                auto ev = json::Value::object({{"code", e.code},
                                               {"message", e.message},
                                               {"path", e.path},
                                               {"hint", e.hint},
                                               {"track", r.track.str()},
                                               {"file", r.file.string()}});
                emit("record.warning", std::move(ev));
            }
        if (live && !r.error.empty())
            transport_.reportFailure(
                {r.track, r.file, r.failure.value_or(Error("record.write", r.error))});
        const double rate = r.sampleRate > 0 ? r.sampleRate : s.project->sampleRate;
        if (r.frames <= 0) continue;
        // A track removed since has nowhere to put it, and a frozen one takes no new items
        // (validateFrozenEdit refuses the whole commit): leave its recording out with a warning,
        // keep the file, and place every other track's.
        if (const auto* track = s.tracks.find(r.track); !track || track->freeze) {
            out.push_back(notPlaced(s, r));
            continue;
        }
        // The runs on the timeline (ADR-0015): one per loop pass, or one.
        std::vector<RecordedSegment> segs = r.segments;
        if (segs.empty()) segs.push_back({0, r.startSample});
        std::vector<Run> runs;
        for (std::size_t k = 0; k < segs.size(); ++k) {
            const std::int64_t to =
                std::min(r.frames, k + 1 < segs.size() ? segs[k + 1].fileFrame : r.frames);
            if (to > segs[k].fileFrame)
                runs.push_back({segs[k].fileFrame, to, segs[k].timeline, k});
        }
        const bool passes = runs.size() > 1 && r.loop.end > r.loop.start;
        // Items: the loop range for passes (one take per pass), else one per
        // run; within the punch range and never before the timeline's start
        // (material outside stays in the file, skipped by the take).
        const auto punchFrom = static_cast<std::int64_t>(std::llround(punch.start * rate));
        const auto punchTo = static_cast<std::int64_t>(std::llround(punch.end * rate));
        auto clip = [&](std::int64_t& from, std::int64_t& to) {
            if (punch.enabled) {
                from = std::max(from, punchFrom);
                to = std::min(to, punchTo);
            }
            from = std::max<std::int64_t>(from, 0);
            return to > from;
        };
        std::vector<ItemPlan> items;
        if (passes) {
            ItemPlan ip{r.loop.start, r.loop.end, {}};
            if (clip(ip.start, ip.end)) {
                for (std::size_t k = 0; k < runs.size(); ++k) {
                    const Run& run = runs[k];
                    const std::int64_t t1 = run.t0 + (run.to - run.from);
                    if (t1 <= ip.start || run.t0 >= ip.end) continue;
                    ip.takes.push_back(
                        {run.from + (ip.start - run.t0), run.t0 <= ip.start && t1 >= ip.end, k});
                }
                if (!ip.takes.empty()) items.push_back(std::move(ip));
            }
        } else {
            for (std::size_t k = 0; k < runs.size(); ++k) {
                const Run& run = runs[k];
                ItemPlan ip{run.t0, run.t0 + (run.to - run.from), {}};
                if (!clip(ip.start, ip.end)) continue;
                ip.takes.push_back({run.from + (ip.start - run.t0), true, k});
                items.push_back(std::move(ip));
            }
        }
        if (items.empty()) continue;
        if (r.isMidi) {
            if (!r.midi.empty())
                SUPPLE_TRY(commitMidiTake(txn(), s, r, runs, items, rate, out, stack, env));
            continue;
        }
        model::EditTxn& t = txn();
        const Id source = sourceOf(r, rate);
        for (const ItemPlan& ip : items) {
            std::optional<RecordingWarning> skipped;
            if (stack) {
                StackTarget target = stackTarget(s, r, ip, rate, false);
                if (!target.pieces.empty()) {
                    auto stacked = stackAudio(t, s, r, runs, ip, rate, source, target, env);
                    if (!stacked) return std::move(stacked).error();
                    out.push_back(std::move(*stacked));
                    continue;
                }
                skipped = std::move(target.skipped);
            }
            model::Item item;
            item.track = r.track;
            const double start = static_cast<double>(ip.start) / rate;
            const double end = static_cast<double>(ip.end) / rate;
            model::placeItemSeconds(s, item, start, end);  // in the track's timebase
            RecordedInfo info;
            info.warnings = recordingWarnings(r);
            if (skipped) {
                if (!info.warnings) info.warnings.emplace();
                info.warnings->push_back(std::move(*skipped));
            }
            std::optional<Id> active;
            for (std::size_t k = 0; k < ip.takes.size(); ++k) {
                model::Take take;
                take.source = source;
                take.startOffset =
                    static_cast<double>(ip.takes[k].fileFrame) / rate;  // < 0: silence first
                take.name = r.file.stem().string();
                if (ip.takes.size() > 1) take.name += " pass " + std::to_string(k + 1);
                const Id tk = t.create(std::move(take));
                item.takes.push_back(tk);
                info.takes.push_back(tk.str());
                if (ip.takes[k].whole) active = tk;  // the newest whole pass...
            }
            if (!active) active = item.takes.back();  // ...or the last one
            item.activeTake = active;
            const Id it = t.create(std::move(item));
            info.track = r.track.str();
            info.item = it.str();
            info.take = active->str();
            info.file = r.file.string();
            info.seconds = end - start;
            info.lostFrames = static_cast<std::int64_t>(r.overflowFrames);
            out.push_back(std::move(info));
        }
    }
    return out;
}

// On the model thread: resolve the current location before the worker
// finalizes the sidecar. A save can relocate scratch files while hashing.
void EngineApp::finalizeRecordingHash(Id source, model::MediaSource expected, RecordedTake take,
                                      std::string hash, std::string branch,
                                      std::uint64_t generation) {
    const auto current = versions().head(branch);
    if (!current || !current->media.find(source)) return;
    const fs::path base = projectDir().empty() ? options_.workdir : projectDir();
    const fs::path path = fs::path(expected.path).is_absolute()
                              ? fs::path(expected.path)
                              : base / current->project->mediaDir / expected.path;
    auto* dispatcher = commands_;
    startJob([this, dispatcher, source, expected, take = std::move(take), hash = std::move(hash),
              branch = std::move(branch), generation, path](supple::StopToken stop) mutable {
        if (stop.stop_requested()) return;
        detail::RecordingInfo side{take.track,    take.startSample, take.sampleRate,
                                   take.segments, take.loop.start,  take.loop.end,
                                   hash};
        side.frames = take.frames;
        side.punch = take.punch;
        Status finalized;
        {
            std::lock_guard lock(recordingFinalizeMutex_);
            std::error_code ec;
            finalized =
                fs::is_regular_file(path, ec)
                    ? detail::writeSidecar(path, side)
                    : Status{Error("file.open", "recording moved or disappeared", path.string(),
                                   "restore the recording WAV at the reported path before "
                                   "finalizing its hash or recovering it")};
        }
        if (stop.stop_requested()) return;
        dispatcher->post(
            "record.finalize",
            [this, source, expected, take = std::move(take), hash = std::move(hash),
             branch = std::move(branch), generation, path,
             finalized = std::move(finalized)]() mutable -> Status {
                if (projectGeneration() != generation) return {};
                const auto latest = versions().head(branch);
                if (!latest || !latest->media.find(source)) return {};
                const fs::path folder = projectDir().empty() ? options_.workdir : projectDir();
                const fs::path now = fs::path(expected.path).is_absolute()
                                         ? fs::path(expected.path)
                                         : folder / latest->project->mediaDir / expected.path;
                if (now != path) {
                    finalizeRecordingHash(source, expected, std::move(take), std::move(hash),
                                          branch, generation);
                    return {};
                }
                SUPPLE_TRY(finalized);
                if (history_.store().updateMediaHash(source, expected, hash, branch)) {
                    auto event = json::Value::object(
                        {{"version", versions().headVersion(branch)}, {"branch", branch}});
                    emit("session.changed", std::move(event));
                }
                return {};
            });
    });
}

}  // namespace supple::engine

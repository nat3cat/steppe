// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "launcher/launch_capture.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>
#include <vector>

#include "launcher/capture_tempo.h"
#include "launcher/clip_launch.h"
#include "launcher/launch_control.h"
#include "playback/plan.h"
#include "playback/plan_mix.h"
#include "rack/rack_process.h"
#include "supple/model/session.h"

namespace supple::engine::detail {

namespace {

bool playrateEnvelope(const model::Envelope& e) {
    return e.target.object == model::kMaster && e.target.param == "playrate";
}

// Whether the envelopes of two sessions that `pick` selects are the same.
template <class Pick>
bool sameEnvelopes(const model::Session& a, const model::Session& b, Pick pick) {
    if (a.envelopes.sameStorage(b.envelopes)) return true;
    std::size_t n = 0;
    for (const auto& e : a.envelopes) {
        if (!pick(*e.value)) continue;
        ++n;
        const model::Envelope* other = b.envelopes.find(e.id);
        if (!other || !(*other == *e.value)) return false;
    }
    for (const auto& e : b.envelopes)
        if (pick(*e.value)) {
            if (n == 0) return false;
            --n;
        }
    return n == 0;
}

bool samePlayrate(const model::Session& a, const model::Session& b) {
    return a.project->playrate == b.project->playrate && sameEnvelopes(a, b, playrateEnvelope);
}

// Context changes are accounted for by the follow tables. Any other edit
// counts, markers included.
bool sameApartFromPlayrate(const model::Session& a, const model::Session& b) {
    auto x = *a.project;
    x.playrate = b.project->playrate;
    return x == *b.project &&
           sameInputsExcept(a, b, {model::Kind::Context, model::Kind::Envelope}) &&
           sameEnvelopes(a, b, [](const model::Envelope& e) { return !playrateEnvelope(e); });
}

}  // namespace

Status LaunchCapturer::set(bool on, std::optional<model::LaunchQuantize> quantize) {
    endWhenHeard();
    if (on && c_.on && c_.end) {  // on again before its end: it runs on
        c_.end.reset();
        return {};
    }
    if (on == c_.on) return {};
    if (on) {
        c_ = {};
        c_.on = c_.any = c_.pending = true;
        place();
        return {};
    }
    const Plan* plan = playback_.plan();
    if (quantize && *quantize != model::LaunchQuantize::None && !c_.pending &&
        playback_.playRequested()) {
        // The next boundary, where a launch of every track with clips made now
        // would land: the same floor, so the two agree.
        std::vector<LaunchRequest> every;
        if (plan)
            for (const Node& n : plan->nodes)
                if (!n.players.empty())
                    every.push_back({n.id, LaunchLogEntry::Action::Arrangement, {}, {}});
        auto placed = launches_.placer().place(every, *quantize, launches_.besideBars(c_.epoch));
        if (!placed) return std::move(placed).error();
        // (A boundary in another epoch: a relocation is coming, so it ends now.)
        if (placed->epoch == c_.epoch && placed->songFrame > c_.startSong) {
            // The beat of the sample it ends on, as the commit's `to` reads it
            // (the boundary's own beat when that is a whole sample).
            c_.end = {placed->songFrame,
                      playback_.session()->timeMap->beatAt(double(placed->anchorSample) /
                                                           playback_.sampleRate())};
            return {};
        }
    }
    endHere(c_.pending ? c_.startSong : heardSong());
    return {};
}

void LaunchCapturer::endHere(std::int64_t song) {
    settleStart(true);
    c_.endSong = song;
    c_.endedIn = playback_.sharedSession();
    c_.end.reset();
    c_.on = false;
    if (!c_.pending && c_.placed && !c_.closed) {
        judgeInNote(true);
        c_.facts = facts();
        c_.closed = true;
    }
    c_.pending = false;
}

void LaunchCapturer::endWhenHeard() {
    if (ending() && heardSong() >= c_.end->song) endHere(c_.end->song);
}

std::optional<std::int64_t> LaunchCapturer::left() const {
    if (!ending()) return {};
    return std::max<std::int64_t>(c_.end->song - heardSong(), 0);
}

void LaunchCapturer::service() {
    endWhenHeard();
    settleStart(false);
    // A plan that keeps the pitch played while it ran: launch.commit warns; the
    // capture runs on, its render exact.
    const Plan* plan = playback_.plan();
    if (running() && plan && plan->rateStretch) c_.facts.stretched = true;
}

void LaunchCapturer::relocating() {
    endWhenHeard();
    // (One that is in the next epoch already goes on there: retiming().)
    if (!running() || c_.epoch > playback_.epoch()) return;
    c_.end.reset();  // not reached
    const std::int64_t heard = heardSong();
    if (heard > c_.startSong)
        endHere(heard);
    else
        c_.pending = true;  // nothing ran yet
}

void LaunchCapturer::beforeRetiming() {
    if (running()) judgeInNote(true);
}

void LaunchCapturer::retiming(const std::shared_ptr<const model::Session>& heard, std::int64_t to,
                              const LoopRange& loop) {
    endWhenHeard();
    if (!running()) return;
    settleStart(true);
    Part part = c_;
    part.endSong = heardSong();
    part.retimes = launches_.log().retimes().size() - 1;
    part.endedIn = heard;
    const model::Session& now = *playback_.session();
    const double rate = playback_.sampleRate();
    if (c_.end) {
        // As far on as it was, in beats, and there on its own.
        LaunchCapture left;
        left.heardIn = heard;
        left.startSample = part.startSample;
        left.loop = part.loop;
        left.frames = part.endSong - part.startSong;
        left.endsFrame = c_.end->song - part.startSong;
        left = onBeats(left, rate, now, loop);
        c_.end->song = std::max(to, countAt(to + *left.endsFrame - left.frames, to, loop,
                                            sampleOfBeat(*now.timeMap, c_.end->beat, rate)));
    }
    if (part.endSong > part.startSong)
        c_.before.push_back(std::move(part));
    else if (c_.before.empty())
        return;  // nothing ran yet: relocating()
    c_.epoch = playback_.epoch() + 1;
    c_.startSong = c_.startSample = to;
    c_.startStream = 0;
    c_.loop = loop;
}

void LaunchCapturer::retimingInPlace(const std::shared_ptr<const model::Session>& heard,
                                     const std::shared_ptr<const LaunchRetime>& retime) {
    endWhenHeard();
    // (With an epoch of its own the transport ends it: relocating().)
    if (!running() || retime->begins) return;
    settleStart(true);
    judgeInNote(true);
    Part part = c_;
    part.endedIn = heard;
    part.retimes = launches_.log().retimes().size() - 1;
    part.leftAtSeconds = true;
    c_.before.push_back(std::move(part));
    c_.cameWith = retime;
    if (c_.end) c_.end->beat = retime->map->beatAt(retime->before->secondsAt(c_.end->beat));
}

void LaunchCapturer::settleStart(bool now) {
    if (!c_.cameWith || !(now || c_.cameWith->taken())) return;
    const std::int64_t at = c_.cameWith->at();
    c_.cameWith.reset();
    std::int64_t song = at;
    if (const auto heard = playback_.heardSong(c_.epoch); heard && heard->looping)
        song = countAt(static_cast<std::int64_t>(std::floor(heard->song)), heard->loopStart,
                       {heard->loopStart, heard->loopEnd, true}, at);
    if (song <= c_.startSong) {  // it began with it
        c_.before.pop_back();
        return;
    }
    c_.before.back().endSong = c_.startSong = song;
    c_.startSample = at;
    c_.startStream = 0;
}

void LaunchCapturer::songMovedBack(std::uint64_t epoch, std::int64_t by) {
    if (!c_.placed) return;
    for (Part& part : c_.before)
        if (part.epoch == epoch) {
            part.startSong -= by;
            part.endSong -= by;
        }
    if (c_.epoch != epoch) return;
    c_.startSong -= by;
    c_.endSong -= by;
    if (c_.end) c_.end->song -= by;
}

std::int64_t LaunchCapturer::heardSong() const {
    const auto heard = playback_.heardSong(c_.epoch);
    if (!heard) return c_.startSong;
    return std::max(c_.startSong, static_cast<std::int64_t>(std::floor(heard->song)));
}

void LaunchCapturer::place() {
    judgeInNote(false);  // placed already: once what was due before it has switched
    if (!c_.on || !c_.pending) return;
    const auto clock = launches_.placer().clock();
    if (!clock) return;           // relocating: the next service
    c_.startSample = clock->pos;  // where it will begin, so far
    c_.loop = clock->loop;
    std::int64_t song = clock->pos;  // at a play start, the epoch's first position
    std::int64_t stream = 0;
    const auto heard = clock->playing ? playback_.heardSong(clock->epoch) : std::nullopt;
    if (heard) {
        stream = heard->stream;
        // The position heard now, on the song's running count, and where that is
        // in the song (folded by the loop it runs under).
        song = static_cast<std::int64_t>(std::floor(heard->song));
        c_.startSample =
            heard->looping && song >= heard->loopEnd
                ? heard->loopStart + (song - heard->loopStart) % (heard->loopEnd - heard->loopStart)
                : song;
    } else if (clock->stream != 0) {
        // Stopped, it begins where playing starts; playing, the clock has not
        // caught up with the epoch: the next service.
        return;
    }
    c_.pending = false;
    c_.placed = true;
    c_.epoch = clock->epoch;
    c_.startSong = song;
    c_.startStream = stream;
    const model::Session* session = playback_.session();
    c_.version = session ? session->version : 0;
    // As heard: where it began, and the counters now.
    const Plan* plan = playback_.plan();
    c_.facts = {};
    c_.facts.fromPlayStart = stream == 0;
    c_.facts.liveInput = plan && plan->anyLive;
    c_.facts.stretched = plan && plan->rateStretch;
    c_.facts.pluginFailed = playback_.pluginFailed();  // failed before it began
    c_.facts.launchUnlogged = launches_.acksLost();
    // Begun over frames the renderer rendered after a late leave, before it
    // settled, which may still hold an unheard switch: known only as it is
    // placed, as the span's record moves on to later epochs.
    c_.facts.launchUnsettled = queue_.overLateSpan(clock->epoch, stream);
    c_.misses = playback_.misses();
    c_.bridgeLate = playback_.bridgeLate();
    c_.xruns = playback_.xruns().value_or(0);
    c_.errors = playback_.processErrors();
    c_.closed = false;
    c_.inNoteJudged = false;
    judgeInNote(false);
    // A guessed return still ahead: where it really was is not known.
    if (launches_.returnGuessedAfter(c_.epoch, song)) c_.facts.edited = true;
}

bool LaunchCapturer::launchDueBefore() const {
    for (const LaunchSlot& s : queue_.slots()) {
        const std::uint64_t st = s.state.load(std::memory_order_acquire);
        if (s.epoch.load(std::memory_order_relaxed) != c_.epoch || s.song() >= c_.startSong)
            continue;
        if (LaunchSlot::undecided(st)) return true;
        if (LaunchSlot::status(st) == LaunchSlot::kApplied &&
            !s.done.load(std::memory_order_acquire)
                 .contains(s.required.load(std::memory_order_relaxed)))
            return true;
    }
    return false;
}

void LaunchCapturer::judgeInNote(bool now) {
    if (!c_.placed || c_.pending || c_.inNoteJudged) return;
    // Once every launch due before its start has switched on all its targets and
    // so is in the log: a shifted channel switches later in the stream, after
    // the capture may have been placed.
    if (c_.startStream != 0 && !now && launchDueBefore()) return;
    launches_.readAcks();  // sorts them too: the newest entry before it is by position
    c_.facts.beganInNote = beganInNote();
    c_.inNoteJudged = true;
}

bool LaunchCapturer::beganInNote() const {
    // Begun while playing inside a note a track's clip or arrangement was
    // sounding: live holds it, its replay never starts it. (From a play start or
    // a relocation live starts afresh: no note sounds on.)
    const Plan* plan = playback_.plan();
    if (c_.startStream == 0 || !plan) return false;
    const LaunchLog& log = launches_.log();
    const auto before = log.newestBefore(c_.epoch, c_.startSong);
    // Whether a note of `players`, which play `track`'s clips, sounds there;
    // absent on the arrangement.
    const auto clipSounds = [&](model::Id track, const auto& owner) -> std::optional<bool> {
        const auto it = before.find(track);
        if (it == before.end()) return std::nullopt;
        const LaunchLogEntry e = log.playedIn(c_.epoch, it->second);
        if (e.action == LaunchLogEntry::Action::Arrangement) return std::nullopt;
        const int k = e.action == LaunchLogEntry::Action::Clip ? playerOf(owner, e.clip) : -1;
        return k >= 0 &&
               clipNoteSounding(*plan, owner.players[static_cast<std::size_t>(k)], e.anchorSample,
                                e.anchorBeat, e.anchorSample > c_.startSample, c_.startSample);
    };
    for (const Node& n : plan->nodes) {
        const auto clip = clipSounds(n.id, n);
        if (clip ? *clip : arrangementNoteSounding(n, c_.startSample)) return true;
        if (n.rack)  // a rack's Notes feeds play their source track's clips
            for (const NotesFeed& feed : n.rack->notes)
                if (feed.follows && feed.source && clipSounds(*feed.source, feed).value_or(false))
                    return true;
    }
    return false;
}

CaptureFacts LaunchCapturer::facts() const {
    CaptureFacts f = c_.facts;
    if (c_.closed || c_.pending) return f;
    const auto xruns = playback_.xruns();
    f.dropout = f.dropout || playback_.misses() != c_.misses ||
                playback_.bridgeLate() != c_.bridgeLate || (xruns && *xruns != c_.xruns);
    f.pluginFailed =
        f.pluginFailed || playback_.processErrors() != c_.errors || playback_.pluginFailed();
    f.launchUnlogged = f.launchUnlogged || launches_.acksUnjudged();
    return f;
}

void LaunchCapturer::edited(const model::Session& before, const model::Session& after) {
    if (!running() || &before == &after) return;
    if (!samePlayrate(before, after)) c_.facts.rateChanged = true;
    if (!sameApartFromPlayrate(before, after)) c_.facts.edited = true;
    const Plan* plan = playback_.plan();
    if (plan && plan->anyLive) c_.facts.liveInput = true;
}

void LaunchCapturer::returnedByPlan() {
    // The replay itself plays a logged return as heard.
    if (running()) c_.facts.edited = true;
}

void LaunchCapturer::rateChanged() {
    if (running()) c_.facts.rateChanged = true;
}

void LaunchCapturer::launchLost() {
    if (running()) c_.facts.launchUnlogged = true;
}

void LaunchCapturer::launchUnsettled() {
    if (c_.any) c_.facts.launchUnsettled = true;
}

std::optional<LaunchCapture> LaunchCapturer::read() {
    if (!c_.any) return std::nullopt;
    launches_.service();  // what has applied so far is in the log
    LaunchCapture out;
    out.on = c_.on;
    out.placed = c_.placed;
    out.committedIn = c_.committedIn;
    out.version = c_.version;
    out.heardIn = c_.on ? playback_.sharedSession() : c_.endedIn;
    out.startSample = c_.startSample;
    out.loop = c_.loop;
    if (c_.pending) return out;
    out.facts = facts();
    // Running time on the song's count: the same as stream frames without a
    // playrate, song samples under one.
    std::int64_t end = c_.on ? heardSong() : c_.endSong;
    if (ending()) {
        end = std::min(end, c_.end->song);
        out.endsFrame = c_.end->song;  // so far on its epoch's count
        out.endsBeat = c_.end->beat;
    }
    std::vector<Part> heard = c_.before;
    heard.push_back(c_);
    heard.back().endedIn = out.heardIn;
    heard.back().endSong = end;
    if (c_.cameWith) heard.back().startSong = INT64_MAX;
    // The executors are ahead of the listener, who may not have come to the last tempo.
    while (heard.size() > 1 && heard.back().startSong >= end && heard.rbegin()[1].leftAtSeconds) {
        heard.pop_back();
        heard.back().endSong = end;
    }
    std::vector<HeardInTempo> parts;
    for (const Part& part : heard) {
        LaunchCapture& in = parts.emplace_back(out, part.leftAtSeconds).capture;
        in.heardIn = part.endedIn;
        in.startSample = part.startSample;
        in.loop = part.loop;
        in.frames = part.endSong - part.startSong;
        if (in.endsFrame) *in.endsFrame -= part.startSong;
        addFirsts(in, part);
        addWithin(in, part, part.endSong);
    }
    if (parts.size() == 1) return std::move(parts.front().capture);
    return joined(std::move(parts), playback_.sampleRate());
}

bool LaunchCapturer::fadingAtStart(const Part& part, const LaunchLogEntry& e) const {
    if (part.startStream == 0 || e.epoch != part.epoch) return false;
    // How far it began after the switch, on the song's running count. A loop
    // wrap between ends the crossfade (launcher.md), so the song moved from
    // the switch's position (its anchor) as far as the count did: the folded
    // position alone would match a later pass's frames, the count alone a
    // crossfade that a wrap had cut.
    const std::int64_t since = part.startSong - e.songFrame;
    if (part.startSample - e.anchorSample != since) return false;
    const Plan* plan = playback_.plan();
    const Node* n = plan ? findNode(*plan, e.track) : nullptr;
    return n && since < n->launchFadeFrames + n->timelineShift;
}

void LaunchCapturer::addFirsts(LaunchCapture& out, const Part& part) const {
    // What each track played as the capture began: its newest entry before then,
    // a plan's return included. A render begins in each track's first entry as a
    // relocation would (launcher.md): by its phase, its crossfade over. So
    // for a capture begun mid-run inside the crossfade of a switch made in its
    // epoch, what that switch faded from comes first, and the switch after it at
    // frame 0: its replay crossfades as live did.
    const LaunchLog& log = launches_.log();
    const auto atStart = [&](std::size_t i) {
        LaunchLogEntry e = log.playedIn(part.epoch, i, part.retimes);
        e.runningFrame = 0;
        e.epoch = part.epoch;
        return e;
    };
    for (const auto& [track, i] : log.newestBefore(part.epoch, part.startSong)) {
        const LaunchLogEntry first = atStart(i);
        if (fadingAtStart(part, log[i])) {
            LaunchLogEntry from = first;  // the arrangement, unless an entry came before
            from.action = LaunchLogEntry::Action::Arrangement;
            from.clip = {};
            for (std::size_t k = i; k-- > 0;)
                if (log[k].track == track) {
                    from = atStart(k);
                    break;
                }
            // Only what the crossfade fades from, no launch at the start: no
            // scene's (launch.commit counts a scene's launches at a frame to
            // write its section).
            from.scene.reset();
            out.launches.push_back(from);
        } else if (first.action == LaunchLogEntry::Action::Arrangement) {
            continue;
        }
        out.launches.push_back(first);
    }
}

void LaunchCapturer::addWithin(LaunchCapture& out, const Part& part, std::int64_t end) const {
    // In frame order: the log's, where a return comes first at a frame it shares
    // (a launch there came after it).
    const LaunchLog& log = launches_.log();
    const auto firsts = static_cast<std::ptrdiff_t>(out.launches.size());
    // A launch it lists from an epoch that has ended while the callback has not
    // left it yet, at or past what was played there: whether it was heard is not
    // known.
    const bool unjudged = part.epoch < playback_.epoch() && !launches_.judgedEnd(part.epoch);
    const std::int64_t played = unjudged ? playback_.playedStream(part.epoch) : INT64_MAX;
    for (std::size_t i = 0; i < log.size(); ++i) {
        const LaunchLogEntry& e = log[i];
        if (e.epoch != part.epoch || e.songFrame >= end) continue;
        if (log.meta(i).key >= played) out.facts.launchUnsettled = true;
        if (e.songFrame < part.startSong) continue;
        LaunchLogEntry in = log.playedIn(part.epoch, i, part.retimes);
        in.runningFrame = e.songFrame - part.startSong;
        out.launches.push_back(in);
    }
    std::stable_sort(out.launches.begin() + firsts, out.launches.end(),
                     [](const LaunchLogEntry& a, const LaunchLogEntry& b) {
                         return a.runningFrame < b.runningFrame;
                     });
}

}  // namespace supple::engine::detail

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A launched clip's notes (ADR-0097), and what a clip's take chain takes in,
// gives out and automates.
#include <algorithm>
#include <cmath>

#include "launcher/clip_launch.h"
#include "launcher/clip_player.h"
#include "playback/plan.h"
#include "playback/plan_events.h"
#include "playrate/rate_sources.h"
#include "rack/rack_process.h"
#include "supple/model/note_gain.h"

namespace supple::engine::detail {

namespace {

// A following clip's note: its key as the tables map it where it begins in the
// clip and in the song (`base` the pass's song beat), a note-off and a pressure as
// its note-on.
void followEvent(const Plan& p, const ClipPlayer& pl, const ClipEvent& ce, double base,
                 host::Event& e) SUPPLE_RT {
    if (!pl.follow || !p.follow) return;
    const auto sounds = [&](int channel, int key) SUPPLE_RT {
        return followedKey(*pl.follow, *p.follow, ce.context, base + ce.begins, channel, key);
    };
    if (e.kind == host::Event::Kind::NoteOn || e.kind == host::Event::Kind::NoteOff)
        e.key = static_cast<std::int16_t>(sounds(e.channel, e.key));
    else if (e.kind == host::Event::Kind::Midi && (e.midi[0] & 0xf0) == 0xa0)
        e.midi[1] = static_cast<std::uint8_t>(sounds(e.midi[0] & 15, e.midi[1]));
}

bool playsNotes(const ClipPlayer* pl) SUPPLE_RT {
    return pl && pl->midi && !pl->muted && !pl->events.empty() && pl->periodBeats > 0;
}

// The player of a node's launched clip.
const ClipPlayer* launchedPlayer(const Node& n) SUPPLE_RT {
    const LaunchState& L = n.launch.now;
    return L.kind == LaunchState::Kind::Clip && L.player >= 0
               ? &n.players[static_cast<std::size_t>(L.player)]
               : nullptr;
}

// The notes of `n`'s clip `pl` in `events` from `first` on, as the track's sends hear them.
template <class Events, class EventOf>
void strikeForSends(const Node& n, const ClipPlayer* pl, Events& events, std::size_t first,
                    EventOf&& eventOf) SUPPLE_RT {
    if (!pl || !pl->ownInstrument || pl->sentGain == 1) return;
    std::size_t kept = first;
    for (std::size_t i = first; i < events.size(); ++i) {
        host::Event& e = eventOf(events[i]);
        // (Of a silent clip only what an edit has silenced ends.)
        if (pl->sentGain == 0 && e.noteId >= 0 &&
            (e.kind == host::Event::Kind::NoteOn ||
             n.midiInput[static_cast<std::size_t>(e.noteId)] < 0))
            continue;
        if (e.kind == host::Event::Kind::NoteOn) {
            e.velocity =
                model::noteStrength(static_cast<int>(std::lround(e.velocity * 127)), pl->sentGain);
        }
        if (kept != i) events[kept] = events[i];
        ++kept;
    }
    events.resize(kept);
}

const ChaseIndex kNothing;

// The clip's stream starts at frame `at` of the block: what its events before
// song sample `from` still hold there, by its phase, each through `send`,
// where the song stands at `heard` (a note that has ended by then is over).
// Of its pass there; the pass before it leaves its controllers, where the
// launch has played one. `pl` null: a player without notes, or none.
// `anywhere`: it plays before its anchor too.
template <class Send>
void startClip(const Plan& p, const ClipPlayer* pl, const LaunchState& L, bool anywhere,
               double from, double heard, std::uint32_t at, ChaseState& chasing,
               Send&& send) SUPPLE_RT {
    chasing.begin(at);
    std::uint32_t order = kFirstChased;
    const auto put = [&](host::Event e) SUPPLE_RT {
        e.time = at;
        markChased(e, ++order);
        chasing.yield(e);
        send(e);
    };
    const auto back = [&](host::Event e) SUPPLE_RT {
        e.time = at;
        markChased(e, kBeforeStart);
        send(e);
    };
    if (!playsNotes(pl)) {
        chasing.rest(kNothing, 0, back);
        return;
    }
    const time::TimeMap& tm = *p.timeMap;
    const std::int64_t origin = time::samplesAt(p.startSeconds, p.rate);
    const auto sampleOf = [&](double beat) SUPPLE_RT {
        return time::samplesAt(tm.secondsAt(beat), p.rate) - origin;
    };
    // The pass the song is in: the last that starts by `from`, on the sample.
    const double period = pl->periodBeats;
    const double beat = tm.beatAt((from + double(origin)) / p.rate);
    auto k = static_cast<std::int64_t>(std::floor((beat - L.anchorBeat) / period));
    if (double(sampleOf(L.anchorBeat + double(k + 1) * period)) <= from) ++k;
    const bool plays = (k >= 0 || anywhere) && !(pl->once && k > 0);
    const double base = L.anchorBeat + double(k) * period;
    const auto cursor =
        plays ? static_cast<std::size_t>(
                    std::partition_point(pl->events.begin(), pl->events.end(),
                                         [&](const ClipEvent& e) SUPPLE_RT {
                                             return double(sampleOf(base + e.beat)) < from;
                                         }) -
                    pl->events.begin())
              : 0;
    const bool passBefore = plays && k != 0;
    chasing.rest(pl->chase, passBefore ? pl->events.size() : cursor, back);
    if (passBefore) {
        const auto left = [&](std::size_t i) SUPPLE_RT { put(pl->events[i].event); };
        chasing.controllers(pl->chase, pl->events.size(), left);
        chasing.sostenutoLeft(pl->chase, cursor, left);
    }
    // An anchor rounded up past an event leaves that one out (clipMidi).
    const auto putAt = [&](std::size_t i) SUPPLE_RT {
        const ClipEvent& ce = pl->events[i];
        if (k >= 0 && sampleOf(base + ce.beat) < L.anchorSample) return;
        host::Event e = ce.event;
        followEvent(p, *pl, ce, base, e);
        put(e);
    };
    chasing.controllers(pl->chase, cursor, putAt);
    chasing.notes(
        pl->chase, cursor,
        [&](std::size_t end)
            SUPPLE_RT { return double(sampleOf(base + pl->events[end].beat)) <= heard; },
        putAt);
}

// A MIDI player's events in the song frames [song0, song0 + frames) under
// launch state L, each with its frame in `time`, through `send`.
template <class Send>
void clipMidi(const Plan& p, const ClipPlayer& pl, const LaunchState& L, std::int64_t song0,
              std::uint32_t frames, Send&& send) SUPPLE_RT {
    if (!playsNotes(&pl)) return;
    const time::TimeMap& tm = *p.timeMap;
    const std::int64_t origin = time::samplesAt(p.startSeconds, p.rate);
    const std::int64_t song1 = song0 + frames;
    // The sample decides: an event plays in the block holding its rounded
    // sample, so the beat search starts a whole sample before song0 (an
    // event up to half a sample earlier rounds into it: a quantized
    // launch's anchor, rounded up past its boundary, has its first note
    // there) and ends at song1 (one rounding to song1 is the next block's).
    // The margin also covers the beats' floating-point error at the edges.
    const double b0 = tm.beatAt(double(song0 - 1 + origin) / p.rate);
    const double b1 = tm.beatAt(double(song1 + origin) / p.rate);
    const double period = pl.periodBeats;
    auto kLo = static_cast<std::int64_t>(std::floor((b0 - L.anchorBeat) / period)) - 1;
    auto kHi = static_cast<std::int64_t>(std::floor((b1 - L.anchorBeat) / period)) + 1;
    // Nothing before the anchor, unless a wrap or relocation since the launch
    // took the song there: a loop clip then plays by its phase.
    const bool before = L.unanchored && !pl.once;
    if (!before) kLo = std::max<std::int64_t>(kLo, 0);
    if (pl.once) kHi = std::min<std::int64_t>(kHi, 0);
    for (std::int64_t k = kLo; k <= kHi; ++k) {
        const double base = L.anchorBeat + double(k) * period;
        auto it = std::lower_bound(pl.events.begin(), pl.events.end(), b0 - base,
                                   [](const ClipEvent& e, double b) { return e.beat < b; });
        for (; it != pl.events.end() && it->beat <= b1 - base; ++it) {
            if (it->firstPeriod && k != 0) continue;
            const std::int64_t at = time::samplesAt(tm.secondsAt(base + it->beat), p.rate) - origin;
            if (at < song0 || at >= song1 || (!before && at < L.anchorSample)) continue;
            host::Event e = it->event;
            followEvent(p, pl, *it, base, e);
            e.time = static_cast<std::uint32_t>(at - song0);
            send(e);
        }
    }
}

// clipMidi on a playrate plan: the events for frames [0, frames) whose song
// positions are the rate timeline's at devices `dev0 + i` (the input side).
// As rateEvents plays the timeline's: an event plays at the first frame whose
// song position reaches it, and what `stage` holds ends where the song enters
// a new loop pass. `pass`: the output's loop pass (a later one, read ahead,
// plays before the anchor, as foldInput's fold does). `pl` null: no notes,
// only those ends. Where the stream starts (`from` but After) and at each
// such end, what the clip holds there comes first (startClip). Within
// capacity: never allocates.
void rateClipMidi(const Plan& p, const PlayrateTimeline& tl, const ClipPlayer* pl,
                  const LaunchState& L, std::int64_t dev0, std::uint32_t frames, std::int64_t pass,
                  ClipWindow from, Stage& stage, ChaseState& chasing) SUPPLE_RT {
    if (frames == 0) return;
    InputNotes held(stage, chasing);
    const auto send = [&](const host::Event& e) SUPPLE_RT { held.add(e); };
    const double here = tl.phase(dev0);
    double before = tl.phase(dev0 - 1);
    if (from == ClipWindow::Here) {
        before = here;
    } else if (from == ClipWindow::Anchor) {
        // The anchor in this pass, at most a frame's step behind (the
        // switch is the first frame whose song position reaches it).
        const double anchor = here - (tl.position(dev0) - double(L.anchorSample));
        if (anchor < before && anchor >= here - model::kMaxPlayrate) before = anchor;
    }
    const double last = tl.phase(dev0 + frames - 1);
    const std::int64_t c0 = tl.cycle(before), c1 = tl.cycle(last);
    const double length = tl.looping() ? tl.cycleLength() : 0.0;
    const bool notes = playsNotes(pl);
    const time::TimeMap& tm = *p.timeMap;
    const std::int64_t origin = time::samplesAt(p.startSeconds, p.rate);
    for (std::int64_t c = c0; c <= c1; ++c) {
        std::uint32_t start = 0;
        if (c != c0) {
            // The frame where the song enters pass c: what is held ends there.
            std::uint32_t lo = 0, hi = frames - 1;
            while (lo < hi) {
                const auto mid = lo + (hi - lo) / 2;
                if (tl.cycle(tl.phase(dev0 + mid)) < c)
                    lo = mid + 1;
                else
                    hi = mid;
            }
            start = lo;
            held.endAll(start);
        }
        const double offset = double(c) * length;
        const double a = before - offset, b = last - offset;
        const bool inclusive = from != ClipWindow::After && c == c0;
        // Before the anchor: unanchored, or a later pass than the output's.
        const bool anywhere = (L.unanchored || c > pass) && !(pl && pl->once);
        if (inclusive || c != c0)
            startClip(p, pl, L, anywhere, c == c0 ? a : tl.loopStart(),
                      tl.phase(dev0 + start) - offset, start, chasing, send);
        if (!notes) continue;
        // The sample decides, (a, b] on the rounded sample: the beat search
        // reaches a whole sample past both ends (an event up to half a
        // sample outside rounds in), as clipMidi's.
        const double b0 = tm.beatAt((a - 1 + double(origin)) / p.rate);
        const double b1 = tm.beatAt((b + 1 + double(origin)) / p.rate);
        const double period = pl->periodBeats;
        auto kLo = static_cast<std::int64_t>(std::floor((b0 - L.anchorBeat) / period)) - 1;
        auto kHi = static_cast<std::int64_t>(std::floor((b1 - L.anchorBeat) / period)) + 1;
        if (!anywhere) kLo = std::max<std::int64_t>(kLo, 0);
        if (pl->once) kHi = std::min<std::int64_t>(kHi, 0);
        for (std::int64_t k = kLo; k <= kHi; ++k) {
            const double base = L.anchorBeat + double(k) * period;
            auto it = std::lower_bound(pl->events.begin(), pl->events.end(), b0 - base,
                                       [](const ClipEvent& e, double x) { return e.beat < x; });
            for (; it != pl->events.end() && it->beat <= b1 - base; ++it) {
                if (it->firstPeriod && k != 0) continue;
                const std::int64_t at =
                    time::samplesAt(tm.secondsAt(base + it->beat), p.rate) - origin;
                const double x = double(at);
                if ((inclusive ? x < a : x <= a) || x > b) continue;
                if (!anywhere && at < L.anchorSample) continue;
                if (tl.looping() && (x >= tl.loopEnd() || (c > 0 && x < tl.loopStart()))) continue;
                // Its frame: the first whose song position (in pass c) reaches it.
                std::uint32_t lo = start, hi = frames - 1;
                while (lo < hi) {
                    const auto mid = lo + (hi - lo) / 2;
                    if (tl.phase(dev0 + mid) - offset < x)
                        lo = mid + 1;
                    else
                        hi = mid;
                }
                host::Event e = it->event;
                followEvent(p, *pl, *it, base, e);
                e.time = lo;
                held.add(e);
            }
        }
    }
}

}  // namespace

void rateLaunchMidi(Plan& p, Node& n, std::int64_t pos, std::uint32_t frames) SUPPLE_RT {
    const LaunchState& L = n.launch.now;
    const ClipPlayer* const pl = launchedPlayer(n);
    const PlayrateTimeline& tl = *p.timelines[n.live ? 1 : 0];
    const std::int64_t dev0 = pos - n.timelineShift;
    const ClipWindow from = n.launch.fresh  ? ClipWindow::Anchor
                            : n.chasing.due ? ClipWindow::Here
                                            : ClipWindow::After;
    n.launch.fresh = false;
    auto& events = n.midiStage.blockEvents;
    const std::size_t before = events.size();
    rateClipMidi(p, tl, pl, L, dev0, frames, tl.cycle(tl.phase(dev0)), from, n.midiStage,
                 n.chasing);
    strikeForSends(n, pl, events, before,
                   [](host::Event& e) SUPPLE_RT -> host::Event& { return e; });
}

void launchMidi(Plan& p, Node& n, std::int64_t pos, std::uint32_t frames) SUPPLE_RT {
    const LaunchState& L = n.launch.now;
    if (L.kind == LaunchState::Kind::Arrangement) return;
    const ClipPlayer* const pl = launchedPlayer(n);
    auto& target = n.midiStage.blockEvents;
    const std::size_t before = target.size();
    const auto send = [&](const host::Event& e) SUPPLE_RT {
        if (target.size() == target.capacity()) return;  // never allocate here
        target.push_back(e);
        n.chasing.hear(e);
    };
    const std::int64_t song = songFrame(p, n, pos);
    if (n.chasing.due)
        startClip(p, pl, L, L.unanchored && !(pl && pl->once), double(song), double(song), 0,
                  n.chasing, send);
    if (pl) clipMidi(p, *pl, L, song, frames, send);
    strikeForSends(n, pl, target, before,
                   [](host::Event& e) SUPPLE_RT -> host::Event& { return e; });
}

namespace {

// The launch as a clip's own chain takes it in. `later`: in a later pass of the loop than it is
// heard.
LaunchState inputState(int player, const ClipChainInput& in, bool later) SUPPLE_RT {
    LaunchState L;
    L.kind = LaunchState::Kind::Clip;
    L.player = player;
    L.anchorSample = in.anchorSample;
    L.anchorBeat = in.anchorBeat;
    L.unanchored = in.unanchored || later;
    return L;
}

// What the clip of `pl` holds at song sample `song`, into `past`.
void playerPast(const Plan& p, const ClipPlayer& pl, const LaunchState& L, double song,
                StreamPast& past) SUPPLE_RT {
    // Notes and what comes among them follow the controllers.
    bool notes = false;
    startClip(p, &pl, L, L.unanchored && !pl.once, song, song, 0, past.chasing,
              [&](const host::Event& e) SUPPLE_RT {
                  notes = notes || e.kind == host::Event::Kind::NoteOn;
                  past.add(e, notes);
              });
}

// Launched, a clip put the arrangement's controllers (`of`) back to rest, and left those that have
// none as they were there.
template <class Of>
void pastAtLaunch(const Of& of, const LaunchState& L, std::int64_t shift,
                  StreamPast& past) SUPPLE_RT {
    if (L.unanchored) return;
    const TimelineStream stream{of.events, of.chase, past.chasing};
    past.chasing.controllers(of.chase, stream.cursorAt(double(L.anchorSample + shift)),
                             [&](std::size_t i) SUPPLE_RT {
                                 const host::Event& e = of.events[i].event;
                                 if (Resting::place(e) == Resting::kPlaces) past.add(e, false);
                             });
}

}  // namespace

void clipPast(const Plan& p, const Node& n, double song, StreamPast& past) SUPPLE_RT {
    const LaunchState& L = n.launch.now;
    if (L.kind != LaunchState::Kind::Clip || L.player < 0) return;
    pastAtLaunch(n, L, n.timelineShift, past);
    const ClipPlayer* const pl = launchedPlayer(n);
    const std::size_t before = past.held.size();
    playerPast(p, *pl, L, song, past);
    strikeForSends(n, pl, past.held, before,
                   [](StreamPast::Held& h) SUPPLE_RT -> host::Event& { return h.event; });
}

void clipPast(const Plan& p, const Node& n, const NotesFeed& feed, double song,
              StreamPast& past) SUPPLE_RT {
    const LaunchState& L = feed.launch;
    if (L.kind != LaunchState::Kind::Clip || L.player < 0) return;
    pastAtLaunch(feed, L, n.timelineShift, past);
    playerPast(p, feed.players[static_cast<std::size_t>(L.player)], L, song, past);
}

void clipChainPast(const Plan& p, const Node& n, const TakeChain& tc, std::int64_t device,
                   StreamPast& past) SUPPLE_RT {
    const ClipChainInput in = clipChainInput(n, tc.player);
    if (!in.on || tc.player < 0) return;
    const std::int64_t output = device - n.timelineShift;
    // How far its instrument is ahead, which has the notes at its own input.
    const std::int64_t lead = n.itemShift - n.notesShift(tc);
    std::int64_t folded = 0;
    const auto pass = [&](std::int64_t at) SUPPLE_RT {
        const PlayrateTimeline& tl = *p.timelines[n.live ? 1 : 0];
        return tl.cycle(tl.phase(at));
    };
    const bool later = p.rateEnabled ? pass(output + lead) > pass(output)
                                     : foldInput(p.fold(n.live), output, lead, folded);
    playerPast(p, n.players[static_cast<std::size_t>(tc.player)], inputState(tc.player, in, later),
               p.songSample(output + lead, n.live), past);
}

namespace {

// A sustain pedal (CC 64) event: its channel, and down (64 or more).
bool sustainEvent(const host::Event& e, int& channel, bool& down) {
    if (e.kind != host::Event::Kind::Midi || (e.midi[0] & 0xf0) != 0xb0 || e.midi[1] != 64)
        return false;
    channel = e.midi[0] & 0x0f;
    down = e.midi[2] >= 64;
    return true;
}

}  // namespace

bool clipNoteSounding(const Plan& p, const ClipPlayer& pl, std::int64_t anchorSample,
                      double anchorBeat, bool unanchored, std::int64_t song) {
    if (!pl.midi || pl.muted || pl.events.empty() || !(pl.periodBeats > 0)) return false;
    const time::TimeMap& tm = *p.timeMap;
    const std::int64_t origin = time::samplesAt(p.startSeconds, p.rate);
    const auto sampleOf = [&](double beat) {
        return time::samplesAt(tm.secondsAt(beat), p.rate) - origin;
    };
    const double beat = tm.beatAt(double(song + origin) / p.rate);
    const auto k = static_cast<std::int64_t>(std::floor((beat - anchorBeat) / pl.periodBeats));
    const bool before = unanchored && !pl.once;  // as clipMidi
    const auto played = [&](std::int64_t pass) {
        return (pass >= 0 || before) && !(pl.once && pass > 0);
    };
    // The pedal over its pass and the one before, from where the pass before
    // them left it (a period's end: the clip's last CC 64 on each channel).
    struct Pedal {
        std::int64_t at;
        int channel;
        bool down;
    };
    std::vector<Pedal> pedals;
    std::array<bool, 16> from{};
    if (played(k - 2))
        for (const ClipEvent& e : pl.events) {
            int channel = 0;
            bool down = false;
            if (sustainEvent(e.event, channel, down)) from[std::size_t(channel)] = down;
        }
    for (std::int64_t pass = k - 1; pass <= k; ++pass) {
        if (!played(pass)) continue;
        const double base = anchorBeat + double(pass) * pl.periodBeats;
        for (const ClipEvent& e : pl.events) {
            int channel = 0;
            bool down = false;
            if (!sustainEvent(e.event, channel, down)) continue;
            const std::int64_t at = sampleOf(base + e.beat);
            if (before || at >= anchorSample) pedals.push_back({at, channel, down});
        }
    }
    // Held by the pedal from its note-off to `song`: down before the off
    // (a pedal event at the off's frame comes after it), and not let up
    // from the off to `song`.
    const auto heldThrough = [&](int channel, std::int64_t off) {
        bool down = from[std::size_t(channel & 15)];
        for (const Pedal& x : pedals) {
            if (x.channel != (channel & 15)) continue;
            if (x.at < off)
                down = x.down;
            else if (x.at <= song && !x.down)
                return false;
        }
        return down;
    };
    // Its pass and the one before (a note-off may sit at the period's end).
    for (std::int64_t pass = k - 1; pass <= k; ++pass) {
        if (!played(pass)) continue;
        const double base = anchorBeat + double(pass) * pl.periodBeats;
        for (const ClipEvent& e : pl.events) {
            if (e.event.kind != host::Event::Kind::NoteOff) continue;
            const std::int64_t on = sampleOf(base + e.strike), off = sampleOf(base + e.beat);
            if (!before && on < anchorSample) continue;  // never played (clipMidi)
            if (on < song && (off > song || heldThrough(e.event.channel, off))) return true;
        }
    }
    return false;
}

bool arrangementNoteSounding(const Node& n, std::int64_t song) {
    // Its events are on the node's timeline (timelineShift later), sorted
    // (at one frame: note-offs, then controls, then note-ons).
    const std::int64_t at = song + n.timelineShift;
    std::vector<std::pair<std::int32_t, std::int32_t>> open;  // (noteId, channel·128 + key)
    // What the track's instrument plays has a pedal of its own beside the takes that have
    // theirs (kChainsController): those come 16 channels later.
    std::vector<int> held;  // the channels of notes ended under the sustain pedal
    std::array<bool, 32> pedal{};
    const auto channelOf = [&](const host::Event& e) {
        const auto id = static_cast<std::size_t>(e.noteId);
        return (e.channel & 15) + (id < n.midiTakeSources.size() && n.midiTakeSources[id] ? 16 : 0);
    };
    for (const TimedEvent& t : n.events) {
        const host::Event& e = t.event;
        if (t.sample > at) break;
        int channel = 0;
        bool down = false;
        if (e.kind == host::Event::Kind::NoteOn) {
            if (t.sample >= at) break;  // one starting there is started there
            open.emplace_back(e.noteId, e.channel * 128 + e.key);
        } else if (e.kind == host::Event::Kind::NoteOff || e.kind == host::Event::Kind::NoteChoke) {
            const std::pair<std::int32_t, std::int32_t> key{e.noteId, e.channel * 128 + e.key};
            if (const auto it = std::find(open.begin(), open.end(), key); it != open.end()) {
                open.erase(it);
                // Ended while the pedal is down: it sounds on until the pedal
                // is let up (a choke ends it all the same).
                if (e.kind == host::Event::Kind::NoteOff && pedal[std::size_t(channelOf(e))])
                    held.push_back(channelOf(e));
            }
        } else if (sustainEvent(e, channel, down)) {
            if (e.noteId == kSendsController) channel += 16;
            if (down && t.sample < at) {
                pedal[std::size_t(channel)] = true;
            } else if (!down) {
                pedal[std::size_t(channel)] = false;
                std::erase(held, channel);
            }
        }
    }
    return !open.empty() || !held.empty();
}

void feedRateMidi(Plan& p, const Node& rack, NotesFeed& feed, std::int64_t pos,
                  std::uint32_t frames) SUPPLE_RT {
    const LaunchState& L = feed.launch;
    const ClipPlayer* pl = L.kind == LaunchState::Kind::Clip && L.player >= 0
                               ? &feed.players[static_cast<std::size_t>(L.player)]
                               : nullptr;
    const PlayrateTimeline& tl = *p.timelines[rack.live ? 1 : 0];
    const std::int64_t dev0 = pos - rack.timelineShift;
    const ClipWindow from = feed.launchFresh   ? ClipWindow::Anchor
                            : feed.chasing.due ? ClipWindow::Here
                                               : ClipWindow::After;
    feed.launchFresh = false;
    rateClipMidi(p, tl, pl, L, dev0, frames, tl.cycle(tl.phase(dev0)), from, feed.midiStage,
                 feed.chasing);
}

void feedClipMidi(Plan& p, const Node& rack, NotesFeed& feed, std::int64_t pos,
                  std::uint32_t frames) SUPPLE_RT {
    feed.clipEvents.clear();
    const LaunchState& L = feed.launch;
    const ClipPlayer* const pl = L.kind == LaunchState::Kind::Clip && L.player >= 0
                                     ? &feed.players[static_cast<std::size_t>(L.player)]
                                     : nullptr;
    const auto send = [&](const host::Event& e) SUPPLE_RT {
        if (feed.clipEvents.size() == feed.clipEvents.capacity()) return;  // never allocate here
        feed.clipEvents.push_back(e);
        feed.chasing.hear(e);
    };
    const std::int64_t song = songFrame(p, rack, pos);
    if (feed.chasing.due)
        startClip(p, pl, L, L.unanchored && !(pl && pl->once), double(song), double(song), 0,
                  feed.chasing, send);
    if (pl) clipMidi(p, *pl, L, song, frames, send);
}

ClipChainInput clipChainInput(const Node& n, int player) SUPPLE_RT {
    if (player < 0) return {};
    const ClipPlayer& pl = n.players[static_cast<std::size_t>(player)];
    const LaunchState& L = n.launch.now;
    // What it reads by the last switch, and then by each that has reached the node early.
    ClipChainInput in;
    bool current = L.plays(player);
    if (current)
        in = {.on = true,
              .anchorSample = L.anchorSample,
              .anchorBeat = L.anchorBeat,
              .unanchored = L.unanchored,
              .again = L.fadesOut(player)};
    else if (!pl.midi && L.fadesOut(player))
        in = {.on = true,
              .anchorSample = L.fadeAnchorSample,
              .anchorBeat = L.fadeAnchorBeat,
              .unanchored = L.fadeUnanchored,
              .until = leaving(n).end,
              .hold = L.fadeStart};
    const auto then = [&](const PendingSwitch& s) SUPPLE_RT {
        if (!s.on) return;
        const LaunchAction& a = s.action;
        if (a.kind == LaunchState::Kind::Clip && a.player == player) {
            // Coming in (or relaunched): from its new anchor.
            in = {.on = true,
                  .anchorSample = a.anchorSample,
                  .anchorBeat = a.anchorBeat,
                  .again = std::exchange(current, true)};
        } else if (std::exchange(current, false)) {
            // Going out: its notes end where the switch is heard; its audio reads
            // on through the switch's crossfade, as launchAudio's does, and on
            // the playrate path nothing past its end.
            if (pl.midi) {
                in = {};
            } else {
                in.until = outgoing(n, player, in.anchorSample, in.unanchored, a.anchorSample).end;
                in.hold = a.anchorSample;
            }
        }
    };
    then(n.launch.next);
    for (const PendingSwitch& s : n.launch.later) then(s);
    return in;
}

bool clipChainHeard(const Node& n, int player, double clock) SUPPLE_RT {
    const LaunchState& L = n.launch.now;
    if (player < 0) return false;
    if (L.plays(player)) return true;
    return L.fadesOut(player) && clock < double(leaving(n).end);
}

double launchWeight(const Node& n, int player, double clock) SUPPLE_RT {
    const LaunchState& L = n.launch.now;
    const std::int64_t F = n.launchFadeFrames;
    const bool fading = L.fade != LaunchState::Fade::None && clock < double(L.fadeStart + F);
    const double x = fading ? std::clamp((clock - double(L.fadeStart)) / double(F), 0.0, 1.0) : 1.0;
    double w = 0;
    // An instrument was silent before its clip: a fade would only dull its first attack. And a clip
    // that was launched again has one chain, whose input went to its start (TakeChain::inputSteps).
    if (L.plays(player) && (n.players[static_cast<std::size_t>(player)].midi || L.fadesOut(player)))
        return 1.0;
    // Coming in with a fade-in, or going out inside its fade-out, the clip's
    // own fade stands in for the switch's.
    if (L.plays(player)) w += incomingStandsIn(n) ? 1.0 : x;
    if (L.fadesOut(player)) w += leaving(n).weight(clock);
    return w;
}

void clipChainMidi(const Plan& p, const Node& n, TakeChain& tc, const ClipChainInput& in,
                   std::int64_t pos, std::int64_t lead, std::uint32_t frames, Stage& target,
                   ClipWindow from) SUPPLE_RT {
    const int player = tc.player;
    if (!in.on || player < 0) return;
    const ClipPlayer& pl = n.players[static_cast<std::size_t>(player)];
    LaunchState L = inputState(player, in, false);
    if (p.rateEnabled) {  // the input side, `lead` device frames ahead
        const PlayrateTimeline& tl = *p.timelines[n.live ? 1 : 0];
        rateClipMidi(p, tl, &pl, L, pos + lead - n.timelineShift, frames,
                     tl.cycle(tl.phase(pos - n.timelineShift)), from, target, tc.chasing);
        return;
    }
    // Where a pass of the loop begins at its input, what it holds ends (its compiled ids, resolved
    // by prepareNoteIds against what this block started), as a take chain's does
    // (unityTakeEvents). No block crosses it (untilPasses).
    std::int64_t song = 0;
    const LoopFold& fold = p.fold(n.live);
    const bool later = foldInput(fold, pos - n.timelineShift, lead, song);
    const bool begins = fold.begins(pos - n.timelineShift + lead);
    InputNotes held(target, tc.chasing);
    if (begins) held.endAll(0);
    L.unanchored = in.unanchored || later;
    const auto send = [&](const host::Event& e) SUPPLE_RT { held.add(e); };
    if (begins || from != ClipWindow::After)
        startClip(p, &pl, L, L.unanchored && !pl.once, double(song), double(song), 0, tc.chasing,
                  send);
    clipMidi(p, pl, L, song, frames, send);
}

bool clipChainTicks(const Plan& p, const Node& n, int player, double song,
                    std::int64_t& ticks) SUPPLE_RT {
    if (player < 0) return false;
    const LaunchState& L = n.launch.now;
    std::int64_t anchorSample = 0;
    double anchorBeat = 0;
    if (L.plays(player)) {
        anchorSample = L.anchorSample;
        anchorBeat = L.anchorBeat;
    } else if (L.fadesOut(player)) {
        anchorSample = L.fadeAnchorSample;
        anchorBeat = L.fadeAnchorBeat;
    } else {
        return false;
    }
    const ClipPlayer& pl = n.players[static_cast<std::size_t>(player)];
    if (!pl.midi) {  // the phase in its period, as playerFrame reads it
        if (pl.periodFrames <= 0) return false;
        const auto q = static_cast<std::int64_t>(std::floor(song - double(anchorSample)));
        ticks = (q % pl.periodFrames + pl.periodFrames) % pl.periodFrames;
        return true;
    }
    if (!(pl.periodBeats > 0)) return false;
    const time::TimeMap& tm = *p.timeMap;
    const std::int64_t origin = time::samplesAt(p.startSeconds, p.rate);
    const double beat = tm.beatAt((song + double(origin)) / p.rate);
    const double base =
        anchorBeat + std::floor((beat - anchorBeat) / pl.periodBeats) * pl.periodBeats;
    ticks = std::llround((beat - base) * kClipBeatTicks);
    return true;
}

double clipChainFade(const Node& n, int player, double song) SUPPLE_RT {
    if (player < 0) return 1.0;
    const ClipPlayer& pl = n.players[static_cast<std::size_t>(player)];
    if (!clipFades(pl) || pl.periodFrames <= 0) return 1.0;
    const LaunchState& L = n.launch.now;
    std::int64_t anchor = 0;
    if (L.plays(player))
        anchor = L.anchorSample;
    else if (L.fadesOut(player))
        anchor = L.fadeAnchorSample;
    else
        return 1.0;
    const auto q = static_cast<std::int64_t>(std::floor(song - double(anchor)));
    return clipFade(pl, song - double(anchor + passOf(pl, q) * pl.periodFrames));
}

bool clipLanePosition(const ClipLaneSource& c, std::uint32_t frame, std::int64_t& at) SUPPLE_RT {
    if (!c.in.on || c.player < 0) return false;
    const Node& n = *c.node;
    const ClipPlayer& pl = n.players[static_cast<std::size_t>(c.player)];
    const Plan& p = *c.plan;
    double song = 0;
    bool folded = false;
    if (p.rateEnabled) {
        // The song position its input reads, folded when that is a later loop
        // pass than the output's.
        const PlayrateTimeline& tl = *p.timelines[n.live ? 1 : 0];
        const std::int64_t device = c.pos + frame + c.ahead - n.timelineShift;
        song = tl.position(device);
        folded = tl.cycle(tl.phase(device)) > tl.cycle(tl.phase(c.pos + frame - n.timelineShift));
    } else {
        std::int64_t input = 0;
        folded = foldInput(p.fold(n.live), c.pos + frame - n.timelineShift, c.ahead, input);
        song = double(input);
    }
    const bool before = (c.in.unanchored || folded) && !pl.once;
    if (!pl.midi) {
        if (pl.periodFrames <= 0) return false;
        const auto q = static_cast<std::int64_t>(std::floor(song - double(c.in.anchorSample)));
        if (q < 0 && !before) return false;
        at = (q % pl.periodFrames + pl.periodFrames) % pl.periodFrames;
        return true;
    }
    if (!(pl.periodBeats > 0)) return false;
    const std::int64_t origin = time::samplesAt(p.startSeconds, p.rate);
    const double beat = p.timeMap->beatAt((song + double(origin)) / p.rate);
    if (beat < c.in.anchorBeat && !before) return false;
    const double base =
        c.in.anchorBeat + std::floor((beat - c.in.anchorBeat) / pl.periodBeats) * pl.periodBeats;
    at = std::llround((beat - base) * kClipBeatTicks);
    return true;
}

}  // namespace supple::engine::detail

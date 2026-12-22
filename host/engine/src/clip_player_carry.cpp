// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The readings of a launched audio clip across a plan swap: a converter's
// history carried to the new plan's node, and read on across a change of
// trajectory.
#include <atomic>
#include <cmath>
#include <limits>

#include "clip_launch.h"
#include "clip_player.h"
#include "plan.h"
#include "rate_sources.h"
#include "supple/dsp/dsp.h"

namespace supple::engine::detail {

namespace {

// `clip`'s player in `n`, a retiring one too; null when it has none.
const ClipPlayer* playerIn(const Node& n, Id clip) SUPPLE_RT {
    if (const int i = playerOf(n, clip); i >= 0) return &n.players[static_cast<std::size_t>(i)];
    for (const ClipPlayer& r : n.retiring)
        if (r.clip == clip) return &r;
    return nullptr;
}

// `from`'s reading handed to `to`, its state swapped (never freed here).
void handReading(PlayerReader& to, PlayerReader& from, const ClipPlayer* pl) SUPPLE_RT {
    to.state.swap(from.state);
    static_cast<PlayerReading&>(to) = from;
    to.player = pl;
}

}  // namespace

std::int64_t switchCycle(const Node& n, const PlayrateTimeline& timeline) SUPPLE_RT {
    // A switch on a plan without a playrate: its frame while the ring still
    // holds it, else 0 (too low a cycle only matters before the anchor in
    // the switch's own cycle, long past by then; too high silences later
    // cycles before the anchor).
    const NodeLaunch& L = n.launch;
    if (std::isnan(L.switchPhase))
        return L.switchAt != INT64_MIN && timeline.hasHistory(L.switchAt, L.switchAt)
                   ? timeline.cycle(timeline.phase(L.switchAt))
                   : 0;
    return timeline.cycle(L.switchPhase - timeline.origin());
}

namespace {

// The take chain of `n` for the same clip and take as `tc` in another plan's
// node, a clip launcher clip's with a player; null when it has none.
TakeChain* chainLike(Node& n, const TakeChain& tc) SUPPLE_RT {
    if (!tc.clipChain || tc.player < 0) return nullptr;
    for (TakeChain& c : n.takeChains)
        if (c.clipChain && c.player >= 0 && c.item == tc.item && c.take == tc.take) return &c;
    return nullptr;
}

// What a reader's reading does across a trajectory change at S
// (carryLaunchAcross): reads on past S, on the new trajectory from there;
// reads only the old trajectory (what goes out, or what a warm-up
// switching first replaces); or warms up for a switch after S.
enum class Across { On, Ends, Warms };

// The executor applies its own loop after adoption. If the playhead is
// past an active loop or either bound changed, fall back to a cold seek.
bool keepsFold(const LaunchSpare& s, const LoopRange& loop) SUPPLE_RT {
    if (!loop.active()) return !s.looping;
    return s.looping && double(loop.start) == s.loopStart && double(loop.end) == s.loopEnd;
}

// Only a logged launch with a known anchor is predicted. A miss leaves
// the cold reader intact, including its converter history. `loop`: the
// executor's (carryRateSources); without one nothing is taken.
bool takeSpare(Node& n, PlayerReader& r, const ClipPlayer& pl, std::int64_t anchor, bool unanchored,
               std::int64_t launchCycle, const PlayrateTimeline& timeline, std::int64_t q,
               const LoopRange* loop) SUPPLE_RT {
    if (!n.launchSpare || unanchored || !loop) return false;
    LaunchSpare& s = *n.launchSpare;
    if (s.player != &pl || s.timeline != &timeline || s.anchor != anchor ||
        s.launchCycle != launchCycle || s.startQuantum != q || s.looping != timeline.looping() ||
        (s.looping && (s.loopStart != timeline.loopStart() || s.loopEnd != timeline.loopEnd())) ||
        !keepsFold(s, *loop) || !r.state || !r.state->preserve)
        return false;
    const int latency = r.state->stretch->lookahead();
    if (s.state->stretch->lookahead() != latency ||
        s.primes != static_cast<std::uint32_t>((latency + kRateQuantum - 1) / kRateQuantum))
        return false;
    // As stretchSeekCycle leaves it, then stretchPrime.
    r.state.swap(s.state);
    r.player = &pl;
    r.anchor = anchor;
    r.unanchored = unanchored;
    r.startQuantum = q;
    r.launchCycle = launchCycle;
    r.primes = s.primes;
    r.credit = 0;
    s.player = nullptr;  // taken
    if (gMeasureLaunch.load(std::memory_order_relaxed))
        gLaunchSparesTaken.fetch_add(1, std::memory_order_relaxed);
    return true;
}

// `spare`: the executor's loop where the reading for the switch may be the
// node's spare (takeSpare), else null.
void carryAcross(const Plan& p, const Node& old, Node& n, PlayerReader& from, PlayerReader& to,
                 const ClipPlayer* read, Across role, std::int64_t warmSwitch,
                 const LoopRange* spare) SUPPLE_RT {
    const PlayrateTimeline& timeline = *p.timelines[n.live ? 1 : 0];
    const std::int64_t S = p.rateSwitchDevice;
    // A reader that plays only an earlier plan's reading holds none of
    // its own to hand on: rateSafeDevice keeps the next change from
    // being adopted until that reading is over (round 145 A1).
    if (!read || read->midi || from.player != read || !from.state ||
        (from.previousLive && from.previousOnly) || !to.state || !to.previous)
        return;
    const ClipPlayer* pl = playerIn(n, read->clip);
    if (!pl) return;
    const bool stretched = to.state->preserve;
    if (role == Across::Warms) {
        // It switches after the change: its warm-up starts again on the
        // new trajectory, primed as far as it had come.
        if (stretched && from.state->preserve && from.startQuantum != INT64_MIN) {
            stretchSeek(to, *pl, from.anchor, false, timeline, quantumAt(p, warmSwitch),
                        warmSwitch);
            stretchPrime(to, timeline, from.primes);
            to.credit = from.credit;
        }
        return;
    }
    const bool reading = from.state->preserve ? from.startQuantum != INT64_MIN : true;
    if (!reading) return;
    handReading(*to.previous, from, pl);
    to.previousLive = true;
    to.previousOnly = role == Across::Ends;
    if (to.previousOnly) return;
    if (stretched) {
        // Seeked here for output from the switch; primed at its first
        // use, a warm-up's primes at most (stretchQuantum).
        // Its loop cycle: the reading's own, or a tape reader's switch's
        // (a tape reader keeps none: round 152 F2). A switch whose block
        // has not run yet starts cold there instead (stretchQuantum).
        // (Unreached as far as known: executors adopt at the top of a
        // slice and apply its launches after. Were it reached, a plain
        // cold start there, as stretchSeek gives a block later.)
        const bool tape = !to.previous->state->preserve;
        if (tape && old.launch.switchPending) {
            to.previousLive = false;
            return;
        }
        // Primed already where the control thread predicted this reading
        // exactly (primeLaunchSpare), so the switch's callback need not.
        const std::int64_t cycle = tape ? switchCycle(old, timeline) : to.previous->launchCycle;
        if (!takeSpare(n, to, *pl, to.previous->anchor, to.previous->unanchored, cycle, timeline,
                       quantumAt(p, S), spare))
            stretchSeekCycle(to, *pl, to.previous->anchor, to.previous->unanchored, cycle, timeline,
                             quantumAt(p, S));
        to.previousLive = true;
    } else {
        to.player = pl;
        to.anchor = to.previous->anchor;
        to.unanchored = to.previous->unanchored;
        to.until = to.previous->until;
        to.hold = to.previous->hold;
    }
}

}  // namespace

void carryLaunchAcross(const Plan& p, Node& old, Node& n, const LoopRange* loop) SUPPLE_RT {
    const std::int64_t S = p.rateSwitchDevice;
    if (S == INT64_MIN || !p.previousTimelines[n.live ? 1 : 0]) return;
    const LaunchState& L = old.launch.now;
    // The warm-up under way in the previous plan, and its switch's frame.
    const LaunchAction& w = old.launch.warm.action;
    const bool warming = old.launch.warm.on && w.kind == LaunchState::Kind::Clip && w.player >= 0;
    const std::int64_t warmSwitch =
        warming ? warmSwitchDevice(p, old) : std::numeric_limits<std::int64_t>::max();
    const bool warmFirst = warming && warmSwitch <= S;  // what reads at S is that launch
    // The reading each reader holds in the previous plan: 0 what plays, 1
    // what goes out, 2 the warm-up.
    const ClipPlayer* reads[3] = {nullptr, nullptr, nullptr};
    if (L.kind == LaunchState::Kind::Clip && L.player >= 0)
        reads[0] = &old.players[static_cast<std::size_t>(L.player)];
    if (L.fade == LaunchState::Fade::Player)
        reads[1] = &old.players[static_cast<std::size_t>(L.fadePlayer)];
    else if (L.fade == LaunchState::Fade::Retiring &&
             static_cast<std::size_t>(L.fadePlayer) < old.retiring.size())
        reads[1] = &old.retiring[static_cast<std::size_t>(L.fadePlayer)];
    if (warming) reads[2] = &old.players[static_cast<std::size_t>(w.player)];
    const Across roles[3] = {warmFirst ? Across::Ends : Across::On, Across::Ends,
                             warmFirst ? Across::On : Across::Warms};
    // The spare was predicted for the clip playing on (primeLaunchSpare): not
    // for a switch applied and not yet played, nor a warm-up reading at S.
    const LoopRange* const spare = !old.launch.switchPending && !warmFirst ? loop : nullptr;
    for (std::size_t k = 0; k < 3; ++k)
        carryAcross(p, old, n, old.launchReaders[k], n.launchReaders[k], reads[k], roles[k],
                    warmSwitch, spare);
    // A take chain's two readers (ADR-0097, revised 2026-11-29), each by
    // the reading it holds: the input swaps them where it takes a warmed
    // launch (clipChainAudio), so either may hold the warm-up.
    for (TakeChain& from : old.takeChains) {
        TakeChain* to = chainLike(n, from);
        if (!to) continue;
        const ClipPlayer* pl = &old.players[static_cast<std::size_t>(from.player)];
        for (PlayerReader* r : {&from.clipReader, &from.clipWarm}) {
            PlayerReader& into = r == &from.clipReader ? to->clipReader : to->clipWarm;
            if (r->player != pl) continue;
            if (warming && w.player == from.player && r->anchor == w.anchorSample &&
                r->startQuantum == quantumAt(p, warmSwitch))
                carryAcross(p, old, n, *r, into, pl, warmFirst ? Across::On : Across::Warms,
                            warmSwitch, spare);
            else if (L.plays(from.player) && r->anchor == L.anchorSample)
                carryAcross(p, old, n, *r, into, pl, warmFirst ? Across::Ends : Across::On,
                            warmSwitch, spare);
            else if (L.fadesOut(from.player) && r->anchor == L.fadeAnchorSample)
                carryAcross(p, old, n, *r, into, pl, Across::Ends, warmSwitch, spare);
        }
    }
}

void primeLaunchSpare(const Plan& p, Node& n, const LaunchLogEntry& playing) {
    if (p.rateSwitchDevice == INT64_MIN) return;
    const int index = playerOf(n, playing.clip);
    if (index < 0) return;
    const ClipPlayer& pl = n.players[static_cast<std::size_t>(index)];
    // Only what playerRate reads at all.
    if (pl.midi || pl.muted || !pl.audio.data || pl.audio.data->channels.empty() ||
        pl.periodFrames <= 0)
        return;
    const PlayrateTimeline& timeline = *p.timelines[n.live ? 1 : 0];
    const std::int64_t q = quantumAt(p, p.rateSwitchDevice);
    // A converter as the plan's readers have (makeReader), unused.
    PlayerReader r;
    r.state = std::make_unique<RateClipState>(2, p.rate, true);
    const int latency = r.state->stretch->lookahead();
    const int quanta = (latency + kRateQuantum - 1) / kRateQuantum;
    // Its seek's frame and its last prime's: prepared by configureRateTransition
    // (rateReserve), so fixed. Executors only append past the frontier, and a
    // scalar edit lands past every frame advanced without it
    // (ScalarPublication); only another preparation of the plan rewrites them.
    if (!timeline.holds(q - (quanta * kRateQuantum - latency)) || !timeline.holds(q + latency) ||
        q + latency >= timeline.frontier())
        return;
    // FTZ/DAZ, as processNode primes it at its first use (ADR-0025).
    dsp::DenormalGuard denormals;
    // Unanchored only after a relocation (a new epoch) or a cold start; its
    // loop cycle the switch's, on the unwrapped count (LaunchLogEntry::songFrame).
    stretchSeekCycle(r, pl, playing.anchorSample, false, timeline.cycle(double(playing.songFrame)),
                     timeline, q);
    if (!stretchPrime(r, timeline, UINT32_MAX) || r.state->failed) return;
    n.launchSpare = std::make_unique<LaunchSpare>();
    LaunchSpare& s = *n.launchSpare;
    s.state = std::move(r.state);
    s.timeline = &timeline;
    s.anchor = r.anchor;
    s.startQuantum = r.startQuantum;
    s.launchCycle = r.launchCycle;
    s.primes = r.primes;
    s.looping = timeline.looping();
    s.loopStart = timeline.loopStart();
    s.loopEnd = timeline.loopEnd();
    s.player = &pl;
}

namespace {

// One reader's stretch converter carried to the new plan's node with its
// reading (carryLaunchReaders), its players found there by clip.
void carryReader(Node& n, PlayerReader& to, PlayerReader& from) SUPPLE_RT {
    // Only a stretch converter has history to carry.
    if (!to.state || !from.state || !to.state->preserve || !from.state->preserve) return;
    to.state.swap(from.state);
    // A previous plan's reading still heard (S3 step D4) goes along.
    to.previous.swap(from.previous);
    to.previousLive = from.previousLive;
    to.previousOnly = from.previousOnly;
    if (to.previous && to.previous->player)
        to.previous->player = playerIn(n, to.previous->player->clip);
    static_cast<PlayerReading&>(to) = from;
    // Its player in the new plan, by clip (a retiring one too).
    to.player = from.player ? playerIn(n, from.player->clip) : nullptr;
}

}  // namespace

void carryLaunchReaders(Node& old, Node& n) SUPPLE_RT {
    for (std::size_t k = 0; k < n.launchReaders.size(); ++k)
        carryReader(n, n.launchReaders[k], old.launchReaders[k]);
    // A take chain's input and warm-up (ADR-0097, revised 2026-11-29), by
    // its clip and take.
    for (TakeChain& from : old.takeChains)
        if (TakeChain* to = chainLike(n, from)) {
            carryReader(n, to->clipReader, from.clipReader);
            carryReader(n, to->clipWarm, from.clipWarm);
        }
}

}  // namespace supple::engine::detail

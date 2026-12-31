// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The readings of a launched audio clip across a plan swap: a converter's
// history carried to the new plan's node, and read on across a change of
// trajectory.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>

#include "launcher/clip_launch.h"
#include "launcher/clip_player.h"
#include "playback/plan.h"
#include "playrate/rate_sources.h"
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

// Calls f(to, from, player) for the readers of each take chain of a clip that `n` has as the node
// before it did (Node::was). `from`: the one in the same place there, `player`: its clip's.
template <class F>
void eachChainReader(Node& n, F&& f) SUPPLE_RT {
    for (TakeChain& tc : n.takeChains) {
        if (!tc.was || !tc.clipChain || !tc.was->clipChain || tc.player < 0 || tc.was->player < 0)
            continue;
        f(tc.clipReader, tc.was->clipReader, tc.was->player);
        f(tc.clipWarm, tc.was->clipWarm, tc.was->player);
    }
}
// Calls f(to, from) for all of its readers.
template <class F>
void eachReader(Node& n, F&& f) SUPPLE_RT {
    for (std::size_t k = 0; k < n.launchReaders.size(); ++k)
        f(n.launchReaders[k], n.was->launchReaders[k]);
    eachChainReader(n, [&](PlayerReader& to, PlayerReader& from, int) SUPPLE_RT { f(to, from); });
}

// The executor applies its own loop after adoption. If the playhead is
// past an active loop or either bound changed, fall back to a cold seek.
bool keepsFold(const LaunchSpare& s, const LoopRange& loop) SUPPLE_RT {
    if (!loop.active()) return !s.looping;
    return s.looping && double(loop.start) == s.loopStart && double(loop.end) == s.loopEnd;
}

// As the public one, from this spare.
bool takeSpare(LaunchSpare& s, PlayerReader& r, const ClipPlayer& pl, std::int64_t anchor,
               bool unanchored, std::int64_t launchCycle, const PlayrateTimeline& timeline,
               std::int64_t q) SUPPLE_RT {
    // (An unanchored reading plays in every cycle: PlayerSource.)
    if (s.player != &pl || s.timeline != &timeline || s.anchor != anchor ||
        s.unanchored != unanchored || (!unanchored && s.launchCycle != launchCycle) ||
        s.startQuantum != q || s.looping != timeline.looping() ||
        (s.looping && (s.loopStart != timeline.loopStart() || s.loopEnd != timeline.loopEnd())) ||
        !r.state || !r.state->preserve || r.state->channels() != s.state->channels())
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

// `from`'s reading in `to`, as it was decided. `spare`: the executor's loop where the reading for
// the switch may be the node's spare, else null.
void carryAcross(const Plan& p, Node& n, PlayerReader& to, PlayerReader& from,
                 const LoopRange* spare) SUPPLE_RT {
    using Goes = PlayerReader::Goes;
    if (to.goes == Goes::No) return;
    const PlayrateTimeline& timeline = *p.timelines[n.live ? 1 : 0];
    const std::int64_t S = p.rateSwitchDevice;
    const Node& old = *n.was;
    const ClipPlayer* const pl = playerIn(n, from.player->clip);
    if (to.goes == Goes::Warms) {
        // It switches after the change: its warm-up starts again on the
        // new trajectory, primed as far as it had come.
        const std::int64_t warmSwitch = n.reads.warmSwitch;
        stretchSeek(to, *pl, from.anchor, false, timeline, quantumAt(p, warmSwitch), warmSwitch,
                    p.diskMiss);
        stretchPrime(to, timeline, from.primes, p.diskMiss);
        to.credit = from.credit;
        return;
    }
    handReading(*to.previous, from, pl);
    to.previousLive = true;
    to.previousOnly = to.goes == Goes::Ends;
    if (to.previousOnly) return;
    if (to.state->preserve) {
        // Seeked here for output from the switch; primed at its first use, a
        // warm-up's primes at most (stretchQuantum). Its loop cycle: the
        // reading's own, or a tape reader's switch's (a tape reader keeps
        // none). A switch whose block has not run yet starts cold there
        // instead (stretchQuantum).
        const bool tape = !to.previous->state->preserve;
        if (tape && old.launch.switchPending) {
            to.previousLive = false;
            return;
        }
        // Primed already where the control thread predicted this reading
        // exactly (primeLaunchSpare), so the switch's callback need not.
        const std::int64_t cycle = tape ? switchCycle(old, timeline) : to.previous->launchCycle;
        const bool predicted = spare && n.launchSpares[0] && keepsFold(*n.launchSpares[0], *spare);
        if (!predicted || !takeSpare(n.launchSpares, to, *pl, to.previous->anchor,
                                     to.previous->unanchored, cycle, timeline, quantumAt(p, S)))
            stretchSeekCycle(to, *pl, to.previous->anchor, to.previous->unanchored, cycle, timeline,
                             quantumAt(p, S), p.diskMiss);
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

bool takeSpare(const LaunchSpares& spares, PlayerReader& r, const ClipPlayer& pl,
               std::int64_t anchor, bool unanchored, std::int64_t launchCycle,
               const PlayrateTimeline& timeline, std::int64_t q) SUPPLE_RT {
    return std::any_of(spares.begin(), spares.end(), [&](const auto& spare) SUPPLE_RT {
        return spare && takeSpare(*spare, r, pl, anchor, unanchored, launchCycle, timeline, q);
    });
}

namespace {

// What a reading of `player` does in `to` that `from` holds, if it does: `goes` across the change
// of trajectory. A reader that plays only an earlier plan's reading holds none of its own to hand
// on: rateSafeDevice keeps the next change from being adopted until that reading is over.
PlayerReader::Goes goesAcross(const Node& n, const PlayerReader& to, const PlayerReader& from,
                              const ClipPlayer* player, PlayerReader::Goes goes) SUPPLE_RT {
    using Goes = PlayerReader::Goes;
    if (!player || player->midi || from.player != player || !from.state ||
        (from.previousLive && from.previousOnly) || !to.state || !to.previous ||
        !playerIn(n, player->clip))
        return Goes::No;
    const bool reading = !from.state->preserve || from.startQuantum != INT64_MIN;
    // (Only one that keeps the pitch warms up.)
    return reading && (goes != Goes::Warms || (from.state->preserve && to.state->preserve))
               ? goes
               : Goes::No;
}

void decideAcross(const Plan& p, Node& n) SUPPLE_RT {
    using Goes = PlayerReader::Goes;
    const std::int64_t S = p.rateSwitchDevice;
    if (S == INT64_MIN || !p.previousTimelines[n.live ? 1 : 0]) return;
    const Node& old = *n.was;
    const LaunchState& L = old.launch.now;
    // The warm-up under way in the previous plan, and its switch's frame.
    const LaunchAction& w = old.launch.warm.action;
    const bool warming = old.launch.warm.on && w.kind == LaunchState::Kind::Clip && w.player >= 0;
    if (warming) n.reads.warmSwitch = warmSwitchDevice(p, old);
    const bool warmFirst = n.reads.warmSwitch <= S;  // what reads at S is that launch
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
    const Goes plays = warmFirst ? Goes::Ends : Goes::On,
               warms = warmFirst ? Goes::On : Goes::Warms;
    const Goes goes[3] = {plays, Goes::Ends, warms};
    for (std::size_t k = 0; k < 3; ++k)
        n.launchReaders[k].goes =
            goesAcross(n, n.launchReaders[k], old.launchReaders[k], reads[k], goes[k]);
    // A take chain's two readers (ADR-0097), each by the reading it holds:
    // the input swaps them where it takes a warmed launch (clipChainAudio),
    // so either may hold the warm-up.
    eachChainReader(n, [&](PlayerReader& to, const PlayerReader& from, int player) SUPPLE_RT {
        Goes role = Goes::No;
        if (warming && w.player == player && from.anchor == w.anchorSample &&
            from.startQuantum == quantumAt(p, n.reads.warmSwitch))
            role = warms;
        else if (L.plays(player) && from.anchor == L.anchorSample)
            role = plays;
        else if (L.fadesOut(player) && from.anchor == L.fadeAnchorSample)
            role = Goes::Ends;
        to.goes = goesAcross(n, to, from, &old.players[static_cast<std::size_t>(player)], role);
    });
}

}  // namespace

void decideLaunchReaders(const Plan& p, Node& n) SUPPLE_RT {
    using Goes = PlayerReader::Goes;
    eachReader(n, [&](PlayerReader& to, const PlayerReader& from) SUPPLE_RT {
        // Only a stretch converter has history to carry.
        const bool goesOn = !p.rateControlsChanged && to.state && from.state &&
                            to.state->preserve && from.state->preserve &&
                            to.state->channels() == from.state->channels();
        to.goes = goesOn ? Goes::On : Goes::No;
    });
    if (p.rateControlsChanged) decideAcross(p, n);
}

void carryLaunchAcross(const Plan& p, Node& n, const LoopRange* loop) SUPPLE_RT {
    // The spare was predicted for the clip playing on (primeLaunchSpare): not
    // for a switch applied and not yet played, nor a warm-up reading at S.
    const LoopRange* const spare =
        !n.was->launch.switchPending && n.reads.warmSwitch > p.rateSwitchDevice ? loop : nullptr;
    eachReader(n, [&](PlayerReader& to, PlayerReader& from)
                      SUPPLE_RT { carryAcross(p, n, to, from, spare); });
}

namespace {

// The player of `clip` in `n`, where playerRate reads it at all; else null.
const ClipPlayer* readPlayer(const Node& n, Id clip) {
    const int index = playerOf(n, clip);
    if (index < 0) return nullptr;
    const ClipPlayer& pl = n.players[static_cast<std::size_t>(index)];
    if (pl.midi || pl.muted || !pl.audio.data || pl.audio.data->empty() || pl.periodFrames <= 0)
        return nullptr;
    return &pl;
}

void primeSpare(const Plan& p, const Node& n, std::unique_ptr<LaunchSpare>& spare,
                const ClipPlayer& pl, std::int64_t anchor, bool unanchored,
                std::int64_t launchCycle, std::int64_t q) {
    const PlayrateTimeline& timeline = *p.timelines[n.live ? 1 : 0];
    // A converter as the plan's readers have (makeReader), unused.
    PlayerReader r;
    r.state = std::make_unique<RateClipState>(pl.chain >= 0 ? chainChannels(pl) : 2, p.rate, true);
    const int latency = r.state->stretch->lookahead();
    const int quanta = (latency + kRateQuantum - 1) / kRateQuantum;
    // Its seek's frame and its last prime's: prepared with the plan's sources
    // (rateReserve), so fixed. Executors only append past the frontier, and a
    // scalar edit lands past every frame advanced without it
    // (ScalarPublication); only another preparation of the plan rewrites them.
    if (!timeline.holds(q - (quanta * kRateQuantum - latency)) || !timeline.holds(q + latency) ||
        q + latency >= timeline.frontier())
        return;
    // FTZ/DAZ, as processNode primes it at its first use (ADR-0012).
    dsp::DenormalGuard denormals;
    const ReadSection reading(p.streams.reader.get());
    stretchSeekCycle(r, pl, anchor, unanchored, launchCycle, timeline, q, Miss::Wait);
    if (!stretchPrime(r, timeline, UINT32_MAX, Miss::Wait) || r.state->failed) return;
    spare = std::make_unique<LaunchSpare>();
    LaunchSpare& s = *spare;
    s.state = std::move(r.state);
    s.timeline = &timeline;
    s.anchor = r.anchor;
    s.unanchored = r.unanchored;
    s.startQuantum = r.startQuantum;
    s.launchCycle = r.launchCycle;
    s.primes = r.primes;
    s.looping = timeline.looping();
    s.loopStart = timeline.loopStart();
    s.loopEnd = timeline.loopEnd();
    s.player = &pl;
}

}  // namespace

void primeLaunchSpare(const Plan& p, Node& n, const LaunchLogEntry& playing, bool relocated) {
    if (p.rateSwitchDevice == INT64_MIN) return;
    // Its loop cycle the switch's, on the unwrapped count
    // (LaunchLogEntry::songFrame).
    if (const ClipPlayer* pl = readPlayer(n, playing.clip))
        primeSpare(p, n, n.launchSpares[0], *pl, playing.anchorSample, relocated,
                   p.timelines[n.live ? 1 : 0]->cycle(double(playing.songFrame)),
                   quantumAt(p, p.rateSwitchDevice));
}

void primeStartSpare(const Plan& p, Node& n, Id clip, std::int64_t anchor, StartsAs as,
                     std::int64_t device) {
    const ClipPlayer* pl = readPlayer(n, clip);
    if (!pl) return;
    // The node's first frame, by a take chain its lead ahead.
    const std::int64_t reads = device - n.timelineShift + (pl->chain >= 0 ? n.launchLead : 0);
    // A launch at the start is fed from its switch, the start's own frame, but
    // not from further behind than its reading catches up.
    const bool launched =
        as == StartsAs::Launched && quantumAt(p, reads) - quantumAt(p, device) < kStretchCatchUp;
    const std::int64_t first = launched ? device : reads;
    // The relocation loses its anchor.
    const bool unanchored = as != StartsAs::Launched;
    const PlayrateTimeline& timeline = *p.timelines[n.live ? 1 : 0];
    const std::int64_t q = quantumAt(p, first);
    if (!timeline.holds(first) || !timeline.holds(q)) return;
    primeSpare(p, n, n.launchSpares[as == StartsAs::Ending ? 1 : 0], *pl, anchor, unanchored,
               timeline.cycle(timeline.phase(launched ? first : q)), q);
}

void carryLaunchReaders(Node& n) SUPPLE_RT {
    eachReader(n, [&](PlayerReader& to, PlayerReader& from) SUPPLE_RT {
        if (to.goes != PlayerReader::Goes::On) return;
        to.state.swap(from.state);
        // A previous plan's reading still heard goes along.
        to.previous.swap(from.previous);
        to.previousLive = from.previousLive;
        to.previousOnly = from.previousOnly;
        if (to.previous && to.previous->player)
            to.previous->player = playerIn(n, to.previous->player->clip);
        static_cast<PlayerReading&>(to) = from;
        // Its player in the new plan, by clip (a retiring one too).
        to.player = from.player ? playerIn(n, from.player->clip) : nullptr;
    });
}

}  // namespace supple::engine::detail

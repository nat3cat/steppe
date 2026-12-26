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

// `spare`: the executor's loop where the reading for the switch may be the
// node's spare, else null.
void carryAcross(const Plan& p, const Node& old, Node& n, PlayerReader& from, PlayerReader& to,
                 const ClipPlayer* read, Across role, std::int64_t warmSwitch,
                 const LoopRange* spare) SUPPLE_RT {
    const PlayrateTimeline& timeline = *p.timelines[n.live ? 1 : 0];
    const std::int64_t S = p.rateSwitchDevice;
    // A reader that plays only an earlier plan's reading holds none of its
    // own to hand on: rateSafeDevice keeps the next change from being adopted
    // until that reading is over.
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
            stretchSeek(to, *pl, from.anchor, false, timeline, quantumAt(p, warmSwitch), warmSwitch,
                        p.diskMiss);
            stretchPrime(to, timeline, from.primes, p.diskMiss);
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
    // A take chain's two readers (ADR-0097), each by the reading it holds:
    // the input swaps them where it takes a warmed launch (clipChainAudio),
    // so either may hold the warm-up.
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
    // The relocation loses its anchor, but what a launch ends is read by it
    // again from there (launchAudio): at once, unless the shift comes before.
    const bool unanchored =
        as == StartsAs::Going || (as == StartsAs::Ending && n.timelineShift > 0);
    const PlayrateTimeline& timeline = *p.timelines[n.live ? 1 : 0];
    const std::int64_t q = quantumAt(p, first);
    if (!timeline.holds(first) || !timeline.holds(q)) return;
    primeSpare(p, n, n.launchSpares[as == StartsAs::Ending ? 1 : 0], *pl, anchor, unanchored,
               timeline.cycle(timeline.phase(launched ? first : q)), q);
}

namespace {

// One reader's stretch converter carried to the new plan's node with its
// reading (carryLaunchReaders), its players found there by clip.
void carryReader(Node& n, PlayerReader& to, PlayerReader& from) SUPPLE_RT {
    // Only a stretch converter has history to carry.
    if (!to.state || !from.state || !to.state->preserve || !from.state->preserve ||
        to.state->channels() != from.state->channels())
        return;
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
}

}  // namespace

void carryLaunchReaders(Node& old, Node& n) SUPPLE_RT {
    for (std::size_t k = 0; k < n.launchReaders.size(); ++k)
        carryReader(n, n.launchReaders[k], old.launchReaders[k]);
    // A take chain's input and warm-up, by its clip and take.
    for (TakeChain& from : old.takeChains)
        if (TakeChain* to = chainLike(n, from)) {
            carryReader(n, to->clipReader, from.clipReader);
            carryReader(n, to->clipWarm, from.clipWarm);
        }
}

}  // namespace supple::engine::detail

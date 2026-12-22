// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A launched clip's audio (ADR-0097): the player's samples at the song
// position, through a tape or stretch converter on a playrate plan, and the
// crossfade at a switch.
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cmath>

#include "clip_launch.h"
#include "clip_player.h"
#include "plan.h"
#include "rate_sources.h"

namespace supple::engine::detail {

namespace {

// The pass a periodItems clip going out reads on in from `hold`, the
// switch's song sample: the one it was in there, so a wrap inside the
// fade-out does not jump to the period's start, as its committed piece
// reads on past the period's end (review round 113).
std::int64_t heldPass(const ClipPlayer& pl, std::int64_t anchor, std::int64_t hold) SUPPLE_RT {
    if (!pl.periodItems || hold == INT64_MAX) return INT64_MIN;
    // A clip with fades switched exactly on a pass's end has begun its next
    // pass: its committed piece is that pass's, the crossfade long, with its
    // own fade-in and the switch's fade-out (S3 step C, Q4, accepted test).
    const std::int64_t q = hold - anchor;
    if (clipFades(pl) && q > 0 && q % pl.periodFrames == 0) return passOf(pl, q);
    return passOf(pl, q - 1);
}

}  // namespace

// Q4 rule 3 (S3 step C): an audio clip with a fade-in coming in takes no
// switch fade-in. Every launch starts it at its pass's start, so its own
// fade-in shapes it from the switch.
bool incomingStandsIn(const Node& n) SUPPLE_RT {
    const LaunchState& L = n.launch.now;
    if (L.kind != LaunchState::Kind::Clip || L.player < 0) return false;
    const ClipPlayer& pl = n.players[static_cast<std::size_t>(L.player)];
    return !pl.midi && pl.audio.fadeIn > 0;
}

// Q4 rule 4: the song sample where `player`, anchored at `anchor`, going out
// at a switch on song sample `start`, ends. Where the switch's crossfade
// would reach that pass's fade-out (P - Lout - F < phase < P, phase not 0:
// on a pass's end it has begun the next pass) it plays on at weight 1, under
// its own fade-out, to the pass's end and reads nothing after it; else the
// switch's crossfade ends it. The region reaches F before the fade-out
// (review round 135, H1): a switch quantized to the fade-out's start lands a
// sample either side of it as the tempo rounds, and it must play its fade
// out either way, which no 5 ms fade on top of it could be committed as.
std::int64_t outgoingEnd(const Node& n, int player, std::int64_t anchor,
                         std::int64_t start) SUPPLE_RT {
    const std::int64_t crossfade = start + n.launchFadeFrames;
    if (player < 0 || start == kFadeAtNext) return crossfade;
    const ClipPlayer& pl = n.players[static_cast<std::size_t>(player)];
    if (pl.midi || pl.audio.fadeOut <= 0 || pl.periodFrames <= 0) return crossfade;
    const std::int64_t q = start - anchor;
    if (q <= 0) return crossfade;
    const std::int64_t phase = q - passOf(pl, q) * pl.periodFrames;
    if (phase == 0 || phase + n.launchFadeFrames <= pl.periodFrames - pl.audio.fadeOut)
        return crossfade;
    return start + (pl.periodFrames - phase);
}

namespace {

// An audio player's sample at song sample `t`, anchored at `anchor`, scaled
// by `weight`, added into `into` at frame i. Before the anchor it is silent
// unless `unanchored` (a wrap or relocation since its launch) lets a loop
// clip play there by its phase. `raw`: without the clip's gain and pan (a
// clip chain's input; they apply after the chain).
void playerFrame(const ClipPlayer& pl, std::int64_t anchor, bool unanchored, std::int64_t t,
                 double weight, Stereo& into, std::uint32_t i, bool raw = false,
                 std::int64_t hold = INT64_MAX) SUPPLE_RT {
    const Clip& c = pl.audio;
    if (!c.data || pl.muted || pl.periodFrames <= 0 || weight == 0.0) return;
    const std::int64_t q = t - anchor;
    if ((q < 0 && (pl.once || !unanchored)) || (pl.once && q >= pl.periodFrames)) return;
    const std::int64_t held = t >= hold ? heldPass(pl, anchor, hold) : INT64_MIN;
    const std::int64_t phase = held != INT64_MIN
                                   ? q - held * pl.periodFrames
                                   : (q % pl.periodFrames + pl.periodFrames) % pl.periodFrames;
    const std::int64_t content = pl.loopOn ? pl.loopStartFrames + phase % pl.loopFrames : phase;
    const auto& ch = c.data->channels;
    const auto frames = static_cast<std::int64_t>(c.data->frames());
    const std::int64_t f = c.offset + content;
    if (ch.empty() || f < 0 || f >= frames) return;
    const auto fi = static_cast<std::size_t>(f);
    const std::size_t right = ch.size() > 1 ? 1 : 0;
    float l = ch[0][fi], r = ch[right][fi];
    // Its own fades by the phase (S3 step C); a clip chain's apply after it.
    if (!raw && clipFades(pl)) weight *= clipFade(pl, double(phase));
    switch (c.mode) {
        case model::ChannelMode::Normal:
            break;
        case model::ChannelMode::ReverseStereo:
            std::swap(l, r);
            break;
        case model::ChannelMode::MonoMix:
            l = r = 0.5f * (l + r);
            break;
        case model::ChannelMode::Left:
            r = l;
            break;
        case model::ChannelMode::Right:
            l = r;
            break;
    }
    into.l[i] += static_cast<float>(static_cast<double>(l) * (raw ? 1.0 : c.gainL) * weight);
    into.r[i] += static_cast<float>(static_cast<double>(r) * (raw ? 1.0 : c.gainR) * weight);
}

// --- The playrate path (S3) ---

// What a launched audio clip's tape converter reads. Its frames are
// unwrapped song samples (the rate timeline's phase): each folds over the
// transport loop as the song does, then maps to the clip by playerFrame's
// rule from `anchor`. Before the anchor it is silent unless `unanchored`,
// or folded into a later loop pass than the output's (`pass`), as a clip
// chain's input reading ahead of a wrap is (foldInput).
struct PlayerSource {
    const ClipPlayer& pl;
    const PlayrateTimeline& timeline;
    std::int64_t anchor, pass;
    bool unanchored;
    // A periodItems clip's period read alone (others outside it are silent,
    // as outside its committed item); INT64_MIN: every period.
    std::int64_t period = INT64_MIN;
    // Going out: silent from this song sample, the switch's crossfade end,
    // where the committed piece ends (S3 B).
    std::int64_t until = INT64_MAX;
    // Going out: from this song sample (the switch's) a periodItems clip
    // reads on in the pass it was in (`held`, heldPass).
    std::int64_t hold = INT64_MAX, held = INT64_MIN;
    float sample(std::size_t channel, std::int64_t f) const SUPPLE_RT {
        const double song = double(f);
        const std::int64_t s =
            f + static_cast<std::int64_t>(std::llround(timeline.wrapped(song) - song));
        const bool anywhere = unanchored || timeline.cycle(song) > pass;
        const std::int64_t q = s - anchor;
        if ((q < 0 && (pl.once || !anywhere)) || (pl.once && q >= pl.periodFrames)) return 0;
        const std::int64_t k = held != INT64_MIN && s >= hold ? held : periodOf(q);
        if (period != INT64_MIN && k != period) return 0;
        if (s >= until) return 0;
        const std::int64_t phase = q - k * pl.periodFrames;
        const std::int64_t content = pl.loopOn ? pl.loopStartFrames + phase % pl.loopFrames : phase;
        const auto& ch = pl.audio.data->channels;
        const auto& data = ch[channel > 0 && ch.size() > 1 ? 1 : 0];
        const std::int64_t frame = pl.audio.offset + content;
        if (frame < 0 || frame >= static_cast<std::int64_t>(data.size())) return 0;
        return data[static_cast<std::size_t>(frame)];
    }
    // Which period song frame `q` from the anchor falls in.
    std::int64_t periodOf(std::int64_t q) const SUPPLE_RT { return passOf(pl, q); }
    static const float* read(const void* context, std::size_t channel, std::int64_t first,
                             std::span<float> scratch) noexcept {
        const auto& self = *static_cast<const PlayerSource*>(context);
        for (std::size_t i = 0; i < scratch.size(); ++i)
            scratch[i] = self.sample(channel, first + static_cast<std::int64_t>(i));
        return scratch.data();
    }
};

// The player's output in rate quantum `q` (device frames of `timeline`),
// converted once per quantum and reading.
const RateClipState& playerQuantum(PlayerReader& r, const ClipPlayer& pl, std::int64_t anchor,
                                   bool unanchored, std::int64_t pass,
                                   const PlayrateTimeline& timeline, std::int64_t q,
                                   std::int64_t until, std::int64_t hold) SUPPLE_RT {
    RateClipState& st = *r.state;
    if (st.quantum == q && r.player == &pl && r.anchor == anchor && r.unanchored == unanchored &&
        r.pass == pass && r.until == until && r.hold == hold)
        return st;
    r.player = &pl;
    r.anchor = anchor;
    r.unanchored = unanchored;
    r.pass = pass;
    r.until = until;
    r.hold = hold;
    PlayerSource source{pl, timeline, anchor, pass, unanchored};
    source.until = until;
    source.hold = hold;
    source.held = heldPass(pl, anchor, hold);
    std::array<double, kRateQuantum + 1> positions;
    for (std::size_t j = 0; j < positions.size(); ++j)
        positions[j] = timeline.phase(q + static_cast<std::int64_t>(j));
    // A periodItems clip: each output frame reads its own period alone, as
    // the committed item there would (S3 B). The tape reader keeps no state
    // between calls, so a quantum crossing a period reads it again for the
    // later frames.
    const auto periodAt = [&](std::size_t j) SUPPLE_RT {
        const auto song = static_cast<std::int64_t>(std::floor(timeline.wrapped(positions[j])));
        return source.held != INT64_MIN && song >= hold ? source.held
                                                        : source.periodOf(song - anchor);
    };
    if (pl.periodItems) source.period = periodAt(0);
    bool ok = st.tape.process({&source, PlayerSource::read, 2}, positions, st.pointers);
    if (ok && pl.periodItems) {
        const std::int64_t first = source.period;
        std::array<float*, 2> later{r.later[0].data(), r.later[1].data()};
        for (std::size_t j = 1; j < kRateQuantum; ++j) {
            const std::int64_t here = periodAt(j);
            if (here == first) continue;
            if (here != source.period) {
                source.period = here;
                ok = ok && st.tape.process({&source, PlayerSource::read, 2}, positions, later);
            }
            for (std::size_t c = 0; c < 2; ++c) st.output[c][j] = r.later[c][j];
        }
    }
    if (!ok) {
        st.failed = true;
        for (auto& channel : st.output) channel.fill(0);
    }
    st.quantum = q;
    return st;
}

// --- Stretched readings (a pitch-keeping plan, S3 step D) ---

// What a stretched reading's converter reads: the player's song frames,
// folded as the song is; before the anchor only in a later loop cycle than
// the switch's (`launchCycle`), or anywhere when it began unanchored. A pure
// function of the frame, so its reads do not depend on when they happen.
PlayerSource stretchSource(const PlayerReader& r, const ClipPlayer& pl,
                           const PlayrateTimeline& timeline) SUPPLE_RT {
    return PlayerSource{pl, timeline, r.anchor, r.launchCycle, r.unanchored};
}

}  // namespace

// Positions a reading's converter for output from quantum `q`, as primeClip
// does a timeline item's: seeked so its primes cover the output lookahead
// before q. Every position is a function of q and the trajectory, so a
// warm-up spread over the quanta before q gives what one at q would.
// `switchAt`: the device frame of the switch, whose loop cycle it keeps.
// `launchCycle`: the loop cycle it keeps (the switch frame's).
void stretchSeekCycle(PlayerReader& r, const ClipPlayer& pl, std::int64_t anchor, bool unanchored,
                      std::int64_t launchCycle, const PlayrateTimeline& timeline,
                      std::int64_t q) SUPPLE_RT {
    RateClipState& st = *r.state;
    r.player = &pl;
    r.anchor = anchor;
    r.unanchored = unanchored;
    r.startQuantum = q;
    r.launchCycle = launchCycle;
    r.primes = 0;
    r.credit = 0;
    st.primed = false;
    st.quantum = INT64_MIN;
    const PlayerSource source = stretchSource(r, pl, timeline);
    const int latency = st.stretch->lookahead();
    const int quanta = (latency + kRateQuantum - 1) / kRateQuantum;
    const int extra = quanta * kRateQuantum - latency;
    st.stretch->seek({&source, PlayerSource::read, 2}, timeline.phase(q - extra) + extra, 1.);
}

// A fresh reading: it no longer plays the previous plan's (S3 step D4).
void stretchSeek(PlayerReader& r, const ClipPlayer& pl, std::int64_t anchor, bool unanchored,
                 const PlayrateTimeline& timeline, std::int64_t q,
                 std::int64_t switchAt) SUPPLE_RT {
    r.previousLive = false;
    stretchSeekCycle(r, pl, anchor, unanchored, timeline.cycle(timeline.phase(switchAt)), timeline,
                     q);
}

// Tests take a baseline before measuring a block. Keep shared counter
// increments off the production path, especially with parallel clips.
std::atomic<bool> gMeasureLaunch{false};

namespace {

std::atomic<std::uint64_t> gStretchPrimes{0};

std::array<std::atomic<std::int64_t>, 256> gStretchPrimeFrames{};

std::atomic<std::uint64_t> gStretchQuanta{0};

}  // namespace

std::atomic<std::uint64_t> gLaunchSparesTaken{0};

// Up to `budget` more of its primes; true once it is ready, its output
// running from its start quantum.
bool stretchPrime(PlayerReader& r, const PlayrateTimeline& timeline,
                  std::uint32_t budget) SUPPLE_RT {
    RateClipState& st = *r.state;
    const int latency = st.stretch->lookahead();
    const auto quanta = static_cast<std::uint32_t>((latency + kRateQuantum - 1) / kRateQuantum);
    const PlayerSource source = stretchSource(r, *r.player, timeline);
    while (r.primes < quanta && budget-- > 0) {
        ++r.primes;
        if (gMeasureLaunch.load(std::memory_order_relaxed)) {
            const auto counted = gStretchPrimes.fetch_add(1, std::memory_order_relaxed) + 1;
            gStretchPrimeFrames[counted % gStretchPrimeFrames.size()].store(
                r.startQuantum, std::memory_order_relaxed);
        }
        const std::int64_t at = r.startQuantum - std::int64_t(quanta) * kRateQuantum +
                                std::int64_t(r.primes) * kRateQuantum + latency;
        assert(at < timeline.frontier());
        if (!st.stretch->primeTo({&source, PlayerSource::read, 2},
                                 timeline.phase(at) + st.stretch->analysisLookahead()))
            st.failed = true;
    }
    if (r.primes == quanta && !st.primed) {
        st.primed = true;
        st.quantum = r.startQuantum - kRateQuantum;
    }
    return st.primed;
}

namespace {

// The reading's output in quantum `q`. Its converter runs every quantum in
// order from its start: a quantum a block skipped (no weight there) is run
// before the next, so its history is the same however blocks fall. A
// reading it was not warmed for (a launch from stop, a relocation, a plan
// that lost its converter) starts all at once: from its switch's quantum
// (`switchQ`, the frame `switchAt`) when that is near, so it gives what a
// warm-up gives, else at q; its loop cycle is the switch's either way
// (round 139 R4), `switchCycle` as recorded at the switch: the timeline's
// ring holds seconds, so a frame long past reads a later one's phase there.
const RateClipState& stretchQuantum(PlayerReader& r, const ClipPlayer& pl, std::int64_t anchor,
                                    bool unanchored, const PlayrateTimeline& timeline,
                                    std::int64_t q, std::int64_t switchAt, std::int64_t switchQ,
                                    std::int64_t switchCycle) SUPPLE_RT {
    RateClipState& st = *r.state;
    constexpr std::int64_t kCatchUp = 32 * kRateQuantum;
    const bool keyed =
        r.player == &pl && r.anchor == anchor && r.startQuantum != INT64_MIN && q >= r.startQuantum;
    // The last quantum it has run; an unprimed reading (one carried across a
    // trajectory change, seeked for S and primed at its first use: S3 step
    // D4) counts from its start, so a first use long after it starts again
    // there too instead of running every quantum since in one block. Only a
    // keyed reading has a start (an unkeyed one seeks whatever it ran):
    // `startQuantum` may be the INT64_MIN of none.
    const std::int64_t ran = !keyed ? 0 : st.primed ? st.quantum : r.startQuantum - kRateQuantum;
    if (!keyed || q < ran || q - ran > kCatchUp) {
        const bool fromSwitch = switchQ != INT64_MIN && q >= switchQ && q - switchQ <= kCatchUp;
        r.previousLive = false;  // a fresh reading (S3 step D4)
        stretchSeekCycle(r, pl, anchor, unanchored,
                         switchAt != INT64_MIN ? switchCycle : timeline.cycle(timeline.phase(q)),
                         timeline, fromSwitch ? switchQ : q);
    }
    if (!st.primed) stretchPrime(r, timeline, UINT32_MAX);
    const PlayerSource source = stretchSource(r, pl, timeline);
    while (st.quantum < q) {
        const std::int64_t next = st.quantum + kRateQuantum;
        assert(next + kRateQuantum + st.stretch->lookahead() < timeline.frontier());
        const double end = timeline.phase(next + kRateQuantum + st.stretch->lookahead()) +
                           st.stretch->analysisLookahead();
        if (gMeasureLaunch.load(std::memory_order_relaxed))
            gStretchQuanta.fetch_add(1, std::memory_order_relaxed);
        if (!st.stretch->process({&source, PlayerSource::read, 2}, end, st.pointers)) {
            st.failed = true;
            for (auto& channel : st.output) channel.fill(0);
        }
        st.quantum = next;
    }
    return st;
}

}  // namespace

// The device frame of the switch `n` warms up for: NodeLaunch::warmAt is a
// stream frame, and a seek moves the device away from the stream by the
// plan's rateOrigin. (The node's shift does not enter: its
// switch lands at the target plus the shift in node frames, the device frame
// being the node frame less the shift.)
std::int64_t warmSwitchDevice(const Plan& p, const Node& n) SUPPLE_RT {
    return n.launch.warmAt + p.rateOrigin;
}

namespace {

// A launch warming up on reader 2 (prewarm): its converter seeks at the
// first block that has it and primes once per 64 frames played (a frame
// credit, whatever the block size: round 139 R1), its launchWarm frames
// giving one prime to spare, ready by its switch without a burst (Q5).
// A clip played through its take chain warms up on the chain's clipWarm
// instead, from its lead before that (launchWarmLead): its input reads the
// lead ahead, so at its switch it reads the switch's device frame, the
// frame the warm-up is keyed to, and takes the warmed reading there
// (clipChainAudio); once it has, nothing is left to warm.
void warmLaunch(const Plan& p, Node& n, std::uint32_t frames) SUPPLE_RT {
    if (!n.launch.warm.on) return;
    const LaunchAction& a = n.launch.warm.action;
    if (a.kind != LaunchState::Kind::Clip || a.player < 0) return;
    const ClipPlayer& pl = n.players[static_cast<std::size_t>(a.player)];
    if (pl.midi || !pl.audio.data) return;
    PlayerReader* warming = &n.launchReaders[2];
    if (pl.chain >= 0) {
        TakeChain& tc = n.takeChains[static_cast<std::size_t>(pl.chain)];
        const PlayerReader& input = tc.clipReader;
        if (input.player == &pl && input.anchor == a.anchorSample &&
            input.startQuantum == quantumAt(p, warmSwitchDevice(p, n)))
            return;
        warming = &tc.clipWarm;
    }
    PlayerReader& reader = *warming;
    if (!reader.state || !reader.state->preserve) return;
    // A warm-up switching at or before a trajectory change's switch goes on
    // as the previous plan's reading, on the old trajectory (S3 step D4);
    // one switching later warms on the plan's own (round 152 F1).
    const bool before = reader.previousLive && reader.previous && reader.previous->state &&
                        reader.previous->state->preserve && p.previousTimelines[n.live ? 1 : 0] &&
                        warmSwitchDevice(p, n) <= p.rateSwitchDevice;
    PlayerReader& r = before ? *reader.previous : reader;
    const PlayrateTimeline& timeline =
        before ? *p.previousTimelines[n.live ? 1 : 0] : *p.timelines[n.live ? 1 : 0];
    const std::int64_t device = warmSwitchDevice(p, n);
    const std::int64_t q = quantumAt(p, device);
    if (r.player != &pl || r.anchor != a.anchorSample || r.startQuantum != q)
        stretchSeek(r, pl, a.anchorSample, false, timeline, q, device);
    r.credit += frames;
    const std::uint32_t budget = r.credit / kRateQuantum;
    r.credit %= kRateQuantum;
    stretchPrime(r, timeline, budget);
}

// playerFrame for a block on a playrate plan: frame i reads the song
// position at the node's device frame `pos + i + ahead` (a clip chain's
// input reads its lead ahead), through `reader`, weighted by `weight(i)`.
template <class Weight>
void playerRate(const Plan& p, const Node& n, PlayerReader& reader, const ClipPlayer& pl,
                std::int64_t anchor, bool unanchored, std::int64_t pos, std::int64_t ahead,
                std::uint32_t frames, Weight&& weight, Stereo& into, bool raw,
                std::int64_t until = INT64_MAX, std::int64_t hold = INT64_MAX,
                std::int64_t switchAt = INT64_MIN, std::int64_t switchCycle = 0) SUPPLE_RT {
    const Clip& c = pl.audio;
    if (!c.data || c.data->channels.empty() || pl.muted || pl.periodFrames <= 0 || !reader.state)
        return;
    const PlayrateTimeline& timeline = *p.timelines[n.live ? 1 : 0];
    // The output's loop pass: a later one read ahead plays before the anchor.
    const std::int64_t pass = timeline.cycle(timeline.phase(pos - n.timelineShift));
    const bool fades = !raw && clipFades(pl);
    const std::int64_t held = heldPass(pl, anchor, hold);
    const std::int64_t switchQ = switchAt == INT64_MIN ? INT64_MIN : quantumAt(p, switchAt);
    // Across a trajectory change (S3 step D4): the previous plan's reading,
    // on the old trajectory, until the switch, then crossfaded into this
    // one over smoothFrames; it alone for a reader with no reading for the
    // switch (one going out), until the old trajectory is let go.
    PlayerReader* const prev = reader.previousLive && reader.previous && reader.previous->state &&
                                       p.previousTimelines[n.live ? 1 : 0] &&
                                       p.rateSwitchDevice != INT64_MIN
                                   ? reader.previous.get()
                                   : nullptr;
    const PlayrateTimeline* const oldTimeline =
        prev ? p.previousTimelines[n.live ? 1 : 0].get() : nullptr;
    const std::int64_t oldPass =
        prev ? oldTimeline->cycle(oldTimeline->phase(pos - n.timelineShift)) : 0;
    const auto reading = [&](PlayerReader& r, const PlayrateTimeline& tl, std::int64_t inPass,
                             std::int64_t q) SUPPLE_RT -> const RateClipState& {
        return r.state->preserve
                   ? stretchQuantum(r, pl, anchor, unanchored, tl, q, switchAt, switchQ,
                                    switchCycle)
                   : playerQuantum(r, pl, anchor, unanchored, inPass, tl, q, until, hold);
    };
    for (std::uint32_t i = 0; i < frames; ++i) {
        double w = weight(i);
        if (w == 0.0) continue;
        const std::int64_t device = pos + i + ahead - n.timelineShift;
        if (fades) {
            // Its own fades at the frame's song position in its pass, as a
            // committed item's (rate_sources.cpp, playRateClip) from the
            // pass's start (S3 step C).
            const double absolute = timeline.absolutePosition(device);
            const auto s = static_cast<std::int64_t>(std::floor(absolute - timeline.origin()));
            const std::int64_t k = held != INT64_MIN && s >= hold ? held : passOf(pl, s - anchor);
            w *=
                clipFade(pl, absolute - (double(anchor + k * pl.periodFrames) + timeline.origin()));
        }
        const std::int64_t q = quantumAt(p, device);
        const auto k = static_cast<std::size_t>(device - q);
        float l = 0, r = 0;
        const bool old = prev && device < p.rateSafeDevice &&
                         (reader.previousOnly || device < p.rateSwitchDevice + p.smoothFrames);
        const bool now = !old || (!reader.previousOnly && device >= p.rateSwitchDevice);
        if (now) {
            const RateClipState& st = reading(reader, timeline, pass, q);
            l = st.output[0][k];
            r = st.output[1][k];
        }
        if (old) {
            const RateClipState& st = reading(*prev, *oldTimeline, oldPass, q);
            const float mix =
                now ? static_cast<float>(double(device - p.rateSwitchDevice) / p.smoothFrames)
                    : 0.0f;
            l = st.output[0][k] + mix * (l - st.output[0][k]);
            r = st.output[1][k] + mix * (r - st.output[1][k]);
        }
        switch (c.mode) {
            case model::ChannelMode::Normal:
                break;
            case model::ChannelMode::ReverseStereo:
                std::swap(l, r);
                break;
            case model::ChannelMode::MonoMix:
                l = r = 0.5f * (l + r);
                break;
            case model::ChannelMode::Left:
                r = l;
                break;
            case model::ChannelMode::Right:
                l = r;
                break;
        }
        into.l[i] += static_cast<float>(static_cast<double>(l) * (raw ? 1.0 : c.gainL) * w);
        into.r[i] += static_cast<float>(static_cast<double>(r) * (raw ? 1.0 : c.gainR) * w);
    }
}

}  // namespace

void launchAudio(Plan& p, Node& n, Stereo& into, std::int64_t pos, std::uint32_t frames) SUPPLE_RT {
    n.arrangementGain = nullptr;
    if (n.launch.switchPending) {  // this block starts at the switch
        n.launch.switchAt = pos - n.timelineShift;
        n.launch.switchPhase = p.rateEnabled
                                   ? p.timelines[n.live ? 1 : 0]->absolutePhase(n.launch.switchAt)
                                   : std::numeric_limits<double>::quiet_NaN();
        n.launch.switchPending = false;
    }
    if (p.rateStretch) warmLaunch(p, n, frames);  // the next launch's converter (S3 step D)
    const std::int64_t song0 = pos - n.timelineShift;
    const double clock0 = launchClock(p, n, pos);
    using Fade = LaunchState::Fade;
    LaunchState& L = n.launch.now;
    if (L.fade == Fade::Retiring && L.fadeStart == kFadeAtNext)
        L.fadeStart = static_cast<std::int64_t>(std::floor(clock0));
    // A frozen node fades its print in after writing it (retiringIntoPrint).
    if (n.players.empty() && (L.fade != Fade::Retiring || n.frozenAudio)) return;
    const std::int64_t F = n.launchFadeFrames;
    const bool fading = L.fade != Fade::None && clock0 < double(L.fadeStart + F);
    const bool arrangement = L.kind == LaunchState::Kind::Arrangement;
    // What goes out ends at the crossfade's end, or at its pass's end where
    // its own fade-out stands in for the switch's (Q4 rule 4).
    const bool leaving = L.fade == Fade::Player;
    const std::int64_t outEnd =
        leaving ? outgoingEnd(n, L.fadePlayer, L.fadeAnchorSample, L.fadeStart) : L.fadeStart + F;
    const bool standsOut = leaving && outEnd != L.fadeStart + F;
    const bool goingOut = leaving && clock0 < double(outEnd);
    // The arrangement as the commit cuts it, on the playrate path (S3 B):
    // after a switch away its items read nothing past the crossfade's end,
    // and while a switch back from a clip fades them in, nothing before it.
    std::int64_t gateFrom = INT64_MIN, gateUntil = INT64_MAX;
    if (p.rateEnabled && !arrangement && L.fade == Fade::Arrangement) gateUntil = L.fadeStart + F;
    if (p.rateEnabled && arrangement && fading && leaving) gateFrom = L.fadeStart;
    for (Clip& c : n.clips) {
        c.gateFrom = gateFrom;
        c.gateUntil = gateUntil;
    }
    if (arrangement && !fading && !goingOut) return;  // the arrangement alone: nothing changes
    // x: how far into the crossfade frame i is, 0 to 1 (1 past it), by its
    // song position (launchClock).
    const auto x = [&](std::uint32_t i) {
        if (!fading) return 1.0;
        const double clock = i == 0 ? clock0 : launchClock(p, n, pos + i);
        return std::clamp((clock - double(L.fadeStart)) / double(F), 0.0, 1.0);
    };
    for (std::uint32_t i = 0; i < frames; ++i) {
        const double in = x(i);
        n.arrangementGains[i] = static_cast<float>(
            (arrangement ? in : 0.0) + (fading && L.fade == Fade::Arrangement ? 1.0 - in : 0.0));
    }
    n.arrangementGain = n.arrangementGains.data();
    // A player's block: by song sample, or on a playrate plan through one
    // of the node's readers (0 what plays, 1 what fades out).
    // What fades out reads nothing past the crossfade's end on that path, as
    // its committed piece (S3 B).
    // A clip read by period that fades out at a launch reads on in the pass
    // it was in at the switch (`hold`), as its committed piece does.
    const auto play = [&](const ClipPlayer& pl, std::size_t reader, std::int64_t anchor,
                          bool unanchored, auto&& weight, std::int64_t hold) SUPPLE_RT {
        if (p.rateEnabled)
            playerRate(p, n, n.launchReaders[reader], pl, anchor, unanchored, pos, 0, frames,
                       weight, into, false, reader == 1 ? outEnd : INT64_MAX, hold,
                       reader == 0 ? n.launch.switchAt : INT64_MIN,
                       switchCycle(n, *p.timelines[n.live ? 1 : 0]));
        else
            for (std::uint32_t i = 0; i < frames; ++i)
                playerFrame(pl, anchor, unanchored, song0 + i, weight(i), into, i, false, hold);
    };
    // (A player with a take chain plays through it: processTake.)
    if (L.kind == LaunchState::Kind::Clip && L.player >= 0) {
        const ClipPlayer& pl = n.players[static_cast<std::size_t>(L.player)];
        // Its own fade-in stands in for the switch's (Q4 rule 3).
        const auto whole = [](std::uint32_t) { return 1.0; };
        if (!pl.midi && pl.chain < 0) {
            if (incomingStandsIn(n))
                play(pl, 0, L.anchorSample, L.unanchored, whole, INT64_MAX);
            else
                play(pl, 0, L.anchorSample, L.unanchored, x, INT64_MAX);
        }
    }
    const auto out = [&](std::uint32_t i) { return 1.0 - x(i); };
    if (goingOut) {
        const ClipPlayer& pl = n.players[static_cast<std::size_t>(L.fadePlayer)];
        // Standing in: whole until its pass's end, nothing after (Q4 rule 4).
        const auto stand = [&](std::uint32_t i) {
            const double clock = i == 0 ? clock0 : launchClock(p, n, pos + i);
            return clock < double(outEnd) ? 1.0 : 0.0;
        };
        if (!pl.midi && pl.chain < 0) {
            if (standsOut)
                play(pl, 1, L.fadeAnchorSample, false, stand, L.fadeStart);
            else
                play(pl, 1, L.fadeAnchorSample, false, out, L.fadeStart);
        }
    }
    if (fading && L.fade == Fade::Retiring) {
        const ClipPlayer& pl = n.retiring[static_cast<std::size_t>(L.fadePlayer)];
        play(pl, 1, L.fadeAnchorSample, L.fadeUnanchored, out, INT64_MAX);
    }
}

void retiringIntoPrint(const Plan& p, Node& n, std::int64_t pos, std::uint32_t frames) SUPPLE_RT {
    const LaunchState& L = n.launch.now;
    // A playrate plan cuts to the print (S3 step 1).
    if (p.rateEnabled || L.fade != LaunchState::Fade::Retiring || L.fadeStart == kFadeAtNext)
        return;
    const std::int64_t song0 = pos - n.timelineShift;
    const std::int64_t F = n.launchFadeFrames;
    if (F <= 0 || song0 >= L.fadeStart + F) return;
    const ClipPlayer& pl = n.retiring[static_cast<std::size_t>(L.fadePlayer)];
    for (std::uint32_t i = 0; i < frames; ++i) {
        const double x = std::clamp(double(song0 + i - L.fadeStart) / double(F), 0.0, 1.0);
        n.sum.l[i] = static_cast<float>(double(n.sum.l[i]) * x);
        n.sum.r[i] = static_cast<float>(double(n.sum.r[i]) * x);
        // Where the clip was heard: through the chain the print replaces.
        playerFrame(pl, L.fadeAnchorSample, L.fadeUnanchored, song0 + i - n.latChain, 1.0 - x,
                    n.sum, i);
    }
}

void clipChainAudio(const Plan& p, const Node& n, TakeChain& tc, const ClipChainInput& in,
                    std::int64_t pos, std::int64_t lead, const LoopRange* loop,
                    std::uint32_t frames, Stereo& into) SUPPLE_RT {
    if (!in.on || tc.player < 0) return;
    const ClipPlayer& pl = n.players[static_cast<std::size_t>(tc.player)];
    // A launch warmed up on clipWarm (warmLaunch) comes in with its history
    // where the input first reads it; what it read before goes out there
    // (the input has no crossfade of its own: the output's weighs it), and
    // a launch taken back swaps it back the same way.
    const auto holds = [&](const PlayerReader& r) {
        return r.state && r.player == &pl && r.anchor == in.anchorSample &&
               r.startQuantum != INT64_MIN;
    };
    if (holds(tc.clipWarm) && !holds(tc.clipReader)) {
        std::swap(tc.clipReader, tc.clipWarm);
        tc.clipWarm.previousLive = false;
    }
    if (p.rateEnabled) {  // `lead` device frames ahead, through its reader (S3)
        playerRate(
            p, n, tc.clipReader, pl, in.anchorSample, in.unanchored, pos, lead, frames,
            [](std::uint32_t) { return 1.0; }, into, true, in.until, in.hold);
        return;
    }
    for (std::uint32_t i = 0; i < frames; ++i) {
        std::int64_t t = 0;
        const bool folded = foldInput(loop, pos, lead, i, t);
        playerFrame(pl, in.anchorSample, in.unanchored || folded, t - n.timelineShift, 1.0, into, i,
                    true, in.hold);
    }
}

std::uint64_t stretchPrimes() noexcept {
    gMeasureLaunch.store(true, std::memory_order_relaxed);
    return gStretchPrimes.load(std::memory_order_relaxed);
}

std::uint64_t stretchQuanta() noexcept {
    gMeasureLaunch.store(true, std::memory_order_relaxed);
    return gStretchQuanta.load(std::memory_order_relaxed);
}

std::uint64_t launchSparesTaken() noexcept {
    gMeasureLaunch.store(true, std::memory_order_relaxed);
    return gLaunchSparesTaken.load(std::memory_order_relaxed);
}

std::int64_t stretchPrimeFrame(std::uint64_t n) noexcept {
    return gStretchPrimeFrames[n % gStretchPrimeFrames.size()].load(std::memory_order_relaxed);
}

}  // namespace supple::engine::detail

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

#include "launcher/clip_launch.h"
#include "launcher/clip_player.h"
#include "playback/plan.h"
#include "playrate/rate_sources.h"

namespace supple::engine::detail {

namespace {

// The pass a periodItems clip going out reads on in from `hold`, the switch's
// song sample: the one it was in there, so a wrap inside the fade-out does
// not jump to the period's start, as its committed piece reads on past the
// period's end.
std::int64_t heldPass(const ClipPlayer& pl, std::int64_t anchor, std::int64_t hold) SUPPLE_RT {
    if (!pl.periodItems || pl.playsOut > 0 || hold == INT64_MAX) return INT64_MIN;
    // A clip with fades switched exactly on a pass's end has begun its next
    // pass: its committed piece is that pass's, the crossfade long, with its
    // own fade-in and the switch's fade-out.
    const std::int64_t q = hold - anchor;
    if (clipFades(pl) && q > 0 && q % pl.periodFrames == 0) return passOf(pl, q);
    return passOf(pl, q - 1);
}

}  // namespace

// An audio clip with a fade-in coming in takes no switch fade-in.
// Every launch starts it at its pass's start, so its own fade-in shapes it from the switch.
bool incomingStandsIn(const Node& n) SUPPLE_RT {
    const LaunchState& L = n.launch.now;
    if (L.kind != LaunchState::Kind::Clip || L.player < 0) return false;
    const ClipPlayer& pl = n.players[static_cast<std::size_t>(L.player)];
    return !pl.midi && pl.audio.level.fadeIn > 0;
}

// It crossfades with what comes in, from the switch on, but for these, which it plays at full
// weight to the end of its period:
// - Its own fade-out, where the crossfade would reach it (P - Lout - F < phase < P). The region
//   begins F before the fade-out: a switch quantized to the fade-out's start lands a sample either
//   side of it as the tempo rounds, and it must play its fade out either way, which no 5 ms fade on
//   top of it could be committed as.
// - The rest of a clip that plays once, which the crossfade would outlast.
// - What already hears the next period (ClipPlayer::playsOut): to go on otherwise than it said
//   would be a step. It fades out in that period then.
Outgoing outgoing(const Node& n, int player, std::int64_t anchor, bool unanchored,
                  std::int64_t start) SUPPLE_RT {
    const std::int64_t F = n.launchFadeFrames;
    const Outgoing crossfade{start + F, F};
    if (player < 0 || start == kFadeAtNext) return crossfade;
    const ClipPlayer& pl = n.players[static_cast<std::size_t>(player)];
    if (pl.midi || pl.periodFrames <= 0) return crossfade;
    const std::int64_t q = start - anchor;
    if ((q <= 0 && (pl.once || !unanchored)) || (pl.once && q >= pl.periodFrames)) return crossfade;
    const std::int64_t phase = q - passOf(pl, q) * pl.periodFrames;
    if (phase == 0) return crossfade;  // the next one has begun
    const std::int64_t end = start + (pl.periodFrames - phase), fadeOut = pl.audio.level.fadeOut;
    if (fadeOut > 0) return phase + F > pl.periodFrames - fadeOut ? Outgoing{end, 0} : crossfade;
    if (end - start >= pl.playsOut) return crossfade;
    return pl.once ? Outgoing{end, 0} : Outgoing{end + F, F};
}
Outgoing leaving(const Node& n) SUPPLE_RT {
    const LaunchState& L = n.launch.now;
    return outgoing(n, L.fadePlayer, L.fadeAnchorSample, L.fadeUnanchored, L.fadeStart);
}

namespace {

// Whether `heard` lies in what `c` plays, and a sample of it.
bool sounds(const Clip& c, const Heard& heard) SUPPLE_RT {
    return heard.seam || (heard.frame >= 0 && heard.frame < c.data->frames());
}
float sampleOf(const Clip& c, std::size_t channel, const Heard& heard, Miss miss) SUPPLE_RT {
    return heard.seam ? heard.seam->channels[channel][static_cast<std::size_t>(heard.frame)]
                      : c.data->sample(channel, heard.frame, miss);
}

// An audio player's sample at song sample `t`, anchored at `anchor`, scaled
// by `weight`, added into `into` at frame i. Before the anchor it is silent
// unless `unanchored` (a wrap or relocation since its launch) lets a loop
// clip play there by its phase. `raw`: without the clip's gain and pan (a
// clip chain's input; they apply after the chain). Channels of `into` past
// the pair take the file's as they are.
void playerFrame(const ClipPlayer& pl, std::int64_t anchor, bool unanchored, std::int64_t t,
                 double weight, const ChainAudio& into, std::uint32_t i, Miss miss,
                 bool raw = false, std::int64_t hold = INT64_MAX) SUPPLE_RT {
    const Clip& c = pl.audio;
    if (!c.data || pl.muted || pl.periodFrames <= 0 || weight == 0.0) return;
    const std::int64_t q = t - anchor;
    if ((q < 0 && (pl.once || !unanchored)) || (pl.once && q >= pl.periodFrames)) return;
    const std::int64_t held = t >= hold ? heldPass(pl, anchor, hold) : INT64_MIN;
    const std::int64_t phase = held != INT64_MIN
                                   ? q - held * pl.periodFrames
                                   : (q % pl.periodFrames + pl.periodFrames) % pl.periodFrames;
    const Heard heard = pl.heardAt(phase, q > phase || unanchored);
    if (c.data->empty() || !sounds(c, heard)) return;
    float l = sampleOf(c, 0, heard, miss);
    float r = c.data->channels() > 1 ? sampleOf(c, 1, heard, miss) : l;
    // Its own fades by the phase; a clip chain's apply after it.
    if (!raw && clipFades(pl)) weight *= clipFade(pl, double(phase));
    applyChannelMode(c.mode, l, r);
    into.pair.l[i] +=
        static_cast<float>(static_cast<double>(l) * (raw ? 1.0 : c.level.gainL) * weight);
    into.pair.r[i] +=
        static_cast<float>(static_cast<double>(r) * (raw ? 1.0 : c.level.gainR) * weight);
    for (std::size_t ch = 2; ch < std::min(c.data->channels(), into.more.size() + 2); ++ch)
        into.more[ch - 2][i] += static_cast<float>(double(sampleOf(c, ch, heard, miss)) * weight);
}

// --- The playrate path ---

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
    Miss miss;
    // Going out: silent from this song sample, the switch's crossfade end,
    // where the committed piece ends.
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
        if (s >= until) return 0;
        const std::int64_t k = held != INT64_MIN && s >= hold ? held : passOf(pl, q);
        const std::int64_t phase = q - k * pl.periodFrames;
        const Heard heard = pl.heardAt(phase, k > 0 || anywhere);
        if (!sounds(pl.audio, heard)) return 0;
        return sampleOf(pl.audio, std::min(channel, pl.audio.data->channels() - 1), heard, miss);
    }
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
                                   std::int64_t until, std::int64_t hold, Miss miss) SUPPLE_RT {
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
    PlayerSource source{pl, timeline, anchor, pass, unanchored, miss};
    source.until = until;
    source.hold = hold;
    source.held = heldPass(pl, anchor, hold);
    std::array<double, kRateQuantum + 1> positions;
    for (std::size_t j = 0; j < positions.size(); ++j)
        positions[j] = timeline.phase(q + static_cast<std::int64_t>(j));
    const RateSource from{&source, PlayerSource::read, st.channels()};
    if (!st.tape.process(from, positions, st.pointers)) {
        st.failed = true;
        for (auto& channel : st.output) channel.fill(0);
    }
    st.quantum = q;
    return st;
}

// --- Stretched readings (a pitch-keeping plan) ---

// What a stretched reading's converter reads: the player's song frames,
// folded as the song is; before the anchor only in a later loop cycle than
// the switch's (`launchCycle`), or anywhere when it began unanchored. A pure
// function of the frame, so its reads do not depend on when they happen.
PlayerSource stretchSource(const PlayerReader& r, const ClipPlayer& pl,
                           const PlayrateTimeline& timeline, Miss miss) SUPPLE_RT {
    return PlayerSource{pl, timeline, r.anchor, r.launchCycle, r.unanchored, miss};
}

}  // namespace

// Positions a reading's converter for output from quantum `q`, as primeClip
// does a timeline item's: seeked so its primes cover the output lookahead
// before q. Every position is a function of q and the trajectory, so a
// warm-up spread over the quanta before q gives what one at q would.
// `switchAt`: the device frame of the switch, whose loop cycle it keeps.
// `launchCycle`: the loop cycle it keeps (the switch frame's).
void stretchSeekCycle(PlayerReader& r, const ClipPlayer& pl, std::int64_t anchor, bool unanchored,
                      std::int64_t launchCycle, const PlayrateTimeline& timeline, std::int64_t q,
                      Miss miss) SUPPLE_RT {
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
    const PlayerSource source = stretchSource(r, pl, timeline, miss);
    const int latency = st.stretch->lookahead();
    const int quanta = (latency + kRateQuantum - 1) / kRateQuantum;
    const int extra = quanta * kRateQuantum - latency;
    st.stretch->seek({&source, PlayerSource::read, st.channels()},
                     timeline.phase(q - extra) + extra, 1.);
}

// A fresh reading: it no longer plays the previous plan's.
void stretchSeek(PlayerReader& r, const ClipPlayer& pl, std::int64_t anchor, bool unanchored,
                 const PlayrateTimeline& timeline, std::int64_t q, std::int64_t switchAt,
                 Miss miss) SUPPLE_RT {
    r.previousLive = false;
    stretchSeekCycle(r, pl, anchor, unanchored, timeline.cycle(timeline.phase(switchAt)), timeline,
                     q, miss);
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
bool stretchPrime(PlayerReader& r, const PlayrateTimeline& timeline, std::uint32_t budget,
                  Miss miss) SUPPLE_RT {
    RateClipState& st = *r.state;
    const int latency = st.stretch->lookahead();
    const auto quanta = static_cast<std::uint32_t>((latency + kRateQuantum - 1) / kRateQuantum);
    const PlayerSource source = stretchSource(r, *r.player, timeline, miss);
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
        if (!st.stretch->primeTo({&source, PlayerSource::read, st.channels()},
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
// before the next, so its history is the same however blocks fall. A reading
// it was not warmed for (a launch from stop, a relocation, a plan that lost
// its converter) starts from one of `spares` where the control thread foresaw it, else
// all at once: from its switch's quantum (`switchQ`,
// the frame `switchAt`) when that is near, so it gives what a warm-up gives,
// else at q; its loop cycle is the switch's either way, `switchCycle` as
// recorded at the switch: the timeline's ring holds seconds, so a frame long
// past reads a later one's phase there.
const RateClipState& stretchQuantum(PlayerReader& r, const LaunchSpares& spares,
                                    const ClipPlayer& pl, std::int64_t anchor, bool unanchored,
                                    const PlayrateTimeline& timeline, std::int64_t q,
                                    std::int64_t switchAt, std::int64_t switchQ,
                                    std::int64_t switchCycle, Miss miss) SUPPLE_RT {
    const bool keyed =
        r.player == &pl && r.anchor == anchor && r.startQuantum != INT64_MIN && q >= r.startQuantum;
    // The last quantum it has run; an unprimed reading (one carried across a
    // trajectory change, seeked for S and primed at its first use) counts
    // from its start, so a first use long after it starts again there too
    // instead of running every quantum since in one block. Only a keyed
    // reading has a start (an unkeyed one seeks whatever it ran):
    // `startQuantum` may be the INT64_MIN of none.
    const std::int64_t ran = !keyed            ? 0
                             : r.state->primed ? r.state->quantum
                                               : r.startQuantum - kRateQuantum;
    if (!keyed || q < ran || q - ran > kStretchCatchUp) {
        const bool fromSwitch =
            switchQ != INT64_MIN && q >= switchQ && q - switchQ <= kStretchCatchUp;
        const std::int64_t cycle =
            switchAt != INT64_MIN ? switchCycle : timeline.cycle(timeline.phase(q));
        const std::int64_t from = fromSwitch ? switchQ : q;
        r.previousLive = false;  // a fresh reading
        if (!takeSpare(spares, r, pl, anchor, unanchored, cycle, timeline, from))
            stretchSeekCycle(r, pl, anchor, unanchored, cycle, timeline, from, miss);
    }
    RateClipState& st = *r.state;
    if (!st.primed) stretchPrime(r, timeline, UINT32_MAX, miss);
    const PlayerSource source = stretchSource(r, pl, timeline, miss);
    while (st.quantum < q) {
        const std::int64_t next = st.quantum + kRateQuantum;
        assert(next + kRateQuantum + st.stretch->lookahead() < timeline.frontier());
        const double end = timeline.phase(next + kRateQuantum + st.stretch->lookahead()) +
                           st.stretch->analysisLookahead();
        if (gMeasureLaunch.load(std::memory_order_relaxed))
            gStretchQuanta.fetch_add(1, std::memory_order_relaxed);
        if (!st.stretch->process({&source, PlayerSource::read, st.channels()}, end, st.pointers)) {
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

// A launch warming up on reader 2 (prewarm): its converter seeks at the first
// block that has it and primes once per 64 frames played (a frame credit,
// whatever the block size), its launchWarm frames giving one prime to spare,
// ready by its switch without a burst. A clip played through its take chain
// warms up on the chain's clipWarm instead, from its lead before that
// (launchWarmLead): its input reads the lead ahead, so at its switch it reads
// the switch's device frame, the frame the warm-up is keyed to, and takes the
// warmed reading there (clipChainAudio); once it has, nothing is left to
// warm. A launch at a play start is warm at once: the control thread primed it
// (primeStartSpare).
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
    // as the previous plan's reading, on the old trajectory; one switching
    // later warms on the plan's own.
    const bool before = reader.previousLive && reader.previous && reader.previous->state &&
                        reader.previous->state->preserve && p.previousTimelines[n.live ? 1 : 0] &&
                        warmSwitchDevice(p, n) <= p.rateSwitchDevice;
    PlayerReader& r = before ? *reader.previous : reader;
    const PlayrateTimeline& timeline =
        before ? *p.previousTimelines[n.live ? 1 : 0] : *p.timelines[n.live ? 1 : 0];
    const std::int64_t device = warmSwitchDevice(p, n);
    const std::int64_t q = quantumAt(p, device);
    if (r.player != &pl || r.anchor != a.anchorSample || r.startQuantum != q) {
        r.previousLive = false;
        if (!takeSpare(n.launchSpares, r, pl, a.anchorSample, false,
                       timeline.cycle(timeline.phase(device)), timeline, q))
            stretchSeek(r, pl, a.anchorSample, false, timeline, q, device, p.diskMiss);
    }
    r.credit += frames;
    const std::uint32_t budget = r.credit / kRateQuantum;
    r.credit %= kRateQuantum;
    stretchPrime(r, timeline, budget, p.diskMiss);
}

// playerFrame for a block on a playrate plan: frame i reads the song
// position at the node's device frame `pos + i + ahead` (a clip chain's
// input reads its lead ahead), through `reader`, weighted by `weight(i)`.
// Channels of `into` past the pair take those of the reader as they are.
template <class Weight>
void playerRate(const Plan& p, const Node& n, PlayerReader& reader, const ClipPlayer& pl,
                std::int64_t anchor, bool unanchored, std::int64_t pos, std::int64_t ahead,
                std::uint32_t frames, Weight&& weight, const ChainAudio& into, bool raw,
                std::int64_t until = INT64_MAX, std::int64_t hold = INT64_MAX,
                std::int64_t switchAt = INT64_MIN, std::int64_t switchCycle = 0) SUPPLE_RT {
    const Clip& c = pl.audio;
    if (!c.data || c.data->empty() || pl.muted || pl.periodFrames <= 0 || !reader.state) return;
    const PlayrateTimeline& timeline = *p.timelines[n.live ? 1 : 0];
    // The output's loop pass: a later one read ahead plays before the anchor.
    const std::int64_t pass = timeline.cycle(timeline.phase(pos - n.timelineShift));
    const bool fades = !raw && clipFades(pl);
    const std::int64_t held = heldPass(pl, anchor, hold);
    const std::int64_t switchQ = switchAt == INT64_MIN ? INT64_MIN : quantumAt(p, switchAt);
    // Across a trajectory change: the previous plan's reading, on the old
    // trajectory, until the switch, then crossfaded into this one over
    // smoothFrames; it alone for a reader with no reading for the switch (one
    // going out), until the old trajectory is let go.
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
        return r.state->preserve ? stretchQuantum(r, n.launchSpares, pl, anchor, unanchored, tl, q,
                                                  switchAt, switchQ, switchCycle, p.diskMiss)
                                 : playerQuantum(r, pl, anchor, unanchored, inPass, tl, q, until,
                                                 hold, p.diskMiss);
    };
    for (std::uint32_t i = 0; i < frames; ++i) {
        double w = weight(i);
        if (w == 0.0) continue;
        const std::int64_t device = pos + i + ahead - n.timelineShift;
        // What the converter still hears of a clip that plays once is cut with it, as its item is.
        if (!raw && pl.once &&
            timeline.absolutePosition(device) - timeline.origin() >=
                double(anchor + pl.periodFrames))
            continue;
        if (fades) {
            // Its own fades at the frame's song position in its pass, as a
            // committed item's (rate_sources.cpp, playRateClip) from the
            // pass's start.
            const double absolute = timeline.absolutePosition(device);
            const auto s = static_cast<std::int64_t>(std::floor(absolute - timeline.origin()));
            const std::int64_t k = held != INT64_MIN && s >= hold ? held : passOf(pl, s - anchor);
            w *=
                clipFade(pl, absolute - (double(anchor + k * pl.periodFrames) + timeline.origin()));
        }
        const std::int64_t q = quantumAt(p, device);
        const auto k = static_cast<std::size_t>(device - q);
        const bool old = prev && device < p.rateSafeDevice &&
                         (reader.previousOnly || device < p.rateSwitchDevice + p.smoothFrames);
        const bool now = !old || (!reader.previousOnly && device >= p.rateSwitchDevice);
        const RateClipState* const st = now ? &reading(reader, timeline, pass, q) : nullptr;
        const RateClipState* const was = old ? &reading(*prev, *oldTimeline, oldPass, q) : nullptr;
        const float mix =
            old && now ? static_cast<float>(double(device - p.rateSwitchDevice) / p.smoothFrames)
                       : 0.0f;
        const auto heard = [&](std::size_t channel) SUPPLE_RT {
            const auto in = [&](const RateClipState* s) SUPPLE_RT {
                return s && channel < s->channels() ? s->output[channel][k] : 0.0f;
            };
            return old ? in(was) + mix * (in(st) - in(was)) : in(st);
        };
        float l = heard(0), r = heard(1);
        applyChannelMode(c.mode, l, r);
        into.pair.l[i] +=
            static_cast<float>(static_cast<double>(l) * (raw ? 1.0 : c.level.gainL) * w);
        into.pair.r[i] +=
            static_cast<float>(static_cast<double>(r) * (raw ? 1.0 : c.level.gainR) * w);
        for (std::size_t x = 0; x < into.more.size(); ++x)
            into.more[x][i] += static_cast<float>(double(heard(x + 2)) * w);
    }
}

}  // namespace

namespace {

// Whether an audio item of the arrangement has begun before song sample `at` and goes on there.
// (What begins there begins as it is: a fade would only dull its attack.)
bool underWay(const Node& n, std::int64_t at) SUPPLE_RT {
    return std::any_of(n.clips.begin(), n.clips.end(),
                       [&](const Clip& c) SUPPLE_RT {
                           const std::int64_t start = c.start - c.deviceShift;
                           return c.takeChain < 0 && start < at && at < start + c.length;
                       }) ||
           std::any_of(n.takeChains.begin(), n.takeChains.end(),
                       [&](const TakeChain& tc) SUPPLE_RT {
                           return !tc.clipChain && tc.clip >= 0 && tc.start - n.itemShift < at &&
                                  at < tc.end - n.itemShift;
                       });
}

}  // namespace

void launchAudio(Plan& p, Node& n, Stereo& into, std::int64_t pos, std::uint32_t frames) SUPPLE_RT {
    n.arrangementGain = nullptr;
    if (n.launch.switchPending) {  // this block starts at the switch
        n.launch.switchAt = p.rateEnabled ? pos - n.timelineShift : songFrame(p, n, pos);
        n.launch.switchPhase = p.rateEnabled
                                   ? p.timelines[n.live ? 1 : 0]->absolutePhase(n.launch.switchAt)
                                   : std::numeric_limits<double>::quiet_NaN();
        n.launch.switchPending = false;
        LaunchState& L = n.launch.now;
        L.comesIn = L.comesIn && underWay(n, L.fadeStart);
    }
    if (p.rateStretch) warmLaunch(p, n, frames);  // the next launch's converter
    const std::int64_t song0 = p.rateEnabled ? pos - n.timelineShift : songFrame(p, n, pos);
    const double clock0 = launchClock(p, n, pos);
    using Fade = LaunchState::Fade;
    LaunchState& L = n.launch.now;
    n.launch.crossfades = false;
    if (L.fade == Fade::Retiring && L.fadeStart == kFadeAtNext)
        L.fadeStart = static_cast<std::int64_t>(std::floor(clock0));
    // A frozen node fades its print in after writing it (retiringIntoPrint).
    if (n.players.empty() && (L.fade != Fade::Retiring || n.frozenAudio)) return;
    const std::int64_t F = n.launchFadeFrames;
    const bool fading = (L.fade != Fade::None || L.comesIn) && clock0 < double(L.fadeStart + F);
    const bool arrangement = L.kind == LaunchState::Kind::Arrangement;
    const bool left = L.fade == Fade::Player;
    const Outgoing leaves = left ? leaving(n) : Outgoing{};
    const bool goingOut = left && clock0 < double(leaves.end);
    if (fading || goingOut) {
        const std::int64_t last = pos + frames - 1;
        const double step =
            p.rateEnabled ? p.timelines[n.live ? 1 : 0]->rate(last - n.timelineShift) : 1;
        // (Of its clock, where a rate makes it hit the end of a crossfade but for rounding.)
        const double next = launchClock(p, n, last) + step + 1e-6;
        n.launch.crossfades =
            next < double(std::max(fading ? L.fadeStart + F : 0, goingOut ? leaves.end : 0));
    }
    // The arrangement as the commit cuts it, on the playrate path: after a
    // switch away its items read nothing past the crossfade's end, and after a
    // switch back, from a clip that they fade in over or from a stop, nothing
    // before it. (Without a fade `fadeStart` is where that was, if it was.)
    std::int64_t gateFrom = INT64_MIN, gateUntil = INT64_MAX;
    if (p.rateEnabled && !arrangement && L.fade == Fade::Arrangement) gateUntil = L.fadeStart + F;
    const bool returned = L.fade == Fade::None && !L.unanchored && L.fadeStart > 0 &&
                          clock0 < double(L.fadeStart + F);
    if (p.rateEnabled && arrangement && ((fading && left) || returned)) gateFrom = L.fadeStart;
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
    const bool comesIn = L.comesIn || L.fade == Fade::Retiring;
    for (std::uint32_t i = 0; i < frames; ++i) {
        const double in = x(i);
        n.arrangementGains[i] =
            static_cast<float>((arrangement ? (comesIn ? in : 1.0) : 0.0) +
                               (fading && L.fade == Fade::Arrangement ? 1.0 - in : 0.0));
    }
    n.arrangementGain = n.arrangementGains.data();
    // A player's block: by song sample, or on a playrate plan through one of
    // the node's readers (0 what plays, 1 what fades out). What fades out
    // reads nothing past the crossfade's end on that path, as its committed
    // piece. A clip read by period that fades out at a launch reads on in the
    // pass it was in at the switch (`hold`), as its committed piece does.
    const auto play = [&](const ClipPlayer& pl, std::size_t reader, std::int64_t anchor,
                          bool unanchored, auto&& weight, std::int64_t hold) SUPPLE_RT {
        if (p.rateEnabled)
            playerRate(p, n, n.launchReaders[reader], pl, anchor, unanchored, pos, 0, frames,
                       weight, {into}, false,
                       reader == 1 ? (left ? leaves.end : L.fadeStart + F) : INT64_MAX, hold,
                       reader == 0 ? n.launch.switchAt : INT64_MIN,
                       switchCycle(n, *p.timelines[n.live ? 1 : 0]));
        else
            for (std::uint32_t i = 0; i < frames; ++i)
                playerFrame(pl, anchor, unanchored, song0 + i, weight(i), {into}, i, p.diskMiss,
                            false, hold);
    };
    // (A player with a take chain plays through it: processTake.)
    if (L.kind == LaunchState::Kind::Clip && L.player >= 0) {
        const ClipPlayer& pl = n.players[static_cast<std::size_t>(L.player)];
        // Its own fade-in stands in for the switch's.
        const auto whole = [](std::uint32_t) { return 1.0; };
        if (!pl.midi && pl.chain < 0) {
            if (incomingStandsIn(n))
                play(pl, 0, L.anchorSample, L.unanchored, whole, INT64_MAX);
            else
                play(pl, 0, L.anchorSample, L.unanchored, x, INT64_MAX);
        }
    }
    if (goingOut) {
        const ClipPlayer& pl = n.players[static_cast<std::size_t>(L.fadePlayer)];
        const auto weight = [&](std::uint32_t i) {
            return leaves.weight(i == 0 ? clock0 : launchClock(p, n, pos + i));
        };
        if (!pl.midi && pl.chain < 0)
            play(pl, 1, L.fadeAnchorSample, L.fadeUnanchored, weight, L.fadeStart);
    }
    if (fading && L.fade == Fade::Retiring) {
        const ClipPlayer& pl = n.retiring[static_cast<std::size_t>(L.fadePlayer)];
        const auto out = [&](std::uint32_t i) { return 1.0 - x(i); };
        play(pl, 1, L.fadeAnchorSample, L.fadeUnanchored, out, INT64_MAX);
    }
}

void retiringIntoPrint(const Plan& p, Node& n, std::int64_t pos, std::uint32_t frames) SUPPLE_RT {
    const LaunchState& L = n.launch.now;
    // A playrate plan cuts to the print.
    if (p.rateEnabled || L.fade != LaunchState::Fade::Retiring || L.fadeStart == kFadeAtNext)
        return;
    // Where the clip was heard: through the chain the print replaces.
    const std::int64_t song0 = songFrame(p, n, pos), sent0 = songFrame(p, n, pos - n.latChain);
    const std::int64_t F = n.launchFadeFrames;
    if (F <= 0 || song0 >= L.fadeStart + F) return;
    const ClipPlayer& pl = n.retiring[static_cast<std::size_t>(L.fadePlayer)];
    for (std::uint32_t i = 0; i < frames; ++i) {
        const double x = std::clamp(double(song0 + i - L.fadeStart) / double(F), 0.0, 1.0);
        n.sum.l[i] = static_cast<float>(double(n.sum.l[i]) * x);
        n.sum.r[i] = static_cast<float>(double(n.sum.r[i]) * x);
        playerFrame(pl, L.fadeAnchorSample, L.fadeUnanchored, sent0 + i, 1.0 - x, {n.sum}, i,
                    p.diskMiss);
    }
}

void clipChainAudio(const Plan& p, const Node& n, TakeChain& tc, const ClipChainInput& in,
                    std::int64_t pos, std::int64_t lead, std::uint32_t frames) SUPPLE_RT {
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
    if (p.rateEnabled) {  // `lead` device frames ahead, through its reader
        playerRate(
            p, n, tc.clipReader, pl, in.anchorSample, in.unanchored, pos, lead, frames,
            [](std::uint32_t) { return 1.0; }, tc.audio(), true, in.until, in.hold);
        return;
    }
    // Going out, nothing it reads later is heard: the chain, `lead` samples late,
    // may still look that far past the end.
    const std::int64_t end = in.until == INT64_MAX ? INT64_MAX : in.until + lead;
    for (std::uint32_t i = 0; i < frames; ++i) {
        std::int64_t song = 0;
        const bool folded = foldInput(p.fold(n.live), pos + i - n.timelineShift, lead, song);
        if (song >= end) continue;
        playerFrame(pl, in.anchorSample, in.unanchored || folded, song, 1.0, tc.audio(), i,
                    p.diskMiss, true, in.hold);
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

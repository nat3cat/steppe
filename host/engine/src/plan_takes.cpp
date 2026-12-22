// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Audio items, and the items and launched clips that play through a take
// chain of their own (ADR-0096, ADR-0097).
#include "plan_takes.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "clip_launch.h"
#include "plan_events.h"
#include "plan_internal.h"
#include "plan_process.h"
#include "plan_stage_run.h"
#include "rate_sources.h"

namespace supple::engine::detail {

namespace {

// playClip's frames [from, to) of the block at `pos`, the clip at t + shift.
void playSpan(Clip& c, Stereo& into, std::int64_t pos, std::int64_t from, std::int64_t to,
              std::int64_t shift, std::int64_t frames) SUPPLE_RT {
    from = std::max(from, c.start - shift);
    to = std::min(to, c.start + c.length - shift);
    const auto& ch = c.data->channels;
    const std::size_t right = ch.size() > 1 ? 1 : 0;
    for (std::int64_t t = from; t < to; ++t) {
        const std::int64_t k = t + shift - c.start;  // sample within the item
        std::int64_t f = c.offset + k;
        if (c.loop) f = ((f % frames) + frames) % frames;
        if (f < 0 || f >= frames) continue;
        const auto fi = static_cast<std::size_t>(f);
        float l = ch[0][fi], r = ch[right][fi];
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
        double fade = 1.0;
        if (c.fadeIn > 0 && k < c.fadeIn)
            fade *= model::fadeGain(c.fadeInShape, c.fadeInCurve,
                                    static_cast<double>(k) / static_cast<double>(c.fadeIn));
        if (c.fadeOut > 0 && k >= c.length - c.fadeOut)
            fade *=
                model::fadeGain(c.fadeOutShape, c.fadeOutCurve,
                                static_cast<double>(c.length - k) / static_cast<double>(c.fadeOut));
        const auto i = static_cast<std::size_t>(t - pos);
        into.l[i] += static_cast<float>(static_cast<double>(l) * c.gainL * fade);
        into.r[i] += static_cast<float>(static_cast<double>(r) * c.gainR * fade);
    }
}

}  // namespace

// An audio item's samples for [pos, pos + n), added into `into`.
void playClip(Plan& p, Clip& c, Stereo& into, std::int64_t pos, std::uint32_t n, std::int64_t shift,
              bool live, std::int64_t wrapAt, std::int64_t wrapBy) SUPPLE_RT {
    if (p.rateEnabled) {
        playRateClip(p, c, into, pos, n, shift, live);
        return;
    }
    // Timeline sample t plays the clip at t + shift (a take chain's input
    // runs its latency ahead); from `wrapAt` on, at t + shift - wrapBy (that
    // input has wrapped to the loop start: processTake). Each side runs only
    // over the frames inside the item.
    const auto& ch = c.data->channels;
    const auto frames = static_cast<std::int64_t>(c.data->frames());
    if (ch.empty() || frames == 0) return;
    const std::int64_t split = std::clamp<std::int64_t>(wrapAt, pos, pos + n);
    playSpan(c, into, pos, pos, split, shift, frames);
    playSpan(c, into, pos, split, pos + n, shift - wrapBy, frames);
}

namespace {

// A take chain entered (again): its stages start fresh, holding nothing.
void restartTakeChain(TakeChain& tc, const void* self) SUPPLE_RT {
    tc.active = true;
    for (Stage& st : tc.chain) {
        st.voices.clear();
        st.sleeping = false;
        clearStageDelays(st);
        if (!stageUnavailable(st, self)) st.instance->reset();
    }
    tc.held.fill(0);
}

// Its stages in place on its buffer, then what its note target holds.
bool runTakeChain(Plan& p, TakeChain& tc, std::int64_t pos, std::uint32_t n,
                  const host::Transport& transport, const void* self) SUPPLE_RT {
    for (Stage& st : tc.chain) {
        enterGroup(tc.chain, st, tc.buf, n);
        if (runStage(p, st, tc.buf, n, transport, pos, self) == StageRun::Failed) return false;
        leaveGroup(tc.chain, st, tc.buf, n);
    }
    if (tc.noteTarget >= 0)
        trackVoices(tc.chain[static_cast<std::size_t>(tc.noteTarget)], &tc.held);
    return true;
}

// A take chain's block (gap log #22): its source (the clip, or its MIDI for
// its instrument) runs `latency` ahead through its stages; the output, cut to
// the item's span with the item and take gain, pan, fades and the take's
// envelopes, is added to the track's sum. Outside its span it does not run;
// it starts fresh (plugins reset) each time it is entered.
// A clip launcher clip's chain (ADR-0097, amended 2026-11-20): its input,
// the node's launch lead ahead, reads the player as the launch state stands
// on that side (prelaunch); its output, delayed back to the switch, is
// weighed as launchAudio weighs a player's, with the clip's and take's gain
// and pan and the take's envelopes at the clip position heard. It runs while
// its clip is coming in, plays or fades out, fresh each time it starts.
bool processClipChain(Plan& p, Node& node, TakeChain& tc, std::int64_t pos, std::uint32_t n,
                      const host::Transport& transport, const void* self,
                      const LoopRange* loop) SUPPLE_RT {
    for (Stage& st : tc.chain) {
        st.blockEvents.clear();
        st.outEvents.clear();
    }
    const double clock0 = launchClock(p, node, pos);
    const ClipChainInput in =
        transport.playing ? clipChainInput(node, tc.player) : ClipChainInput{};
    // Entered (ADR-0096 M5, G1): the incoming clip's chain from its entry,
    // one grid interval before its input switches, running on silence; a
    // chain already running (a relaunch) goes on as it is.
    const PendingSwitch& entry = node.launch.entry;
    const bool entered = transport.playing && !in.on && entry.on &&
                         entry.action.kind == LaunchState::Kind::Clip &&
                         entry.action.player == tc.player;
    if (!transport.playing || (!in.on && !entered && !clipChainHeard(node, tc.player, clock0))) {
        skipModulation(tc.chain);
        tc.active = false;
        tc.inputPlayer = -1;
        tc.inputAnchor = INT64_MIN;
        return true;
    }
    const bool starting = !tc.active;
    if (!tc.active) {
        restartTakeChain(tc, self);
        tc.delay.clear(static_cast<std::uint32_t>(tc.delay.l.size()));
        tc.delayAt = 0;
        tc.inputPlayer = -1;
        tc.inputAnchor = INT64_MIN;
        tc.releaseHeld = false;
    }
    const ClipPlayer& pl = node.players[static_cast<std::size_t>(tc.player)];
    const std::int64_t lead = node.launchLead;
    const int inputPlayer = in.on ? tc.player : -1;
    const std::int64_t inputAnchor = in.on ? in.anchorSample : INT64_MIN;
    const bool switched = inputPlayer != tc.inputPlayer || inputAnchor != tc.inputAnchor;
    tc.buf.clear(n);
    if (!pl.midi) clipChainAudio(p, node, tc, in, pos, lead, loop, n, tc.buf);
    if (tc.noteTarget >= 0 && pl.midi) {
        Stage& target = tc.chain[static_cast<std::size_t>(tc.noteTarget)];
        if (!stageQuarantined(target)) {
            // What it held ends where its input switched (heard at the switch),
            // or at a wrap it did not run ahead of.
            const bool wrapped = tc.releaseHeld && lead == 0;
            if ((switched && tc.inputPlayer >= 0) || wrapped) {
                releaseVoices(target, true);
                tc.held.fill(0);
            }
            // On a playrate plan its first frame reaches back to a new anchor.
            const ClipWindow from = switched   ? ClipWindow::Anchor
                                    : starting ? ClipWindow::Here
                                               : ClipWindow::After;
            clipChainMidi(p, node, tc.player, in, pos, lead, loop, n, target, from);
        }
    }
    tc.releaseHeld = false;
    tc.inputPlayer = inputPlayer;
    tc.inputAnchor = inputAnchor;
    // Its plug-ins' envelopes, in clip time (C2), on each stage's input side,
    // then their modulation on the node's grid (ADR-0096 M5; a lane bound to
    // a route reads its sum through the plan, R3).
    for (Stage& st : tc.chain) {
        const ClipLaneSource source{&p, &node, tc.player, in, pos, lead - st.before, loop};
        automateStage(st, pos, n, time::samplesAt(p.startSeconds, p.rate), &p, &source,
                      &node.midiSortScratch);
        modulateStage(p, st, pos, n, time::samplesAt(p.startSeconds, p.rate), self,
                      &node.midiSortScratch);
    }
    if (!runTakeChain(p, tc, pos, n, transport, self)) return false;
    const bool enveloped = tc.volume.active() || tc.pan.active() || tc.mute.active();
    const std::size_t d = tc.delay.l.size();
    Stereo& into = node.postItems ? node.items : node.sum;  // ADR-0057
    for (std::uint32_t i = 0; i < n; ++i) {
        float l = tc.buf.l[i], r = tc.buf.r[i];
        if (d > 0) {  // back to the switch: the lead less its own latency
            std::swap(l, tc.delay.l[tc.delayAt]);
            std::swap(r, tc.delay.r[tc.delayAt]);
            tc.delayAt = tc.delayAt + 1 == d ? 0 : tc.delayAt + 1;
        }
        // The song position heard at this frame (fractional under a rate).
        const double song = launchClock(p, node, pos + i);
        double g = launchWeight(node, tc.player, song);
        if (g == 0.0) continue;
        g *= clipChainFade(node, tc.player, song);  // its own fades, after the chain (S3 C)
        double gl = tc.gainL, gr = tc.gainR;
        std::int64_t ticks = 0;
        if (enveloped && clipChainTicks(p, node, tc.player, song, ticks)) {
            if (tc.volume.active()) g *= dbToGain(tc.volume.at(ticks));
            if (tc.mute.active() && tc.mute.at(ticks) >= .5) g = 0.0;
            if (tc.pan.active()) {
                const auto [sl, sr] = balanceSides(tc.pan.at(ticks) / 100.0);
                gl *= sl;
                gr *= sr;
            }
        }
        into.l[i] += static_cast<float>(static_cast<double>(l) * gl * g);
        into.r[i] += static_cast<float>(static_cast<double>(r) * gr * g);
    }
    return true;
}

}  // namespace

bool processTake(Plan& p, Node& node, TakeChain& tc, std::int64_t pos, std::uint32_t n,
                 const host::Transport& transport, const void* self,
                 const LoopRange* loop) SUPPLE_RT {
    if (tc.clipChain) return processClipChain(p, node, tc, pos, n, transport, self, loop);
    for (Stage& st : tc.chain) {
        st.blockEvents.clear();
        st.outEvents.clear();
    }
    tc.buf.clear(n);
    if (p.rateEnabled && transport.playing && tc.clip >= 0)
        playClip(p, node.clips[static_cast<std::size_t>(tc.clip)], tc.buf, pos, n, tc.latency,
                 node.live);
    // The chain is entered one grid interval before its input reaches the
    // item (ADR-0096 M5, F1): the grid point at or before the onset is then
    // in a block it runs, whatever the block size, so its modulation and its
    // lanes' first values reach the onset alike in every run.
    const std::int64_t entry = kAutomationStep;
    const double inputEnd = mappedAt(p, node.live, pos + n + tc.latency + entry, node.itemShift);
    const double outputStart = mappedAt(p, node.live, pos, node.itemShift);
    bool intersects = inputEnd > double(tc.start) && outputStart < double(tc.end);
    // Unity, looping, a chain running ahead: its input reaches the loop end
    // that much early, at `wrapAt`, and runs on from the loop start (its
    // notes: unityTakeEvents), so what starts there sounds on time after the
    // output wraps, as through the playrate path's timeline phase.
    const std::int64_t ahead = tc.latency - node.itemShift;
    const std::int64_t loopLength = loop ? loop->end - loop->start : 0;
    const bool early = !p.rateEnabled && loop && loop->active() && ahead > 0 &&
                       ahead < loopLength && pos < loop->end;
    const std::int64_t wrapAt =
        early ? loop->end - ahead : std::numeric_limits<std::int64_t>::max();
    if (early && pos + n + entry > wrapAt)
        intersects = intersects || (pos + n + tc.latency + entry - loopLength > tc.start &&
                                    std::max(pos, wrapAt) + tc.latency - loopLength < tc.end);
    if (p.rateEnabled) {
        const auto& clock = *p.timelines[node.live ? 1 : 0];
        const double from = clock.phase(pos - node.itemShift);
        const double to = clock.phase(pos + n + tc.latency + entry - node.itemShift);
        const double start = double(tc.start - node.itemShift),
                     end = double(tc.end - node.itemShift);
        const double firstEnd = clock.looping() ? std::min(end, clock.loopEnd()) : end;
        intersects = start < firstEnd && to > start && from < firstEnd;
        if (!intersects && clock.looping() && end > clock.loopStart() && start < clock.loopEnd()) {
            const double a = std::max(start, clock.loopStart()), b = std::min(end, clock.loopEnd());
            const double cycle = std::max(1., std::floor((from - b) / clock.cycleLength()) + 1);
            intersects =
                to > a + cycle * clock.cycleLength() && from < b + cycle * clock.cycleLength();
        }
    }
    // Wrapped early for a loop that is gone before the output reached its
    // end (the callback's executor takes a loop edit without a locate; the
    // anticipative one restarts its epoch): a locate here, which also ends
    // the loop start's notes it took.
    if (!p.rateEnabled && tc.aheadFrom != std::numeric_limits<std::int64_t>::min() &&
        !(loop && loop->active() && tc.aheadLoop == std::pair{loop->start, loop->end}))
        locateTake(node, tc, pos, false, false);
    if (!transport.playing || !intersects) {
        skipModulation(tc.chain);
        tc.active = false;
        return true;
    }
    if (!tc.active) restartTakeChain(tc, self);
    if (!p.rateEnabled) tc.buf.clear(n);
    if (!p.rateEnabled && tc.clip >= 0)
        playClip(p, node.clips[static_cast<std::size_t>(tc.clip)], tc.buf, pos, n, tc.latency,
                 node.live, wrapAt, loopLength);
    if (tc.noteTarget >= 0) {
        if (tc.releaseHeld) {  // a loop wrap: what is held ends first
            tc.releaseHeld = false;
            releaseVoices(tc.chain[static_cast<std::size_t>(tc.noteTarget)], true);
            tc.held.fill(0);
        } else {
            // A note is over when its input side has left the note's span;
            // past an early wrap (unityTakeEvents) that side is in the next pass.
            auto at =
                static_cast<std::int64_t>(mappedAt(p, node.live, pos, node.itemShift - tc.latency));
            if (!p.rateEnabled && tc.aheadFrom != std::numeric_limits<std::int64_t>::min() &&
                loop && loop->active())
                at -= loop->end - loop->start;
            releaseVoices(tc.chain[static_cast<std::size_t>(tc.noteTarget)], true, true, at);
        }
        if (p.rateEnabled)
            rateEvents(p, node.live, tc.events, tc.chain[static_cast<std::size_t>(tc.noteTarget)],
                       pos, n, node.itemShift - tc.latency, tc.rateEventFresh);
        if (!p.rateEnabled)
            unityTakeEvents(p, node.live, tc, tc.chain[static_cast<std::size_t>(tc.noteTarget)],
                            node.itemShift - tc.latency, pos, n, loop);
    }
    for (Stage& st : tc.chain) {  // then their modulation (ADR-0096 M5, R3)
        automateStage(st, pos, n, time::samplesAt(p.startSeconds, p.rate), &p, nullptr,
                      &node.midiSortScratch);
        modulateStage(p, st, pos, n, time::samplesAt(p.startSeconds, p.rate), self,
                      &node.midiSortScratch);
    }
    if (!runTakeChain(p, tc, pos, n, transport, self)) return false;
    const std::int64_t length = tc.end - tc.start;
    for (std::uint32_t i = 0; i < n; ++i) {
        const std::int64_t t = pos + i;
        const auto* clock = p.rateEnabled ? p.timelines[node.live ? 1 : 0].get() : nullptr;
        const double origin = clock ? clock->origin() : 0;
        const double mapped =
            clock ? clock->absolutePosition(t - node.itemShift) + double(node.itemShift)
                  : double(t);
        const double start = double(tc.start) + origin, end = double(tc.end) + origin;
        if (mapped < start || mapped >= end) continue;
        const double k = mapped - start;
        double g = 1.0;
        if (tc.fadeIn > 0 && k < tc.fadeIn)
            g *= model::fadeGain(tc.fadeInShape, tc.fadeInCurve,
                                 static_cast<double>(k) / static_cast<double>(tc.fadeIn));
        if (tc.fadeOut > 0 && k >= length - tc.fadeOut)
            g *= model::fadeGain(tc.fadeOutShape, tc.fadeOutCurve,
                                 static_cast<double>(length - k) / static_cast<double>(tc.fadeOut));
        if (tc.volume.active()) g *= dbToGain(tc.volume.at(t));
        if (tc.mute.active() && tc.mute.at(t) >= .5) g = 0.0;
        if (node.arrangementGain) g *= double(node.arrangementGain[i]);  // the clip launcher's
        double l = tc.gainL * g, r = tc.gainR * g;
        if (tc.pan.active()) {
            const auto [pl, pr] = balanceSides(tc.pan.at(t) / 100.0);
            l *= pl;
            r *= pr;
        }
        Stereo& into = node.postItems ? node.items : node.sum;  // ADR-0057
        into.l[i] += static_cast<float>(static_cast<double>(tc.buf.l[i]) * l);
        into.r[i] += static_cast<float>(static_cast<double>(tc.buf.r[i]) * r);
    }
    return true;
}

}  // namespace supple::engine::detail

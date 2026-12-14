// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <cassert>

#include "plan.h"
#include "supple/dsp/dsp.h"
#include "supple/model/fade_shape.h"

namespace supple::engine::detail {
namespace {
struct Source {
    const Clip& clip;
    const PlayrateTimeline& timeline;
    // The clip launcher's cut (Clip::gateFrom), song samples; none on a
    // stretch converter, whose history must run on.
    std::int64_t gateFrom = INT64_MIN, gateUntil = INT64_MAX;
    const float* fetch(std::size_t channel, std::int64_t first,
                       std::span<float> scratch) const SUPPLE_RT {
        const auto& data = clip.data->channels[channel];
        const auto size = static_cast<std::int64_t>(data.size());
        // A frame of the source, or -1 for silence: outside the item's span
        // the converter reads nothing (its trimmed media is not on the
        // timeline). A loop wrap keeps the converter's history (ADR-0045):
        // past the seam it reads the loop end's material, silent here when
        // the item had ended there, as before the item on the first pass.
        auto frameAt = [&](std::int64_t frame) -> std::int64_t {
            const double project = double(frame - clip.offset + clip.start - clip.deviceShift);
            const double song = timeline.wrapped(project);
            if (song < double(gateFrom) || song >= double(gateUntil)) return -1;
            frame += static_cast<std::int64_t>(std::llround(song - project));
            const auto k = frame - clip.offset;  // within the item
            if (k < 0 || k >= clip.length) return -1;
            if (clip.loop && size > 0) frame = (frame % size + size) % size;
            return frame;
        };
        const auto begin = frameAt(first);
        const auto last = frameAt(first + static_cast<std::int64_t>(scratch.size()) - 1);
        if (begin >= 0 && last < size &&
            last == begin + static_cast<std::int64_t>(scratch.size()) - 1)
            return data.data() + begin;
        for (std::size_t i = 0; i < scratch.size(); ++i) {
            const auto frame = frameAt(first + static_cast<std::int64_t>(i));
            scratch[i] = frame >= 0 && frame < size ? data[static_cast<std::size_t>(frame)] : 0;
        }
        return scratch.data();
    }
    static const float* read(const void* ctx, std::size_t channel, std::int64_t first,
                             std::span<float> scratch) noexcept {
        return static_cast<const Source*>(ctx)->fetch(channel, first, scratch);
    }
    RateSource reader() const { return {this, read, clip.data->channelCount()}; }
};

double sourcePosition(const Clip& clip, const PlayrateTimeline& timeline,
                      std::int64_t signalDevice) SUPPLE_RT {
    return timeline.absolutePhase(signalDevice) -
           (double(clip.start - clip.deviceShift) + timeline.origin()) + double(clip.offset);
}

bool processQuantum(RateClipState& state, const Clip& clip, const PlayrateTimeline& timeline,
                    std::int64_t q) SUPPLE_RT {
    Source source{clip, timeline};
    if (!state.preserve) {
        source.gateFrom = clip.gateFrom;
        source.gateUntil = clip.gateUntil;
    }
    state.gateFrom = source.gateFrom;
    state.gateUntil = source.gateUntil;
    // Its furthest read lies within the prepared window (rateReserve).
    assert(timeline.holds(q + kRateQuantum + (state.preserve ? state.stretch->lookahead() : 0)));
    bool ok;
    if (state.preserve) {
        const double end =
            sourcePosition(clip, timeline, q + kRateQuantum + state.stretch->lookahead()) +
            state.stretch->analysisLookahead();
        ok = state.primed && state.stretch->process(source.reader(), end, state.pointers);
    } else {
        std::array<double, kRateQuantum + 1> positions;
        for (std::size_t j = 0; j < positions.size(); ++j)
            positions[j] = sourcePosition(clip, timeline, q + static_cast<std::int64_t>(j));
        ok = state.tape.process(source.reader(), positions, state.pointers);
    }
    state.failed |= !ok;
    if (!ok)
        for (auto& channel : state.output) channel.fill(0);
    state.quantum = q;
    return ok;
}

bool primeClip(RateClipState& state, const Clip& clip, PlayrateTimeline& timeline,
               std::int64_t device) {
    state.quantum = INT64_MIN;
    if (!state.preserve) return true;
    Source source{clip, timeline};
    const int latency = state.stretch->lookahead();
    assert(timeline.holds(device + latency));  // its last prime's read
    const int quanta = (latency + kRateQuantum - 1) / kRateQuantum;
    const int extra = quanta * kRateQuantum - latency;
    const double start = sourcePosition(clip, timeline, device - extra);
    state.stretch->seek(source.reader(), start + extra, 1.);
    for (int q = 1; q <= quanta; ++q) {
        const auto at = device - quanta * kRateQuantum + q * kRateQuantum + latency;
        const double end = sourcePosition(clip, timeline, at) + state.stretch->analysisLookahead();
        if (!state.stretch->primeTo(source.reader(), end)) return false;
    }
    state.primed = true;
    return true;
}
}  // namespace

std::int64_t quantumAt(const Plan& p, std::int64_t pos) SUPPLE_RT {
    const auto offset = pos - p.rateOrigin;
    auto q = offset / kRateQuantum;
    if (offset < 0 && offset % kRateQuantum != 0) --q;
    return p.rateOrigin + q * kRateQuantum;
}

void prepareRateWindow(Plan& p, std::int64_t pos, std::uint32_t frames, NodeClass cls,
                       const LoopRange* loop) SUPPLE_RT {
    if (!p.rateEnabled) return;
    for (int c = 0; c < 2; ++c) {
        if (!inClass(cls, c == 1)) continue;
        auto& timeline = *p.timelines[static_cast<std::size_t>(c)];
        if (loop) timeline.loop(double(loop->start), double(loop->end), loop->active());
        const auto end = pos + frames + rateReserve(p, pos);
        timeline.ensure(end);
        if (p.previousTimelines[static_cast<std::size_t>(c)])
            p.previousTimelines[static_cast<std::size_t>(c)]->ensure(end);
    }
}

Status prepareRateSources(Plan& p, std::int64_t device, double timeline, const LoopRange* loop) {
    if (!p.rateEnabled) return {};
    p.rateOrigin = device;
    p.rateControlsChanged = false;
    p.rateSwitchDevice = p.rateSafeDevice = INT64_MIN;
    for (auto& clock : p.previousTimelines) clock.reset();
    for (auto& node : p.nodes)
        for (auto& clip : node.clips) clip.rateState->previous.reset();
    for (auto& clock : p.timelines) clock->reset(device, timeline);
    prepareRateWindow(p, device, p.block, NodeClass::All, loop);
    return primeRateSources(p, device);
}

Status primeRateSources(Plan& p, std::int64_t device) {
    dsp::DenormalGuard denormals;
    if (!p.rateEnabled) return {};
    // A changed trajectory primes its sources at the switch, which can lie
    // the previous plan's source lead ahead: its window starts there.
    prepareRateWindow(p, p.rateControlsChanged ? p.rateSwitchDevice : device, p.block,
                      NodeClass::All);
    for (std::size_t c = 0; c < 2; ++c) p.rateControl[c] = p.timelines[c]->snapshot(device);
    const auto commonStart = quantumAt(p, device - p.rateSourceBehind);
    for (auto& node : p.nodes) {
        auto& clock = *p.timelines[node.live ? 1 : 0];
        for (auto& clip : node.clips) {
            auto& state = *clip.rateState;
            const auto ahead =
                clip.takeChain >= 0
                    ? node.takeChains[static_cast<std::size_t>(clip.takeChain)].latency
                    : 0;
            const auto first = quantumAt(p, device + ahead - clip.deviceShift);
            const auto start = p.rateControlsChanged ? p.rateSwitchDevice : commonStart;
            if (!primeClip(state, clip, clock, start))
                return Error("playrate.trajectory",
                             "source priming exceeds the supported trajectory", {},
                             "restore a 0.25..4 rate envelope and seek again");
            if (!p.rateControlsChanged && state.preserve)
                for (auto q = start; q < first; q += kRateQuantum)
                    if (!processQuantum(state, clip, clock, q))
                        return Error("playrate.trajectory",
                                     "source preroll exceeds the supported trajectory", {},
                                     "seek again");
            if (state.previous) {
                auto& old = *p.previousTimelines[node.live ? 1 : 0];
                if (!primeClip(*state.previous, clip, old, commonStart))
                    return Error("playrate.trajectory", "previous source priming failed", {},
                                 "seek again");
                if (state.previous->preserve)
                    for (auto q = commonStart; q < first; q += kRateQuantum)
                        if (!processQuantum(*state.previous, clip, old, q))
                            return Error("playrate.trajectory", "previous source preroll failed",
                                         {}, "seek again");
            }
        }
    }
    p.ratePrepared = true;
    return {};
}

std::uint32_t rateUntil(Plan& p, std::int64_t pos, std::uint32_t frames, const LoopRange& loop,
                        NodeClass cls) SUPPLE_RT {
    if (!p.rateEnabled) return loop.until(pos, frames);
    const auto offset = static_cast<std::uint64_t>(pos - p.rateOrigin) & 63;
    frames = std::min(frames, static_cast<std::uint32_t>(64 - offset));
    prepareRateWindow(p, pos, frames, cls, &loop);
    return p.timelines[cls == NodeClass::Live ? 1 : 0]->untilWrap(pos, frames);
}
bool rateWrapped(const Plan& p, std::int64_t from, std::int64_t to, const LoopRange& loop,
                 bool live) SUPPLE_RT {
    if (!p.rateEnabled) return loop.next(from, to) != to;
    const auto& clock = *p.timelines[live ? 1 : 0];
    return clock.cycle(clock.phase(from)) != clock.cycle(clock.phase(to));
}
RateAdoption rateAdoption(const Plan& p, const Plan* previous, std::int64_t stream,
                          std::uint64_t epoch, bool playing) SUPPLE_RT {
    if (p.handEpoch > epoch) return RateAdoption::Wait;
    if (!p.ratePrepared || p.handEpoch != epoch) return RateAdoption::Reseek;
    if (p.rateSeekSequence != 0 || !playing) return RateAdoption::Ready;
    // The consumed clock can name an older unity plan than the renderer runs
    // (unity plans publish no trajectory of their own); between unity plans
    // the identity trajectory is the same, so either is the predecessor.
    const bool predecessor = p.rateFromGeneration == (previous ? previous->generation : 0) ||
                             (p.rateFromUnity && (!previous || !previous->rateEnabled));
    if (stream > p.handAt || !predecessor) return RateAdoption::Reseek;
    return stream == p.handAt ? RateAdoption::Ready : RateAdoption::Wait;
}

namespace {
// The first quantum from `from` where `old` rests at `rate`: the previous
// plan's scalar edits applied and no ramp, hold or glide under way. It looks
// at most half the ring past `device`, which keeps the hand's history.
std::int64_t restingFrom(const Plan& p, const Plan& previous, PlayrateTimeline& old,
                         std::int64_t device, std::int64_t from) {
    for (const auto& edit : previous.scalarHistory)
        from = std::max(from, quantumAt(p, edit.device + kRateQuantum));
    const auto limit = device + static_cast<std::int64_t>(old.capacity() / 2);
    const double rate = p.masterPlayrate.rate;
    for (auto q = from; q < limit; q += kRateQuantum) {
        old.ensure(q);
        const auto clock = old.snapshot(q).clock;
        if (clock.scalar == rate && clock.target == rate && clock.rampAt >= clock.rampFrames &&
            clock.waitFrames == 0 && old.rate(q) == rate)
            return q;
    }
    return std::max(from, quantumAt(p, limit));
}
}  // namespace

Status configureRateTransition(Plan& p, Plan* previous, PlayrateTimeline& old,
                               std::int64_t device) {
    if (previous && previous->rateEnabled &&
        (p.masterPlayrate.preservePitch || previous->masterPlayrate.preservePitch)) {
        // Moving an existing stretch source in compensated device time needs
        // its past converter state, not just past clock samples. Independent
        // priming would shift its phase relative to unchanged linked sources.
        for (const auto& node : p.nodes)
            for (const auto& clip : node.clips)
                for (const auto& oldNode : previous->nodes) {
                    if (oldNode.id != node.id) continue;
                    for (const auto& oldClip : oldNode.clips) {
                        if (oldClip.item != clip.item || oldClip.take != clip.take ||
                            oldClip.data != clip.data)
                            continue;
                        const auto before =
                            (oldClip.takeChain >= 0
                                 ? oldNode.takeChains[static_cast<std::size_t>(oldClip.takeChain)]
                                       .latency
                                 : 0) -
                            oldClip.deviceShift;
                        const auto after =
                            (clip.takeChain >= 0
                                 ? node.takeChains[static_cast<std::size_t>(clip.takeChain)].latency
                                 : 0) -
                            clip.deviceShift;
                        if (before != after)
                            return Error(
                                "playrate.history",
                                "a compensated stretch source needs fresh converter history", {},
                                "prepare a fresh seek at the consumed position");
                    }
                    break;
                }
    }
    // A changed trajectory, or the same one read by other converters (stretch
    // or tape, Plan::rateStretch), switches sources: this plan's own take
    // over at rateSwitchDevice, crossfaded from the previous plan's
    // (carryRateSources). Other converters alone keep the trajectory: its
    // clock and the scalar edits still ahead play on, once.
    const bool controls =
        !previous || !previous->rateEnabled || p.masterPlayrate.rate != previous->requestedScalar ||
        p.masterPlayrate.preservePitch != previous->masterPlayrate.preservePitch ||
        p.timelines[0]->points() != old.points();
    const bool changed = controls || p.rateStretch != previous->rateStretch;
    p.rateControlsChanged = changed;
    const auto ahead = std::max(p.rateSourceAhead, previous ? previous->rateSourceAhead : 0);
    p.rateSwitchDevice = changed ? quantumAt(p, device + ahead + 63) : previous->rateSwitchDevice;
    // Keeping the pitch, tape reads only at rest at 1.0, where this plan was
    // compiled (leaving 1.0 prepares stretch: Engine::applyScalarRate). A
    // knob's glide to 1.0 still under way ends on the previous plan's
    // stretch converters, and tape takes over once the rate rests.
    if (changed && !controls && !p.rateStretch)
        p.rateSwitchDevice = restingFrom(p, *previous, old, device, p.rateSwitchDevice);
    // Launched audio under stretch on either side (S3 step D4, round 145 A1):
    // an outgoing reading may still read the old trajectory through its
    // switch crossfade, 240 song samples, at the slowest rate.
    const auto stretchedAudio = [](const Plan& plan) {
        if (!plan.rateStretch) return false;
        for (const Node& node : plan.nodes)
            for (const ClipPlayer& pl : node.players)
                if (!pl.midi) return true;
        return false;
    };
    std::int64_t keep = p.smoothFrames;
    if (stretchedAudio(p) || (previous && stretchedAudio(*previous)))
        for (const Node& node : p.nodes)
            keep = std::max<std::int64_t>(
                keep, static_cast<std::int64_t>(
                          std::ceil(double(node.launchFadeFrames) / model::kMinPlayrate)));
    // An unchanged trajectory keeps its switch (none after a seek). The
    // previous trajectory is read until this plan's latest source has played
    // the crossfade: later than the previous plan's, when this one delays a
    // source more.
    const auto safe = p.rateSwitchDevice == INT64_MIN
                          ? INT64_MIN
                          : p.rateSwitchDevice + keep + p.rateSourceBehind + 64;
    p.rateSafeDevice = changed ? safe : std::max(previous->rateSafeDevice, safe);
    // Prepared fallbacks for newly added/replaced sources, while the previous
    // trajectory is still read (playRateClip: through the switch's crossfade,
    // from the earliest source frame this plan plays), by the previous plan's
    // converters (a plan's are its own kind from its switch on). Existing
    // sources transfer their running converters at the executor's adoption
    // boundary.
    const bool mode = previous && previous->rateStretch;
    const bool read = changed || device - p.rateSourceBehind < p.rateSwitchDevice + p.smoothFrames;
    std::int64_t fallbacks = 0;
    for (auto& node : p.nodes)
        for (auto& clip : node.clips) {
            auto& fallback = clip.rateState->previous;
            fallback.reset();
            if (!read) continue;
            fallback = std::make_unique<RateClipState>(clip.data->channelCount(), p.rate, mode);
            if (fallback->stretch)
                fallbacks = std::max<std::int64_t>(fallbacks, fallback->stretch->lookahead());
        }
    // Inherited converters read as far ahead as in the plan that prepared
    // them (rateReserve). Unchanged controls and converters carry the
    // previous plan's running ones on (carryRateSources, carryLaunchReaders):
    // its items' are of this plan's kind, in its own horizon, but a retiring
    // launch has no reader of its own here (addRetiring). Until the safe
    // frame its outgoing ones and the fallbacks read on as well.
    if (!changed && stretchedAudio(*previous))
        p.rateHorizon = std::max(p.rateHorizon, previous->rateHorizon);
    const auto outgoing = !previous ? 0
                          : changed ? previous->rateHorizon
                                    : previous->rateCrossHorizon;
    p.rateCrossHorizon = std::max({p.rateHorizon, outgoing, fallbacks});
    const auto wait = changed ? static_cast<std::uint32_t>(p.rateSwitchDevice - device) : 0;
    const auto first = device - p.rateDeviceMargin - 64;
    const auto last = device + wait + p.block + rateReserve(p, device);
    // Check before advancing the old ring: a large latency jump must not evict
    // the trajectory still used by playback while its replacement is prepared.
    if (last - first >= static_cast<std::int64_t>(old.capacity()) ||
        device - first >
            static_cast<std::int64_t>(std::min(old.capacity(), p.timelines[0]->capacity()) / 2) ||
        !old.hasHistory(first, device))
        return Error("playrate.history", "the changed graph needs unavailable clock history", {},
                     "prepare a fresh seek at the consumed position");
    old.ensure(last);
    p.scalarHistory.clear();
    if (previous)
        for (const auto& edit : previous->scalarHistory)
            if (edit.device > device) p.scalarHistory.push_back(edit);
    // Leaving 1.0 for a scalar rate in the same mode, from the unity bypass or a
    // preserve-pitch plan compiled at 1.0 (Engine::loadScalarRate), is a knob
    // move: glide as live knob moves do, not in 10 ms. The rate holds 1.0
    // through the converter crossfade, so both sources agree while both play.
    const bool knob = previous && p.timelines[0]->points().empty() && old.points().empty() &&
                      (!previous->rateEnabled || previous->requestedScalar == 1) &&
                      p.masterPlayrate.preservePitch == previous->masterPlayrate.preservePitch;
    const auto ramp = knob ? scalarRampFrames(p.rate) : p.smoothFrames;
    const auto smoothing = knob ? scalarSmoothingFrames(p.rate) : 0u;
    // A retried preparation (prepareRatePlan) adopts again: the timelines
    // drop what an earlier attempt queued (PlayrateTimeline::adopt), and the
    // history still ahead is queued once, from here.
    p.scalarPublication->latest = ScalarPublication::kUnresolved;
    for (std::size_t c = 0; c < 2; ++c) {
        p.timelines[c]->adopt(old, device, ramp, wait, controls, smoothing);
        const auto& prior = old;
        p.previousTimelines[c] = std::make_unique<PlayrateTimeline>(
            old.capacity(), prior.snapshot(device).clock.target, prior.points());
        p.previousTimelines[c]->adopt(prior, device, 0, 0, false);
        // Historical edits, already placed: sequence 0 plays them as queued.
        // The plan's own edits are proposed after them (applyScalarRate).
        for (auto edit : p.scalarHistory) {
            edit.sequence = 0;
            p.previousTimelines[c]->scalarEdits.push(edit);
            if (controls) continue;
            p.timelines[c]->scalarEdits.push(edit);
            p.scalarPublication->latest = std::max(p.scalarPublication->latest, edit.device);
        }
    }
    if (controls) p.scalarHistory.clear();
    return primeRateSources(p, device);
}

void carryRateSources(Plan& from, Plan& to, NodeClass cls) SUPPLE_RT {
    if (!from.rateEnabled || !to.rateEnabled || to.rateSeekSequence != 0) return;
    for (auto& oldNode : from.nodes) {
        if (!inClass(cls, oldNode.live)) continue;
        Node* const found = findNode(to, oldNode.id);
        if (!found) continue;
        Node& node = *found;
        // Launched audio's stretch converters (S3 step D), as the items'.
        if (!to.rateControlsChanged)
            carryLaunchReaders(oldNode, node);
        else
            carryLaunchAcross(to, oldNode, node);
        for (auto& old : oldNode.clips)
            for (auto& clip : node.clips) {
                if (old.item != clip.item || old.take != clip.take || old.data != clip.data ||
                    old.offset != clip.offset ||
                    old.start - old.deviceShift != clip.start - clip.deviceShift ||
                    old.loop != clip.loop)
                    continue;
                const auto oldAhead =
                    old.takeChain >= 0
                        ? oldNode.takeChains[static_cast<std::size_t>(old.takeChain)].latency
                        : 0;
                const auto newAhead =
                    clip.takeChain >= 0
                        ? node.takeChains[static_cast<std::size_t>(clip.takeChain)].latency
                        : 0;
                if (oldAhead - old.deviceShift != newAhead - clip.deviceShift) continue;
                if (!to.rateControlsChanged)
                    clip.rateState.swap(old.rateState);
                else if (clip.rateState->previous) {
                    clip.rateState->previous.swap(old.rateState);
                    // Retire the completed fade through the old plan. These
                    // swaps never destroy a converter on an audio executor.
                    if (clip.rateState->previous->previous)
                        clip.rateState->previous->previous.swap(old.rateState->previous);
                }
                break;
            }
    }
}

namespace {
// A tape quantum read under another cut than the clip's now (a stretch
// converter's is never read again: its history runs on).
bool stale(const RateClipState& state, const Clip& clip) SUPPLE_RT {
    return !state.preserve &&
           (state.gateFrom != clip.gateFrom || state.gateUntil != clip.gateUntil);
}
}  // namespace

void playRateClip(Plan& p, Clip& clip, Stereo& into, std::int64_t pos, std::uint32_t frames,
                  std::int64_t ahead, bool live) SUPPLE_RT {
    auto& selected = *clip.rateState;
    auto& clock = *p.timelines[live ? 1 : 0];
    const auto channels = clip.data->channelCount();
    if (channels == 0 || !frames) return;
    const auto start = double(clip.start - clip.deviceShift) + clock.origin();
    const auto first = pos + ahead - clip.deviceShift;
    // Tape has no history. A linear pass that misses the item needs no
    // reads at all. Stretch still needs every quantum to stay in phase.
    if (!selected.preserve && !(selected.previous && selected.previous->preserve) &&
        !clock.looping() &&
        (clock.absolutePosition(first + frames - 1) < start ||
         clock.absolutePosition(first) - start >= double(clip.length)))
        return;
    for (std::uint32_t i = 0; i < frames; ++i) {
        const auto device = first + i;
        const double k = clock.absolutePosition(device) - start;
        const bool inside = k >= 0 && k < double(clip.length);
        const bool before = selected.previous && device < p.rateSwitchDevice;
        auto& state = before ? *selected.previous : selected;
        if (!inside && !state.preserve) continue;
        const auto q = quantumAt(p, device);
        auto& trajectory = before ? *p.previousTimelines[live ? 1 : 0] : clock;
        if (q != state.quantum || stale(state, clip)) processQuantum(state, clip, trajectory, q);
        if (!inside) continue;
        const auto index = static_cast<std::size_t>(device - q);
        float left = state.output[0][index], right = state.output[channels > 1 ? 1 : 0][index];
        if (!before && selected.previous && device < p.rateSwitchDevice + p.smoothFrames) {
            auto& old = *selected.previous;
            if (q != old.quantum || stale(old, clip))
                processQuantum(old, clip, *p.previousTimelines[live ? 1 : 0], q);
            const float mix =
                static_cast<float>(double(device - p.rateSwitchDevice) / p.smoothFrames);
            left = old.output[0][index] + mix * (left - old.output[0][index]);
            right = old.output[channels > 1 ? 1 : 0][index] +
                    mix * (right - old.output[channels > 1 ? 1 : 0][index]);
        }
        switch (clip.mode) {
            case model::ChannelMode::Normal:
                break;
            case model::ChannelMode::ReverseStereo:
                std::swap(left, right);
                break;
            case model::ChannelMode::MonoMix:
                left = right = .5f * (left + right);
                break;
            case model::ChannelMode::Left:
                right = left;
                break;
            case model::ChannelMode::Right:
                left = right;
                break;
        }
        double fade = 1.;
        if (clip.fadeIn > 0 && k < double(clip.fadeIn))
            fade *= model::fadeGain(clip.fadeInShape, clip.fadeInCurve, k / double(clip.fadeIn));
        if (clip.fadeOut > 0 && k >= double(clip.length - clip.fadeOut))
            fade *= model::fadeGain(clip.fadeOutShape, clip.fadeOutCurve,
                                    (double(clip.length) - k) / double(clip.fadeOut));
        into.l[i] += static_cast<float>(double(left) * clip.gainL * fade);
        into.r[i] += static_cast<float>(double(right) * clip.gainR * fade);
    }
}

}  // namespace supple::engine::detail

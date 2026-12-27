// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <algorithm>
#include <cassert>
#include <cmath>
#include <map>
#include <utility>

#include "launcher/clip_launch.h"
#include "playback/plan.h"
#include "playback/plan_process.h"
#include "playback/plan_takes.h"
#include "playrate/rate_sources.h"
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
    Miss miss = Miss::Silence;
    const RecordedReading* recorded = nullptr;  // read instead of the clip's audio
    // The same for one read as it was recorded, by `frame` of its own audio. The converter reads
    // its frames alone, none between them, and a frame may be half a one off (recordedFrame).
    std::int64_t recordedAt(std::int64_t frame) const SUPPLE_RT {
        const double project = (double(frame) - recorded->offset) / recorded->speed +
                               double(clip.start - clip.deviceShift);
        const double song = timeline.wrapped(project);
        if (song < double(gateFrom) || song >= double(gateUntil)) return -1;
        const double k = song - double(clip.start - clip.deviceShift);
        if (k <= -1 || k >= double(clip.length) + 1) return -1;
        // A pass is as long as in the audio that is read at any other rate, whose frames are the
        // song's: to a frame its own length.
        const double pass = clip.loop ? double(clip.data->frames()) : 0;
        const double before = pass > 0 ? std::floor((double(clip.offset) + k) / pass) * pass : 0;
        frame += std::llround((song - project - before) * recorded->speed);
        return pass > 0 ? std::clamp<std::int64_t>(frame, 0, recorded->audio->frames() - 1)
                        : std::max<std::int64_t>(frame, -1);
    }
    const float* fetch(std::size_t channel, std::int64_t first,
                       std::span<float> scratch) const SUPPLE_RT {
        const SourceAudio& data = recorded ? *recorded->audio : *clip.data;
        const std::int64_t size = data.frames();
        // A frame of the source, or -1 for silence: outside the item's span
        // the converter reads nothing (its trimmed media is not on the
        // timeline). A loop wrap keeps the converter's history (ADR-0045):
        // past the seam it reads the loop end's material, silent here when
        // the item had ended there, as before the item on the first pass.
        auto frameAt = [&](std::int64_t frame) -> std::int64_t {
            if (recorded) return recordedAt(frame);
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
            last == begin + static_cast<std::int64_t>(scratch.size()) - 1) {
            const auto run = data.run(channel, begin, miss);
            if (run.data && last < run.to) return run.data + (begin - run.from);
        }
        SourceAudio::Run run;
        for (std::size_t i = 0; i < scratch.size(); ++i) {
            const auto frame = frameAt(first + static_cast<std::int64_t>(i));
            scratch[i] = 0;
            if (frame < 0 || frame >= size) continue;
            if (frame < run.from || frame >= run.to) run = data.run(channel, frame, miss);
            if (run.data) scratch[i] = run.data[frame - run.from];
        }
        return scratch.data();
    }
    static const float* read(const void* ctx, std::size_t channel, std::int64_t first,
                             std::span<float> scratch) noexcept {
        return static_cast<const Source*>(ctx)->fetch(channel, first, scratch);
    }
    RateSource reader() const { return {this, read, clip.data->channels()}; }
};

double sourcePosition(const Clip& clip, const PlayrateTimeline& timeline,
                      std::int64_t signalDevice) SUPPLE_RT {
    return timeline.absolutePhase(signalDevice) -
           (double(clip.start - clip.deviceShift) + timeline.origin()) + double(clip.offset);
}

// The frame of a take's own audio that is played as it was recorded at `device`, and one more with
// each frame after it: the nearest. Halves go down, and with them what rounds to one, or the frame
// would hang on the last bits of the clock.
double recordedFrame(const RecordedReading& recorded, const Clip& clip,
                     const PlayrateTimeline& timeline, std::int64_t device) SUPPLE_RT {
    const double k = sourcePosition(clip, timeline, device) - double(clip.offset);
    return std::ceil(recorded.offset + k * recorded.speed - .5 - 1e-4);
}

bool processQuantum(RateClipState& state, const Clip& clip, const PlayrateTimeline& timeline,
                    std::int64_t q, Miss miss) SUPPLE_RT {
    Source source{clip, timeline};
    source.miss = miss;
    if (state.recorded.audio) source.recorded = &state.recorded;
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
        const double from = source.recorded ? recordedFrame(state.recorded, clip, timeline, q) : 0;
        for (std::size_t j = 0; j < positions.size(); ++j)
            positions[j] = source.recorded
                               ? from + double(j)
                               : sourcePosition(clip, timeline, q + static_cast<std::int64_t>(j));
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
    source.miss = Miss::Wait;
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
    if (!p.rateEnabled) return loopWithin(p, loop ? *loop : LoopRange{}, pos, cls);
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
    const ReadSection reading(p.streams.reader.get());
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
            const auto first = quantumAt(p, device + node.leadOf(clip));
            const auto start = p.rateControlsChanged ? p.rateSwitchDevice : commonStart;
            if (!primeClip(state, clip, clock, start))
                return Error("playrate.trajectory",
                             "source priming exceeds the supported trajectory", {},
                             "restore a 0.25..4 rate envelope and seek again");
            if (!p.rateControlsChanged && state.preserve)
                for (auto q = start; q < first; q += kRateQuantum)
                    if (!processQuantum(state, clip, clock, q, Miss::Wait))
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
                        if (!processQuantum(*state.previous, clip, old, q, Miss::Wait))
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
    if (!p.rateEnabled) return untilPasses(p, loop, pos, frames, cls);
    const auto offset = static_cast<std::uint64_t>(pos - p.rateOrigin) & 63;
    frames = std::min(frames, static_cast<std::uint32_t>(64 - offset));
    prepareRateWindow(p, pos, frames, cls, &loop);
    const PlayrateTimeline& timeline = *p.timelines[cls == NodeClass::Live ? 1 : 0];
    for (const std::int64_t shift : p.passShifts) frames = timeline.untilWrap(pos - shift, frames);
    if (timeline.looping())
        for (const Node& n : p.nodes)
            if (inClass(cls, n.live)) frames = untilLeft(p, n, pos, frames);
    return frames;
}
bool rateWrapped(const Plan& p, std::int64_t from, std::int64_t to, bool live) SUPPLE_RT {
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
// Whether a stretched item of `previous` plays on in `p` at another lead.
// Moving it in compensated device time needs its past converter state, not just
// past clock samples: priming it alone would shift its phase against unchanged
// linked sources.
bool stretchLeadMoved(const Plan& p, const Plan& previous) {
    if (!previous.rateEnabled ||
        !(p.masterPlayrate.preservePitch || previous.masterPlayrate.preservePitch))
        return false;
    for (const Node& node : p.nodes) {
        const auto was = std::find_if(previous.nodes.begin(), previous.nodes.end(),
                                      [&](const Node& n) { return n.id == node.id; });
        if (was == previous.nodes.end()) continue;
        for (const Clip& clip : node.clips)
            for (const Clip& old : was->clips)
                if (old.item == clip.item && old.take == clip.take &&
                    sameAudio(old.data, clip.data) && was->leadOf(old) != node.leadOf(clip))
                    return true;
    }
    return false;
}

// Whether an item of `previous` plays on in `p` that one of the two reads as it was recorded and
// the other doesn't.
bool readsOtherwise(const Plan& p, const Plan& previous) {
    if (!p.readsRecorded && !previous.readsRecorded) return false;
    if (p.readsRecorded != previous.readsRecorded) return true;
    std::map<std::pair<Id, Id>, bool> was;
    for (const Node& node : previous.nodes)
        for (const Clip& clip : node.clips)
            was[{clip.item, clip.take}] = clip.recorded.audio != nullptr;
    for (const Node& node : p.nodes)
        for (const Clip& clip : node.clips)
            if (const auto old = was.find({clip.item, clip.take});
                old != was.end() && old->second != (clip.recorded.audio != nullptr))
                return true;
    return false;
}

// Launched audio under stretch.
bool stretchesPlayers(const Plan& plan) {
    if (!plan.rateStretch) return false;
    for (const Node& node : plan.nodes)
        for (const ClipPlayer& pl : node.players)
            if (!pl.midi) return true;
    return false;
}

// How long the old trajectory is read after a switch: an outgoing launched
// reading may still read it through its switch crossfade, 240 song samples, at
// the slowest rate.
std::int64_t oldTrajectoryKept(const Plan& p, const Plan* previous) {
    std::int64_t keep = p.smoothFrames;
    if (stretchesPlayers(p) || (previous && stretchesPlayers(*previous)))
        for (const Node& node : p.nodes)
            keep = std::max<std::int64_t>(
                keep, static_cast<std::int64_t>(
                          std::ceil(double(node.launchFadeFrames) / model::kMinPlayrate)));
    return keep;
}

// Fallback readers for newly added or replaced sources, by the previous plan's
// converters (`stretch`: a plan's are its own kind from its switch on).
// Existing sources transfer their running converters at the executor's adoption
// boundary. Returns how far ahead they read; without `read`, there are none.
std::int64_t makeFallbacks(Plan& p, bool read, bool stretch) {
    std::int64_t ahead = 0;
    for (auto& node : p.nodes)
        for (auto& clip : node.clips) {
            auto& fallback = clip.rateState->previous;
            fallback.reset();
            if (!read) continue;
            fallback = std::make_unique<RateClipState>(clip.data->channels(), p.rate, stretch);
            if (fallback->stretch)
                ahead = std::max<std::int64_t>(ahead, fallback->stretch->lookahead());
        }
    return ahead;
}
}  // namespace

Status configureRateTransition(Plan& p, Plan* previous, PlayrateTimeline& old,
                               std::int64_t device) {
    if (previous && stretchLeadMoved(p, *previous))
        return Error("playrate.history", "a stretched item moved in time with its latency", {},
                     "stop playback and try again");
    // A changed trajectory, or the same one read otherwise (by stretch or tape,
    // Plan::rateStretch, or as it was recorded, Clip::recorded), switches sources:
    // this plan's own take over at rateSwitchDevice, crossfaded from the previous plan's
    // (carryRateSources). Other converters alone keep the trajectory: its
    // clock and the scalar edits still ahead play on, once.
    const bool controls =
        !previous || !previous->rateEnabled || p.masterPlayrate.rate != previous->requestedScalar ||
        p.masterPlayrate.preservePitch != previous->masterPlayrate.preservePitch ||
        p.timelines[0]->points() != old.points();
    const bool changed =
        controls || p.rateStretch != previous->rateStretch || readsOtherwise(p, *previous);
    p.rateControlsChanged = changed;
    const auto ahead = std::max(p.rateSourceAhead, previous ? previous->rateSourceAhead : 0);
    // Keeping the pitch, a plan compiled at 1.0 reads tape only where the
    // rate rests there (leaving 1.0 prepares stretch: Engine::Impl::applyScalarRate);
    // a knob's glide to 1.0 still under way keeps the stretch converters
    // (Engine::Impl::loadNow), so tape takes over at once, as any switch does.
    p.rateSwitchDevice = changed ? quantumAt(p, device + ahead + 63) : previous->rateSwitchDevice;
    // An unchanged trajectory keeps its switch (none after a seek). The
    // previous trajectory is read until this plan's latest source has played
    // the crossfade: later than the previous plan's, when this one delays a
    // source more.
    const auto safe =
        p.rateSwitchDevice == INT64_MIN
            ? INT64_MIN
            : p.rateSwitchDevice + oldTrajectoryKept(p, previous) + p.rateSourceBehind + 64;
    p.rateSafeDevice = changed ? safe : std::max(previous->rateSafeDevice, safe);
    // While the previous trajectory is still read (playRateClip: through the
    // switch's crossfade, from the earliest source frame this plan plays).
    const bool read = changed || device - p.rateSourceBehind < p.rateSwitchDevice + p.smoothFrames;
    const std::int64_t fallbacks = makeFallbacks(p, read, previous && previous->rateStretch);
    // Inherited converters read as far ahead as in the plan that prepared
    // them (rateReserve). Unchanged controls and converters carry the
    // previous plan's running ones on (carryRateSources, carryLaunchReaders):
    // its items' are of this plan's kind, in its own horizon, but a retiring
    // launch has no reader of its own here (addRetiring). Until the safe
    // frame its outgoing ones and the fallbacks read on as well.
    if (!changed && stretchesPlayers(*previous))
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
        return Error("playrate.history", "the edit needs more of the playrate's past than is kept",
                     {}, "stop playback and try again");
    old.ensure(last);
    p.scalarHistory.clear();
    if (previous)
        for (const auto& edit : previous->scalarHistory)
            if (edit.device > device) p.scalarHistory.push_back(edit);
    // Leaving 1.0 for a scalar rate in the same mode, from the unity bypass or a
    // preserve-pitch plan compiled at 1.0 (Engine::Impl::applyScalarRate), or
    // leaving the rate that takes were recorded at, is a knob move: glide as live
    // knob moves do, not in 10 ms. The rate holds through the converter
    // crossfade, so both sources agree while both play.
    const bool knob =
        previous && p.timelines[0]->points().empty() && old.points().empty() &&
        (!previous->rateEnabled || previous->requestedScalar == 1 || previous->readsRecorded) &&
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

void carryRateSources(Plan& from, Plan& to, NodeClass cls, const LoopRange* loop) SUPPLE_RT {
    if (!from.rateEnabled || !to.rateEnabled || to.rateSeekSequence != 0) return;
    const ReadSection reading(to.streams.reader.get());
    for (auto& oldNode : from.nodes) {
        if (!inClass(cls, oldNode.live)) continue;
        Node* const found = findNode(to, oldNode.id);
        if (!found) continue;
        Node& node = *found;
        // Launched audio's stretch converters, as the items'. `loop` is for
        // this executor's timeline: a node moving across the live region
        // reads the other one.
        if (!to.rateControlsChanged)
            carryLaunchReaders(oldNode, node);
        else
            carryLaunchAcross(to, oldNode, node, inClass(cls, node.live) ? loop : nullptr);
        for (auto& old : oldNode.clips)
            for (auto& clip : node.clips) {
                if (old.item != clip.item || old.take != clip.take ||
                    !sameAudio(old.data, clip.data) || old.offset != clip.offset ||
                    old.start - old.deviceShift != clip.start - clip.deviceShift ||
                    old.loop != clip.loop)
                    continue;
                if (!to.rateControlsChanged && old.recorded != clip.recorded) continue;
                if (oldNode.leadOf(old) != node.leadOf(clip)) continue;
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

void playRateClip(Plan& p, Clip& clip, const ChainAudio& into, std::int64_t pos,
                  std::uint32_t frames, std::int64_t ahead, bool live) SUPPLE_RT {
    auto& selected = *clip.rateState;
    auto& clock = *p.timelines[live ? 1 : 0];
    const auto channels = clip.data->channels();
    if (channels == 0 || !frames) return;
    const auto start = double(clip.start - clip.deviceShift) + clock.origin();
    const auto first = pos + ahead - clip.deviceShift;
    const std::size_t further = std::min(channels, into.more.size() + 2);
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
        if (q != state.quantum || stale(state, clip))
            processQuantum(state, clip, trajectory, q, p.diskMiss);
        if (!inside) continue;
        const auto index = static_cast<std::size_t>(device - q);
        const RateClipState* old = nullptr;
        float mix = 1;
        if (!before && selected.previous && device < p.rateSwitchDevice + p.smoothFrames) {
            old = selected.previous.get();
            if (q != old->quantum || stale(*old, clip))
                processQuantum(*selected.previous, clip, *p.previousTimelines[live ? 1 : 0], q,
                               p.diskMiss);
            mix = static_cast<float>(double(device - p.rateSwitchDevice) / p.smoothFrames);
        }
        const auto heard = [&](std::size_t channel) SUPPLE_RT {
            const float now = state.output[channel][index];
            if (!old) return now;
            const float was = old->output[channel][index];
            return was + mix * (now - was);
        };
        float left = heard(0), right = heard(channels > 1 ? 1 : 0);
        for (std::size_t c = 2; c < further; ++c) into.more[c - 2][i] += heard(c);
        applyChannelMode(clip.mode, left, right);
        const double fade = clip.level.fadeAt(k, double(clip.length));
        into.pair.l[i] += static_cast<float>(double(left) * clip.level.gainL * fade);
        into.pair.r[i] += static_cast<float>(double(right) * clip.level.gainR * fade);
    }
}

}  // namespace supple::engine::detail

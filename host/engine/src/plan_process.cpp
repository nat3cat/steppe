// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Plan processing (plan.h): the audio path, per block, from transport and
// edges through stages, take chains and nodes to the executors' blocks.
#include "plan_process.h"
#include "clip_launch.h"
#include "plan_internal.h"
#include "plan_mix.h"
#include "rate_sources.h"

#include <algorithm>
#include <atomic>
#include <cassert>

#include "live_workers.h"
#include "rack_runtime.h"
#include "sample_safety.h"
#include "supple/dsp/dsp.h"
#include "supple/model/fade_shape.h"

namespace supple::engine::detail {

host::Transport transportAtSeconds(const Plan& p, double seconds) SUPPLE_RT {
    host::Transport t;
    const double beat = p.timeMap->beatAt(seconds);
    const auto bb = p.timeMap->barBeat(beat);
    const auto meter = p.timeMap->meterAt(bb.bar);
    t.playing = true;
    t.tempo = p.timeMap->bpmAt(beat);
    t.beat = beat;
    t.barStartBeat = p.timeMap->beatOfBar(bb.bar);
    t.bar = bb.bar == std::numeric_limits<int>::min() ? bb.bar : bb.bar - 1;
    t.numerator = static_cast<std::uint16_t>(meter.numerator);
    t.denominator = static_cast<std::uint16_t>(meter.denominator);
    t.seconds = seconds;
    return t;
}

host::Transport transportAt(const Plan& p, std::int64_t sample, const LoopRange* loop,
                            bool live) SUPPLE_RT {
    const double seconds = p.rateSeconds(sample, live);
    host::Transport t = transportAtSeconds(p, seconds);
    if (p.rateEnabled) {
        const auto control = sample - static_cast<std::int64_t>(
                                          static_cast<std::uint64_t>(sample - p.rateOrigin) & 63);
        const auto controlBeat = p.timeMap->beatAt(p.rateSeconds(control, live));
        t.tempo = p.timeMap->bpmAt(controlBeat) * p.timelines[live ? 1 : 0]->rate(control);
    }
    if (loop && loop->active()) {
        t.loopActive = true;
        t.loopStartSeconds = p.startSeconds + static_cast<double>(loop->start) / p.rate;
        t.loopEndSeconds = p.startSeconds + static_cast<double>(loop->end) / p.rate;
        t.loopStartBeat = p.timeMap->beatAt(t.loopStartSeconds);
        t.loopEndBeat = p.timeMap->beatAt(t.loopEndSeconds);
    }
    return t;
}

const Stereo& edgeSignal(const Plan& p, const Edge& e) SUPPLE_RT {
    if (e.rackSend) return e.encoded;  // after the send's level and mute (ADR-0075)
    if (e.rackOut >= 0) return p.nodes[e.from].rackOuts[static_cast<std::size_t>(e.rackOut)];
    if (e.encode) return e.encoded;
    const Node& src = p.nodes[e.from];
    if (e.stage >= 0 && e.tap == model::Tap::PostFader) return src.postKey;
    return e.tap == model::Tap::PreFx      ? src.preFx
           : e.tap == model::Tap::PreFader ? src.preFader
                                           : src.post;
}

namespace {
bool stageQuarantined(const Stage& st) noexcept SUPPLE_RT {
    return st.instance && st.instance->processFault() != host::Instance::ProcessFault::None;
}
bool stageUnavailable(const Stage& st, const void* self) noexcept SUPPLE_RT {
    return !st.instance || (self && st.instance->owner() != self) || !st.instance->processing() ||
           stageQuarantined(st);
}
// What a stage hears: its pair's invalid samples (a file's, the device's, a
// send's, an earlier stage's overflow) zeroed before its plug-in, resamplers
// or delay lines keep any. True if there were some.
bool scrubbed(Stereo& s, std::uint32_t n) noexcept SUPPLE_RT {
    return (scrubNonFinite(s.l.data(), n) | scrubNonFinite(s.r.data(), n)) != 0;
}
// One on the engine's error counter. Every plan the engine publishes carries
// it; only a plan built directly (offline, or a test's) may run without.
void countError(Plan& p, [[maybe_unused]] const void* self) noexcept SUPPLE_RT {
    assert(!self || p.generation == 0 || p.processErrors);
    if (p.processErrors) p.processErrors->fetch_add(1, std::memory_order_release);
}
// Count a continuous run of blocks whose invalid samples were zeroed (heard,
// or made by the stage's resamplers or wet/dry sums) once. The processor
// only receives finite samples, so it can keep its state and active notes.
void noteInput(Plan& p, Stage& st, const void* self, bool bad) noexcept SUPPLE_RT {
    if (bad && !st.badInput) countError(p, self);
    st.badInput = bad;
}
// The plug-in no longer holds any note it was sent: none is tracked, nor
// this block's, which it heard before it forgot. `processed` lets
// trackVoices recount the held keys from nothing.
void forgetVoices(Stage& st) SUPPLE_RT {
    st.voices.clear();
    st.blockEvents.clear();
    st.releases = 0;
    st.processed = true;
}
// A quarantined stage, once: what its output held ends at the block's start
// (stageMidiBus reads `lost`), its open gestures and holds end, and it holds
// no voice. Its buffers, resamplers and automation memory are left: the
// fault is sticky, so nothing reads them again, and its compensation delays
// keep time.
void clearStageFault(Stage& st) SUPPLE_RT {
    st.outEvents.clear();
    st.outEvents.lost = true;
    st.openGestures = 0;
    for (ParamLane& ln : st.lanes) ln.gesture = ln.latched = false;
    forgetVoices(st);
    st.faultCleared = true;
}
// What a stage's run left in its buffer.
enum class StageRun : std::uint8_t {
    Failed,  // offline, a failure the render reports: it stops
    Ran,     // what it plays: its output, or idle, asleep or bypassed its compensated input
    Dry,     // its output not taken (unavailable, late, skipped or faulted): its compensated
             // input; a pinned stage passes every channel through instead
};
// `badInput`: the caller zeroed invalid samples of this stage's other channels.
StageRun runStage(Plan& p, Stage& st, Stereo& sum, std::uint32_t n,
                  const host::Transport& transport, std::int64_t pos, const void* self,
                  bool badInput = false) SUPPLE_RT;
void automateStage(Stage& st, std::int64_t pos, std::uint32_t n, std::int64_t origin,
                   const Plan* p = nullptr, const ClipLaneSource* clip = nullptr,
                   std::vector<host::Event>* sortScratch = nullptr) SUPPLE_RT;
// Audio edges carry only the encoded signal and PDC; key controls are conventional.
void addEdge(Plan& p, Edge& e, Stereo& into, std::int64_t pos, std::uint32_t n) SUPPLE_RT {
    if (e.midi) return;
    const Stereo& tap = p.split && e.frontier ? e.frontierBuf : edgeSignal(p, e);
    const float* inL = tap.l.data();
    const float* inR = tap.r.data();
    float* outL = into.l.data();
    float* outR = into.r.data();
    if (e.stage < 0) {
        e.delay.stream(inL, inR, n, [outL, outR](std::uint32_t i, float l, float r) SUPPLE_RT {
            outL[i] += l;
            outR[i] += r;
        });
        return;
    }
    // A key send at `sg` (polarity times level) through `m`.
    const auto send = [&e, outL, outR](std::uint32_t i, float l, float r, double sg,
                                       const PanMatrix& m) SUPPLE_RT {
        if (e.mono) l = r = .5f * (l + r);
        double pl, pr;
        applyPan(m, l, r, pl, pr);
        l = static_cast<float>(sg * pl);
        r = static_cast<float>(sg * pr);
        e.applyMap(l, r);  // on the send's output, after its pan
        outL[i] += l;
        outR[i] += r;
    };
    const double sign = e.invert ? -1 : 1;
    if (!e.autoMute.active() && !e.volumeCurve() && !e.panCurve() &&
        !(e.followPan && e.stripPanCurve()) && !e.extraPanCurve()) {
        // Static controls: one level and one matrix for the block.
        const double sg = sign * (e.muted ? 0 : dbToGain(e.volumeDb));
        const PanMatrix& m = e.panCache.at(e.panSettings(e.pan, pos));
        e.delay.stream(inL, inR, n,
                       [&](std::uint32_t i, float l, float r) SUPPLE_RT { send(i, l, r, sg, m); });
        return;
    }
    e.delay.stream(inL, inR, n, [&](std::uint32_t i, float l, float r) SUPPLE_RT {
        const auto at = pos + i;
        const bool muted = e.autoMute.active() ? e.autoMute.at(at) >= .5 : e.muted;
        const double g = muted ? 0 : dbToGain(e.volumeCurve() ? e.autoVolume.at(at) : e.volumeDb);
        const double pan = e.panCurve()                       ? e.autoPan.at(at)
                           : e.followPan && e.stripPanCurve() ? e.stripPan.at(at)
                                                              : e.pan;
        send(i, l, r, sign * g, e.panCache.at(e.panSettings(pan, at)));
    });
}
}  // namespace

void addEdgeInto(Plan& p, Edge& e, Stereo& into, std::int64_t pos, std::uint32_t n) SUPPLE_RT {
    addEdge(p, e, into, pos, n);
}

bool runModuleStage(Plan& p, Stage& st, Stereo& io, std::uint32_t n,
                    const host::Transport& transport, std::int64_t pos, const void* self,
                    std::vector<host::Event>* sortScratch) SUPPLE_RT {
    // A compensated bypass delivers no events. Keep automation unsent, like
    // PluginModule's gate/modulation history, until the plug-in is available.
    if (!stageUnavailable(st, self)) {
        automateStage(st, pos, n, time::samplesAt(p.startSeconds, p.rate), nullptr, nullptr,
                      sortScratch);
        // Notes from the patch, then automation at each frame.
        sortEventsByTime(st.blockEvents, sortScratch);
    }
    st.outEvents.clear();
    st.sourceIds.clear();
    st.releases = 0;
    st.processed = false;
    return runStage(p, st, io, n, transport, pos, self) != StageRun::Failed;
}

namespace {
void playSpan(Clip& c, Stereo& into, std::int64_t pos, std::int64_t from, std::int64_t to,
              std::int64_t shift, std::int64_t frames) SUPPLE_RT;

// An audio item's samples for [pos, pos + n), added into `into`.
void playClip(Plan& p, Clip& c, Stereo& into, std::int64_t pos, std::uint32_t n, std::int64_t shift,
              bool live, std::int64_t wrapAt = std::numeric_limits<std::int64_t>::max(),
              std::int64_t wrapBy = 0) SUPPLE_RT {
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

// Plugin parameter automation: an initial value, the absolute timeline
// kAutomationStep grid and each point, in time order (the lane's
// cursor only moves forward), merged into the block's sorted events.
void automateStage(Stage& st, std::int64_t pos, std::uint32_t n, std::int64_t origin, const Plan* p,
                   const ClipLaneSource* clip, std::vector<host::Event>* sortScratch) SUPPLE_RT {
    if (st.lanes.empty() || stageQuarantined(st)) return;
    const std::size_t before = st.blockEvents.size();
    // The value a lane sends at `sample`, frame `frame` of the block: its
    // curve's, plus the sum of the routes it carries (ADR-0096 step M4),
    // clamped to the parameter's range. While a source rack's modules are
    // owned elsewhere, the last sum holds (as modulateStage's Mod Outs do).
    const auto valueAt = [&](ParamLane& ln, std::int64_t sample, std::uint32_t frame) {
        const double base = ln.clapAt(sample);
        if (!p || !ln.modCount) return base;
        double sum = 0.0;
        bool held = false;
        for (std::uint32_t k = 0; k < ln.modCount; ++k) {
            const ModEdge& me = p->modEdges[st.laneModRoutes[ln.modFirst + k]];
            held = held || p->nodes[me.from].rack->modStale;
            if (me.enabled) sum += me.values[frame] * me.depth * ln.modRange;
        }
        if (held) {
            sum = ln.modSum;
        } else {
            ln.modSum = sum;
            if (ln.telemetry >= 0 && ln.modRange > 0)
                p->modOffsets[static_cast<std::size_t>(ln.telemetry)].store(
                    sum / ln.modRange, std::memory_order_relaxed);
        }
        return std::clamp(base + sum, ln.lo, ln.hi);
    };
    for (ParamLane& ln : st.lanes) {
        // Held by a write pass (ADR-0061, amended): the plug-in keeps the
        // hand's value. Released, the lane sends its value at once.
        if (ln.holding()) {
            ln.lastSent = std::numeric_limits<double>::quiet_NaN();
            continue;
        }
        if (ln.clipTime) {
            // Clip time (C2): the clip position its input will be heard at,
            // at each point it crosses, on the absolute grid, and afresh at
            // each new pass or anchor; nothing while its input reads nothing.
            for (std::uint32_t i = 0; clip && i < n; ++i) {
                std::int64_t at = 0;
                if (!clipLanePosition(*clip, i, at)) continue;
                const std::size_t cursor = ln.curve.cursor;
                const double value = valueAt(ln, at, i);
                const bool moved = at < ln.clipLast || ln.curve.cursor != cursor;
                ln.clipLast = at;
                if (std::isnan(ln.lastSent) || moved || (pos + i + origin) % kAutomationStep == 0) {
                    if (value != ln.lastSent && st.blockEvents.size() < st.blockEvents.capacity()) {
                        host::Event event;
                        event.kind = host::Event::Kind::Param;
                        event.time = i;
                        event.paramId = ln.clapId;
                        event.value = value;
                        st.blockEvents.push_back(event);
                        ln.lastSent = value;
                    }
                }
            }
            continue;
        }
        if (ln.curve.timeline) {
            const auto& pts = ln.curve.points;
            const auto& timeline = *ln.curve.timeline;
            const auto shift = ln.curve.deviceShift;
            const double projectOrigin = timeline.origin();
            double previous = timeline.absolutePosition(pos - 1 - shift) + double(shift);
            auto point = std::upper_bound(pts.begin(), pts.end(), previous,
                                          [projectOrigin](double sample, const Automation::Pt& pt) {
                                              return sample < double(pt.sample) + projectOrigin;
                                          });
            for (std::uint32_t i = 0; i < n; ++i) {
                const double at = timeline.absolutePosition(pos + i - shift) + double(shift);
                if (at < previous) point = pts.begin();
                const bool crossed =
                    point != pts.end() && double(point->sample) + projectOrigin <= at;
                while (point != pts.end() && double(point->sample) + projectOrigin <= at) ++point;
                if (std::isnan(ln.lastSent) || crossed ||
                    (pos + i + origin) % kAutomationStep == 0) {
                    const double value = valueAt(ln, pos + i, i);
                    if (value != ln.lastSent && st.blockEvents.size() < st.blockEvents.capacity()) {
                        host::Event event;
                        event.kind = host::Event::Kind::Param;
                        event.time = i;
                        event.paramId = ln.clapId;
                        event.value = value;
                        st.blockEvents.push_back(event);
                        ln.lastSent = value;
                    }
                }
                previous = at;
            }
            continue;
        }
        const auto& pts = ln.curve.points;
        auto pi =
            static_cast<std::size_t>(std::lower_bound(pts.begin(), pts.end(), pos,
                                                      [](const Automation::Pt& pt, std::int64_t x) {
                                                          return pt.sample < x;
                                                      }) -
                                     pts.begin());
        const auto phase = ((pos % kAutomationStep + origin % kAutomationStep) % kAutomationStep +
                            kAutomationStep) %
                           kAutomationStep;
        auto grid = static_cast<std::uint32_t>((kAutomationStep - phase) % kAutomationStep);
        bool initial = std::isnan(ln.lastSent);
        for (;;) {
            const std::uint32_t atPoint = pi < pts.size() && pts[pi].sample < pos + n
                                              ? static_cast<std::uint32_t>(pts[pi].sample - pos)
                                              : n;
            const std::uint32_t at = std::min({initial ? 0u : n, grid, atPoint});
            if (at >= n) break;
            const double v = valueAt(ln, pos + at, at);
            if (v != ln.lastSent && st.blockEvents.size() < st.blockEvents.capacity()) {
                host::Event e;
                e.kind = host::Event::Kind::Param;
                e.time = at;
                e.paramId = ln.clapId;
                e.value = v;
                st.blockEvents.push_back(e);
                ln.lastSent = v;
            }
            if (at == grid) grid += kAutomationStep;
            if (at == atPoint) ++pi;
            initial = false;
        }
    }
    if (st.blockEvents.size() > before) sortEventsByTime(st.blockEvents, sortScratch);
}

}  // namespace

// Modulation (ADR-0096), after the stage's automation: at each point of the
// absolute kAutomationStep grid, one PARAM_MOD per slot whose routes' sum
// differs from the memo, or for every slot while the memo is stale; and at
// a run's first frame (Stage::modRunStart: a restarting locate, a loop
// wrap, an offline render's first block), on the grid or not, where the
// memo is stale. An adoption or a handoff keeps to the grid. A slot
// with no route this plan is sent one 0 if the memo lists it, then leaves
// it. Only a stage that will process is sent anything; otherwise the memo
// goes stale, as it does when the instance or its modulationEpoch() moves.
// A slot fed by a rack whose modules the other executor still owns sends
// nothing this block (its Mod Outs hold).
void modulateStage(Plan& p, Stage& st, std::int64_t pos, std::uint32_t n, std::int64_t origin,
                   const void* self, std::vector<host::Event>* sortScratch) SUPPLE_RT {
    // A run's start is this block's whatever is sent: a stage with no route
    // yet, or not processing, leaves it, so a route an edit adds later (an
    // adoption) or a stage that processes later keeps to the grid. A chain
    // that does not run leaves it too (skipModulation).
    const bool runStart = st.modRunStart;
    st.modRunStart = false;
    if (st.mods.empty()) return;
    const host::Instance* in = st.instance;
    if (in != st.modHeard || (in && in->modulationEpoch() != st.modEpoch)) {
        st.modHeard = in;
        st.modEpoch = in ? in->modulationEpoch() : 0;
        for (ModParam& m : st.mods) m.stale = true;
    }
    if (stageUnavailable(st, self)) {
        for (ModParam& m : st.mods) m.stale = true;
        return;
    }
    const std::size_t before = st.blockEvents.size();
    // A bridged block carries at most kBridgeBlockEvents: past that the
    // event waits here instead of being cut there.
    const std::size_t room =
        in->isolated()
            ? std::min<std::size_t>(st.blockEvents.capacity(), host::Instance::kBridgeBlockEvents)
            : st.blockEvents.capacity();
    const auto phase =
        ((pos % kAutomationStep + origin % kAutomationStep) % kAutomationStep + kAutomationStep) %
        kAutomationStep;
    const auto grid = static_cast<std::uint32_t>((kAutomationStep - phase) % kAutomationStep);
    // A run's first frame, then the grid: the plug-in does not keep what it
    // was sent before the locate up to the first grid point (n > 0).
    const std::uint32_t first = runStart ? 0 : grid;
    for (std::uint32_t g = first; g < n; g = g < grid ? grid : g + kAutomationStep)
        for (ModParam& m : st.mods) {
            if (!m.count && (!m.listed || (!m.stale && m.sent == 0.0))) {
                m.listed = false;  // nothing owed
                continue;
            }
            double sum = 0.0;
            bool held = false;
            for (std::uint32_t k = 0; k < m.count; ++k) {
                const ModEdge& me = p.modEdges[st.modRoutes[m.first + k]];
                held = held || p.nodes[me.from].rack->modStale;
                if (me.enabled) sum += me.values[g] * me.depth * m.range;
            }
            // Telemetry: the sum at every grid point, sent or not (a carried
            // memo may not need to send it again).
            if (!held && m.telemetry >= 0 && m.range > 0)
                p.modOffsets[static_cast<std::size_t>(m.telemetry)].store(
                    sum / m.range, std::memory_order_relaxed);
            if (held || (!m.stale && m.listed && sum == m.sent)) continue;
            if (st.blockEvents.size() >= room) {  // tried again at the next grid point
                ++st.modDeferred;
                continue;
            }
            host::Event e;
            e.kind = host::Event::Kind::ParamMod;
            e.time = g;
            e.paramId = m.clapId;
            e.value = sum;
            st.blockEvents.push_back(e);
            m.sent = sum;
            m.stale = false;
            m.listed = m.count > 0;
        }
    if (st.blockEvents.size() > before) sortEventsByTime(st.blockEvents, sortScratch);
}

namespace {

// A chain that does not run this block (an input chain while its track is
// not armed with an input, a take's chain while its clip is not playing)
// consumes a run's start as modulateStage does, so when it first runs, in
// a plan an adoption brings (an arm while playing), it keeps to the grid.
void skipModulation(std::vector<Stage>& chain) SUPPLE_RT {
    for (Stage& st : chain) st.modRunStart = false;
}

}  // namespace

// Note ids must not be reused at a loop wrap until the old voice has ended.
// Assign running ids and resolve compiled note-offs against held voices or
// earlier note-ons in this block. Live MIDI retains its -1 tuple addressing.
void prepareNoteIds(Stage& st) SUPPLE_RT {
    st.sourceIds.resize(st.blockEvents.size(), -1);  // capacity reserved by prepare
    st.pendingVoices.clear();
    for (const auto& voice : st.voices) st.pendingVoices.push_back(voice);
    std::size_t kept = 0, extra = 0, busRead = 0, busKept = 0;
    const auto limit =
        std::min<std::size_t>(host::Instance::kBridgeBlockEvents, st.blockEvents.capacity());
    for (std::size_t i = 0; i < st.blockEvents.size(); ++i) {
        auto event = st.blockEvents[i];
        const auto source = event.noteId;
        if (st.ownNoteIds) {
            // A plugin module's notes keep its ids; it has no turns, and its
            // expressions and amounts name the ids it gave.
            if (event.kind == host::Event::Kind::NoteOn) {
                if (!validNoteOnAddress(event.port, event.channel, event.key, event.noteId) ||
                    !std::isfinite(event.velocity))
                    continue;
                event.velocity = std::clamp(event.velocity, 0.0, 1.0);
            } else if (event.kind == host::Event::Kind::NoteOff ||
                       event.kind == host::Event::Kind::NoteChoke) {
                if (!validNoteEndAddress(event.port, event.channel, event.key, event.noteId))
                    continue;
                event.velocity =
                    event.kind == host::Event::Kind::NoteChoke || !std::isfinite(event.velocity)
                        ? 0.0
                        : std::clamp(event.velocity, 0.0, 1.0);
            }
            st.blockEvents[kept] = event;
            st.sourceIds[kept++] = -1;
            continue;
        }
        if (event.kind == host::Event::Kind::NoteOn) {
            const bool bus = source >= kBusNoteBase && busRead < st.turns.bus.size();
            const auto strike = bus ? st.turns.bus[busRead++] : source;
            if (!validNoteOnAddress(event.port, event.channel, event.key, event.noteId) ||
                !std::isfinite(event.velocity))
                continue;
            event.velocity = std::clamp(event.velocity, 0.0, 1.0);
            // Budget a strike as a whole and keep room for every later event
            // (especially releases). Use the same threshold on both hosts.
            const auto count = st.turns.at(strike).size();
            const bool overBudget =
                count && kept + extra + (st.blockEvents.size() - i) + count > limit;
            if (st.pendingVoices.size() == st.pendingVoices.capacity() || overBudget) {
                if (overBudget) ++st.turns.dropped;
                ++st.voiceDropped;
                continue;
            }
            if (event.noteId >= 0)
                event.noteId = static_cast<std::int32_t>(st.nextNoteId++ & 0x7fffffffu);
            if (bus) st.turns.bus[busKept++] = strike;
            extra += count;
            HeldVoice pending{event.noteId, event.port, event.channel, event.key,
                              event.noteId == -1};
            pending.sourceId = source;
            st.pendingVoices.push_back(pending);
        } else if (event.kind == host::Event::Kind::NoteOff ||
                   event.kind == host::Event::Kind::NoteChoke) {
            if (i >= st.releases) {
                if (!validNoteEndAddress(event.port, event.channel, event.key, event.noteId))
                    continue;
                if (event.kind == host::Event::Kind::NoteChoke || !std::isfinite(event.velocity))
                    event.velocity = 0.0;
                else
                    event.velocity = std::clamp(event.velocity, 0.0, 1.0);
                if (event.noteId >= 0) {
                    // A launched clip's note, or a following take's, ends the key
                    // its note-on sounded, whatever the context now says (ADR-0098
                    // X4, X4c). So does a voice that sounded keyless and was carried
                    // to a source that is not (its take stopped following, review
                    // round 87 J1): a carried voice keeps the origin it started
                    // with. Its source id names the note either way; a voice the
                    // carry releases is not paired.
                    const bool clip =
                        static_cast<std::size_t>(source) < st.noteSources.size() &&
                        st.noteSources[static_cast<std::size_t>(source)].origin.keyless();
                    const auto voice = std::find_if(
                        st.pendingVoices.begin(), st.pendingVoices.end(), [&](const HeldVoice& v) {
                            const bool keyless = clip || v.origin.keyless();
                            return v.sourceId == source && !v.release &&
                                   matchesVoice(v, event.port, event.channel,
                                                keyless ? -1 : event.key, -1);
                        });
                    // Its onset was dropped or NoteEnd already finished it.
                    if (voice == st.pendingVoices.end()) continue;
                    event.noteId = voice->noteId;
                    event.key = voice->key;
                }
            } else if (!std::isfinite(event.velocity)) {
                event.velocity = 0.0;
            }
            std::erase_if(st.pendingVoices, [&](const HeldVoice& v) {
                return matchesVoice(v, event.port, event.channel, event.key, event.noteId);
            });
        } else if (event.kind == host::Event::Kind::Midi) {
            const std::uint8_t msgSize = shortMidiLength(event.midi[0]);
            if (event.port < 0 || msgSize == 0 || (msgSize > 1 && event.midi[1] >= 0x80) ||
                (msgSize > 2 && event.midi[2] >= 0x80))
                continue;
            if (msgSize < 2) event.midi[1] = 0;
            if (msgSize < 3) event.midi[2] = 0;
        }
        st.blockEvents[kept] = event;
        st.sourceIds[kept++] = source;
    }
    // Expand backwards. Each new voice first clears its offsets, so address
    // the changes to its running id immediately after its note-on (ADR-0133).
    st.blockEvents.resize(kept + extra);
    st.sourceIds.resize(kept + extra);
    while (extra) {
        --kept;
        const auto event = st.blockEvents[kept];
        const auto source = st.sourceIds[kept];
        if (event.kind == host::Event::Kind::NoteOn) {
            const auto strike =
                source >= kBusNoteBase && busKept ? st.turns.bus[--busKept] : source;
            const auto turns = st.turns.at(strike);
            extra -= turns.size();
            auto out = kept + extra;
            for (const auto& turn : turns) {
                host::Event mod;
                mod.kind = host::Event::Kind::ParamMod;
                mod.time = event.time;
                mod.noteId = event.noteId;
                mod.paramId = turn.param;
                mod.value = turn.value;
                st.blockEvents[++out] = mod;
                st.sourceIds[out] = -1;
            }
        }
        st.blockEvents[kept + extra] = event;
        st.sourceIds[kept + extra] = source;
    }
}

namespace {
// Merge input-note and output-end clocks before updating the held counters.
// The plug-in may finish one overlapping voice while another remains held.
void trackVoices(Stage& st, std::array<std::uint8_t, 16 * 128>* held,
                 std::array<std::uint8_t, 16 * 128>* liveHeld = nullptr) SUPPLE_RT {
    if (!st.processed) return;  // input events not delivered during a compensated bypass
    auto remove = [&](std::int16_t port, std::int16_t channel, std::int16_t key, std::int32_t id) {
        std::erase_if(st.voices,
                      [&](const HeldVoice& v) { return matchesVoice(v, port, channel, key, id); });
    };
    std::size_t input = 0;
    const std::size_t outCount = std::min(st.outEvents.count, st.outEvents.storage.size());
    for (std::size_t output = 0; output <= outCount; ++output) {
        const bool end = output < outCount &&
                         st.outEvents.storage[output].kind == host::OutputEvent::Kind::NoteEnd;
        if (output < outCount && !end) continue;
        const auto at = end ? st.outEvents.storage[output].time : UINT32_MAX;
        while (input < st.blockEvents.size() && st.blockEvents[input].time <= at) {
            const auto sourceIndex = input;
            const auto& event = st.blockEvents[input++];
            if (event.kind == host::Event::Kind::NoteOn) {
                if (!validNoteOnAddress(event.port, event.channel, event.key, event.noteId))
                    continue;
                if (st.voices.size() < st.voices.capacity()) {
                    HeldVoice voice{event.noteId, event.port, event.channel, event.key,
                                    liveHeld && event.noteId == -1};
                    voice.sourceId = sourceIndex < st.sourceIds.size() ? st.sourceIds[sourceIndex]
                                                                       : event.noteId;
                    if (voice.sourceId >= kBusNoteBase) {
                        // A bus note (ADR-0068): its bus id is its identity.
                        voice.live = true;
                        voice.origin = {kBusNoteOrigin, 0, 0, 0, 0, false, 0};
                    } else if (st.rackMidiBase >= 0 && voice.sourceId >= st.rackMidiBase) {
                        // A routed note: its slot is its identity (carryRackMidi).
                        voice.live = true;
                        voice.origin = {kRackNoteOrigin, 0, 0, 0, 0, false, 0};
                    } else if (voice.sourceId >= 0 &&
                               static_cast<std::size_t>(voice.sourceId) < st.noteSources.size()) {
                        const auto& source =
                            st.noteSources[static_cast<std::size_t>(voice.sourceId)];
                        voice.origin = source.origin;
                    }
                    st.voices.push_back(voice);
                } else
                    ++st.voiceDropped;
            } else if (event.kind == host::Event::Kind::NoteOff ||
                       event.kind == host::Event::Kind::NoteChoke) {
                remove(event.port, event.channel, event.key, event.noteId);
            }
        }
        if (end) {
            const auto& event = st.outEvents.storage[output];
            if (validNoteEndAddress(event.port, event.channel, event.key, event.noteId))
                remove(event.port, event.channel, event.key, event.noteId);
        }
    }
    if (!held) return;
    held->fill(0);
    if (liveHeld) liveHeld->fill(0);
    for (const auto& voice : st.voices) {
        if (voice.channel < 0 || voice.channel > 15 || voice.key < 0 || voice.key > 127) continue;
        auto& counts = voice.live && liveHeld ? *liveHeld : *held;
        auto& count = counts[static_cast<std::size_t>(voice.channel * 128 + voice.key)];
        if (count < 255) ++count;
    }
}

// Releases preserve note ids so an end for an old loop does not terminate
// its newly retriggered overlapping voice. Live notes survive a transport wrap.
void releaseVoices(Stage& st, bool includeLive, bool onlyPending = false, std::int64_t pos = 0,
                   bool endDevice = false) SUPPLE_RT {
    for (const auto& voice : st.voices) {
        // `endDevice`: the device input is no longer heard (carryLiveNotes);
        // its voices end, the timeline's and the racks' play on.
        const bool device = endDevice && voice.live && voice.origin.item != kRackNoteOrigin &&
                            voice.origin.item != kBusNoteOrigin;
        bool pending = voice.release || device;
        if (onlyPending && voice.sourceId >= 0 &&
            static_cast<std::size_t>(voice.sourceId) < st.noteSources.size()) {
            const auto& source = st.noteSources[static_cast<std::size_t>(voice.sourceId)];
            pending |= source.end < pos || source.start > pos;
        }
        if (!device && ((voice.live && !includeLive) || (onlyPending && !pending))) continue;
        if (st.blockEvents.size() == st.blockEvents.capacity()) break;
        host::Event off;
        off.kind = host::Event::Kind::NoteOff;
        off.port = voice.port;
        off.channel = voice.channel;
        off.key = voice.key;
        off.noteId = voice.noteId;
        st.blockEvents.push_back(off);
    }
    st.releases = st.blockEvents.size();
}

// The half-band resamplers of an oversampled stage (dsp::HalfbandOversampler: one
// sample in, `os` out, and back). They sum in double: a finite signal near
// float's limit can overshoot it, and such a sample, infinite as a float, is
// zeroed (narrowFinite). Each returns how many it zeroed.
std::uint32_t upsample(dsp::HalfbandOversampler& f, const float* x, float* y, std::uint32_t n,
                       std::uint32_t os) SUPPLE_RT {
    std::array<double, 8> tmp{};
    std::uint32_t bad = 0;
    for (std::uint32_t i = 0; i < n; ++i) {
        f.upsample(static_cast<double>(x[i]), std::span<double>(tmp.data(), os));
        for (std::uint32_t j = 0; j < os; ++j) y[i * os + j] = narrowFinite(tmp[j], bad);
    }
    return bad;
}
std::uint32_t downsample(dsp::HalfbandOversampler& f, const float* x, float* y, std::uint32_t n,
                         std::uint32_t os) SUPPLE_RT {
    std::array<double, 8> tmp{};
    std::uint32_t bad = 0;
    for (std::uint32_t i = 0; i < n; ++i) {
        for (std::uint32_t j = 0; j < os; ++j) tmp[j] = static_cast<double>(x[i * os + j]);
        y[i] = narrowFinite(f.downsample(std::span<const double>(tmp.data(), os)), bad);
    }
    return bad;
}

// Parallel groups: before a stage runs, the group's first stage keeps its
// input and the later branches start from it; after it, each branch is
// aligned to the group's latency and summed, the sum leaving the last one.
void enterGroup(std::vector<Stage>& chain, Stage& st, Stereo& sum, std::uint32_t n) SUPPLE_RT {
    if (st.group < 0) return;
    Stage& first = chain[static_cast<std::size_t>(st.group)];
    if (&first == &st) {
        first.groupIn.copyFrom(sum, n);
        first.groupOut.clear(n);
    } else {
        sum.copyFrom(first.groupIn, n);
    }
}
void leaveGroup(std::vector<Stage>& chain, Stage& st, Stereo& sum, std::uint32_t n) SUPPLE_RT {
    if (st.group < 0) return;
    Stage& first = chain[static_cast<std::size_t>(st.group)];
    st.align.process(sum.l.data(), sum.r.data(), n);
    for (std::uint32_t i = 0; i < n; ++i) {
        first.groupOut.l[i] += sum.l[i];
        first.groupOut.r[i] += sum.r[i];
    }
    if (st.groupEnd) sum.copyFrom(first.groupOut, n);
}

// Write holds (ADR-0061, amended 2026-11-20): the plug-in's own gesture on
// a writing lane holds it from the next block, until the gesture ends or,
// latching, until the transport stops. A stop ends every hold of the pass.
void holdGestures(Stage& st, bool playing) SUPPLE_RT {
    for (ParamLane& ln : st.lanes) {
        if (!ln.writes) continue;
        if (!playing) {
            ln.gesture = ln.latched = false;
            continue;
        }
        for (std::size_t k = 0; k < st.outEvents.count; ++k) {
            const host::OutputEvent& e = st.outEvents.storage[k];
            if (e.paramId != ln.clapId) continue;
            if (e.kind == host::OutputEvent::Kind::GestureBegin) {
                ln.gesture = true;
            } else if (e.kind == host::OutputEvent::Kind::GestureEnd && ln.gesture) {
                ln.gesture = false;
                ln.latched = ln.latches;
            }
        }
    }
}

// This block's parameter values, sent by the stage's lanes: each lane that
// sends one notes the block (ParamLane::sentBlock, Stage::blocks).
void noteSentValues(Stage& st) SUPPLE_RT {
    ++st.blocks;
    for (const host::Event& e : st.blockEvents) {
        if (e.kind != host::Event::Kind::Param) continue;
        for (ParamLane& ln : st.lanes)
            if (ln.clapId == e.paramId) {
                ln.sentBlock = st.blocks;
                break;
            }
    }
}

// Drops the plug-in's echoes of what the host sent it: a global parameter
// value outside the plug-in's own gesture on that parameter, for a parameter
// its lane sent a value this block or the one before (review round 81 E1:
// by the lane, not by a store of values, so no count of lanes or points can
// overflow it, and a plug-in that rounds what it repeats is caught too).
// Gestures, other parameters and notes stay. An echo later than the next
// block, after the lane stopped sending, passes: the main thread then takes
// the route's offset off it (commitOutputGesture), so a lane holding still
// is not an edit either.
void dropEchoes(Stage& st) SUPPLE_RT {
    using Kind = host::OutputEvent::Kind;
    const auto open = [&](std::uint32_t id) {
        for (std::size_t g = 0; g < st.openGestures; ++g)
            if (st.openGesture[g] == id) return true;
        return false;
    };
    const auto sent = [&](std::uint32_t id) {
        for (const ParamLane& ln : st.lanes)
            if (ln.clapId == id) return ln.sentBlock != 0 && st.blocks - ln.sentBlock <= 1;
        return false;
    };
    std::size_t kept = 0;
    for (std::size_t k = 0; k < st.outEvents.count; ++k) {
        const host::OutputEvent e = st.outEvents.storage[k];
        if (e.kind == Kind::GestureBegin && !open(e.paramId)) {
            if (st.openGestures < Stage::kOpenGestures)
                st.openGesture[st.openGestures++] = e.paramId;
        } else if (e.kind == Kind::GestureEnd) {
            for (std::size_t g = 0; g < st.openGestures; ++g)
                if (st.openGesture[g] == e.paramId) {
                    st.openGesture[g] = st.openGesture[--st.openGestures];
                    break;
                }
        } else if (e.kind == Kind::ParamValue && e.noteId == -1 && e.port == -1 &&
                   e.channel == -1 && e.key == -1 && !open(e.paramId) && sent(e.paramId))
            continue;  // the host's own value, repeated
        st.outEvents.storage[kept++] = e;
    }
    st.outEvents.count = kept;
}

}  // namespace

void clearStageDelays(Stage& st) SUPPLE_RT {
    st.dry.clear();
    st.align.clear();
    st.osPad.clear();
    for (auto& f : st.osFilters) f.reset();
    for (MonoDelay& d : st.chanDelay) d.clear();
}

namespace {

StageRun runStage(Plan& p, Stage& st, Stereo& sum, std::uint32_t n,
                  const host::Transport& transport, std::int64_t pos, const void* self,
                  bool badInput) SUPPLE_RT {
    st.outEvents.clear();
    st.auxWritten = false;
    holdGestures(st, transport.playing);  // a stop ends holds even where the plug-in idles
    // What it hears is valid, however it runs, before its plug-in, resamplers
    // or delay lines keep any: so whatever it plays invalid is its own. What
    // its resamplers or wet/dry sums make invalid of valid samples is zeroed
    // too, and is no more its fault: one incident with its input's, noted
    // however the run ends.
    struct Incident {
        Plan& p;
        Stage& st;
        const void* self;
        bool bad;
        ~Incident() SUPPLE_RT { noteInput(p, st, self, bad); }
    } incident{p, st, self, scrubbed(sum, n) || badInput};
    if (st.keyed && scrubbed(st.key, n)) incident.bad = true;
    // A stage whose plugin is not processing (start_processing failed) or
    // quarantined passes audio through, delay-compensated, like a bypass.
    if (stageUnavailable(st, self)) {
        if (stageQuarantined(st) && !st.faultCleared) clearStageFault(st);
        st.dry.process(sum.l.data(), sum.r.data(), n);  // compensated bypass
        st.appliedWet = -1.0f;
        st.wetRampLeft = 0;  // no ramp to carry: `appliedWet` holds nothing
        return StageRun::Dry;
    }
    // The wet level to reach (0 bypassed); a change ramps from the level
    // last applied, the plugin running until the ramp is done.
    const auto target = static_cast<float>(st.bypass ? 0.0 : st.instrument ? 1.0 : st.wet);
    if (st.appliedWet < 0.0f) st.appliedWet = target;  // new here: no ramp
    if (st.wetRampLeft ? target != st.rampToWet : target != st.appliedWet) {
        st.rampFromWet = st.appliedWet;
        st.rampToWet = target;
        st.wetRampLeft = p.smoothFrames;
    }
    const bool requested = st.instance->takeProcessRequest();
    if (st.bypass && st.wetRampLeft == 0 && st.blockEvents.empty() && !requested &&
        !st.instance->needsAudioFlush()) {  // bypassed and faded out
        st.dry.process(sum.l.data(), sum.r.data(), n);
        st.appliedWet = 0.0f;
        return StageRun::Ran;
    }
    bool silent = true;
    if (st.autoBypassOnSilence) {
        for (std::uint32_t i = 0; i < n && silent; ++i)
            silent = sum.l[i] == 0 && sum.r[i] == 0 &&
                     (!st.keyed || (st.key.l[i] == 0 && st.key.r[i] == 0));
        if (st.sleeping && silent && st.blockEvents.empty() && !requested &&
            !st.instance->needsAudioFlush()) {
            st.dry.process(sum.l.data(), sum.r.data(), n);
            return StageRun::Ran;
        }
    }
    const auto os = static_cast<std::uint32_t>(st.os);
    const float* in[2] = {sum.l.data(), sum.r.data()};
    float* out[2] = {st.out.l.data(), st.out.r.data()};
    const float* key[2] = {st.key.l.data(), st.key.r.data()};
    prepareNoteIds(st);
    if (os > 1) {
        if (!st.instrument)
            for (int c = 0; c < 2; ++c)
                if (upsample(st.osFilters[static_cast<std::size_t>(c)], in[c], st.osIn[c].data(), n,
                             os))
                    incident.bad = true;
        if (st.keyed)
            for (int c = 0; c < 2; ++c)
                if (upsample(st.osFilters[static_cast<std::size_t>(2 + c)], key[c],
                             st.osKey[c].data(), n, os))
                    incident.bad = true;
        for (int c = 0; c < 2; ++c) {
            in[c] = st.osIn[c].data();
            out[c] = st.osOut[c].data();
            key[c] = st.osKey[c].data();
        }
        for (host::Event& e : st.blockEvents) e.time *= os;
    }
    host::ProcessBlock b;
    b.inputs = st.instrument || st.midiOnly ? nullptr : in;
    b.inputChannels = st.instrument || st.midiOnly ? 0 : 2;
    b.outputs = st.midiOnly ? nullptr : out;
    b.outputChannels = st.midiOnly ? 0 : 2;
    if (st.keyed) {
        b.sidechain = key;
        b.sidechainChannels = st.keyChannels;
    }
    if (!st.auxOutPtr.empty()) {
        b.auxOutputs = st.auxOutPtr.data();
        b.auxOutputChannels = static_cast<std::uint32_t>(st.auxOutPtr.size());
    }
    b.frames = n * os;
    b.events = st.blockEvents;
    host::Transport mappedTransport = transportAt(p, pos - st.inputLatency, nullptr, st.rateLive);
    mappedTransport.playing = transport.playing;
    mappedTransport.loopActive = transport.loopActive;
    mappedTransport.loopStartSeconds = transport.loopStartSeconds;
    mappedTransport.loopEndSeconds = transport.loopEndSeconds;
    mappedTransport.loopStartBeat = transport.loopStartBeat;
    mappedTransport.loopEndBeat = transport.loopEndBeat;
    if (p.rateEnabled) {
        const auto control =
            pos - static_cast<std::int64_t>(static_cast<std::uint64_t>(pos - p.rateOrigin) & 63) -
            st.inputLatency;
        const auto beat = p.timeMap->beatAt(p.rateSeconds(control, st.rateLive));
        mappedTransport.tempo =
            p.timeMap->bpmAt(beat) * p.timelines[st.rateLive ? 1 : 0]->rate(control);
    }
    b.transport = &mappedTransport;
    b.steadyTime = pos * os;
    noteSentValues(st);
    using Result = host::Instance::ProcessResult;
    const Result result = st.instance->processBlock(b, &st.outEvents);
    if (os > 1)
        for (host::Event& e : st.blockEvents) e.time /= os;
    // Its output not taken: its compensated input (no instrument sound, no
    // aux outputs), from which the ramp leads back to its wet level once a
    // block's output is taken again.
    const auto passDry = [&] {
        st.dry.process(sum.l.data(), sum.r.data(), n);
        st.appliedWet = 0.0f;
        st.wetRampLeft = 0;
        return StageRun::Dry;
    };
    // Not called (inactive, or a block it cannot take): nothing delivered,
    // and no fault of the plug-in's. Offline, the render's error.
    if (result == Result::Skipped) return self ? passDry() : StageRun::Failed;
    // What it played, checked as it played it, before the resamplers keep any
    // of it. What they make of a valid output too loud for their sums is not
    // the plug-in's: zeroed, and counted as its stage's incident. A late
    // block's output is silence: the resamplers take it like any, so its
    // silence, not a stale tail, leads the ramp back.
    const bool ok = result == Result::Ok;
    const bool valid =
        result == Result::Late || (ok && allFinite(b.outputs, b.outputChannels, b.frames) &&
                                   allFinite(b.auxOutputs, b.auxOutputChannels, b.frames));
    if (valid && os > 1 && !st.midiOnly) {
        st.osPad.process(st.osOut[0].data(), st.osOut[1].data(), n * os);
        for (int c = 0; c < 2; ++c)
            if (downsample(st.osFilters[static_cast<std::size_t>(c)], st.osOut[c].data(),
                           c == 0 ? st.out.l.data() : st.out.r.data(), n, os))
                incident.bad = true;
    }
    if (!valid) {
        // Its own failure (what it heard was valid): offline, the render's
        // error; live, quarantined and counted once, its stage passing its
        // compensated input from now on.
        if (!self) return StageRun::Failed;
        using Fault = host::Instance::ProcessFault;
        if (st.instance->quarantine(ok ? Fault::NonFinite : Fault::Error)) countError(p, self);
        clearStageFault(st);
        st.dry.process(sum.l.data(), sum.r.data(), n);
        return StageRun::Dry;
    }
    if (os > 1)
        for (std::size_t k = 0; k < st.outEvents.count; ++k) st.outEvents.storage[k].time /= os;
    dropEchoes(st);
    holdGestures(st, transport.playing);
    st.processed = true;  // a late block's events reach the plug-in with its next
    st.sleeping = st.autoBypassOnSilence && st.instance->sleeping();
    if (result == Result::Late) return passDry();  // its output never came
    st.auxWritten = true;
    // Its dry signal, delayed by its latency in place (the plug-in is done
    // with its input): an instrument adds its output to what came in; an
    // effect mixes wet and dry, all wet its output alone (valid as it is).
    // Two loud signals can sum past float's range: those samples are zeroed.
    st.dry.process(sum.l.data(), sum.r.data(), n);
    if (st.midiOnly) {  // its audio is what came in, compensated
        st.appliedWet = target;
        return StageRun::Ran;
    }
    if (st.wetRampLeft == 0 && !st.instrument && target == 1.0f) {
        sum.copyFrom(st.out, n);
        st.appliedWet = target;
        return StageRun::Ran;
    }
    if (st.wetRampLeft == 0) {
        const float wet = target, dryGain = st.instrument ? 1.0f : 1.0f - wet;
        for (std::uint32_t i = 0; i < n; ++i) {
            sum.l[i] = st.out.l[i] * wet + sum.l[i] * dryGain;
            sum.r[i] = st.out.r[i] * wet + sum.r[i] * dryGain;
        }
        st.appliedWet = target;
    } else {
        // Crossfading (an instrument's "dry" is what came in: it stays).
        const float span = static_cast<float>(p.smoothFrames);
        for (std::uint32_t i = 0; i < n; ++i) {
            float wet = target;
            if (st.wetRampLeft > 0) {
                const float t = 1.0f - static_cast<float>(st.wetRampLeft) / span;
                wet = st.rampFromWet + (st.rampToWet - st.rampFromWet) * t;
                --st.wetRampLeft;
                if (st.wetRampLeft == 0) wet = st.rampToWet;
            }
            const float dryGain = st.instrument ? 1.0f : 1.0f - wet;
            sum.l[i] = st.out.l[i] * wet + sum.l[i] * dryGain;
            sum.r[i] = st.out.r[i] * wet + sum.r[i] * dryGain;
            st.appliedWet = wet;
        }
    }
    if (scrubbed(sum, n)) incident.bad = true;
    return StageRun::Ran;
}

// A multi-out plug-in's auxiliary outputs replace the track channels they
// are pinned to (ADR-0021), unless it is bypassed or did not run.
void writeAuxOutputs(Node& node, const Stage& st, std::uint32_t n) SUPPLE_RT {
    if (!st.auxWritten || st.bypass) return;
    for (std::size_t k = 0; k < st.auxOutPin.size(); ++k)
        if (st.auxOutPin[k] >= 0)
            std::copy_n(st.auxOut[k].data(), n, node.channel(st.auxOutPin[k]));
}

// A stage of a strip with auxiliary channels, or with pins (ADR-0020): the
// plug-in reads its input pins and writes its output pins (its dry signal is
// its input's); the channels it does not write are delayed by its latency. A
// bypassed or idle pinned stage passes every channel through, delayed.
bool runPinned(Plan& p, Node& node, Stage& st, std::uint32_t n, const host::Transport& transport,
               std::int64_t pos, const void* self) SUPPLE_RT {
    st.outEvents.clear();
    st.auxWritten = false;
    const int channels = 2 + node.auxCount;
    // The channels it delays or reads are valid before its delay lines keep
    // any (unpinned, runStage sees to the main pair), counted as its input.
    bool bad = false;
    for (int c = st.pinned ? 0 : 2; c < channels; ++c)
        if (scrubNonFinite(node.channel(c), n) != 0) bad = true;
    const auto delayChannels = [&](int from) {
        for (int c = from; c < channels; ++c)
            st.chanDelay[static_cast<std::size_t>(c)].process(node.channel(c), n);
    };
    if (!st.pinned) {  // the main pair as usual; the aux channels keep time
        delayChannels(2);
        if (runStage(p, st, node.sum, n, transport, pos, self, bad) == StageRun::Failed)
            return false;
        writeAuxOutputs(node, st, n);
        return true;
    }
    const bool unavailable = stageUnavailable(st, self);
    if (unavailable || (st.bypass && st.blockEvents.empty() && !st.instance->processRequested() &&
                        !st.instance->needsAudioFlush())) {
        noteInput(p, st, self, bad);
        if (stageQuarantined(st) && !st.faultCleared) clearStageFault(st);
        delayChannels(0);
        if (!unavailable) st.instance->takeProcessRequest();  // bypassed
        st.appliedWet = unavailable ? -1.0f : 0.0f;
        st.wetRampLeft = 0;
        return true;
    }
    std::copy_n(node.channel(st.inPin[0]), n, st.pinBuf.l.begin());
    std::copy_n(node.channel(st.inPin[1]), n, st.pinBuf.r.begin());
    const StageRun run = runStage(p, st, st.pinBuf, n, transport, pos, self, bad);
    if (run == StageRun::Failed) return false;
    // Every channel's delay line keeps time (the output pins' too), so a
    // block whose output is not taken passes each channel through, delayed,
    // once.
    delayChannels(0);
    if (st.bypass || run != StageRun::Ran) return true;
    std::copy_n(st.pinBuf.l.begin(), n, node.channel(st.outPin[0]));
    if (st.outPin[1] >= 0) std::copy_n(st.pinBuf.r.begin(), n, node.channel(st.outPin[1]));
    writeAuxOutputs(node, st, n);
    return true;
}

double mappedAt(const Plan& p, bool live, std::int64_t device, std::int64_t shift) SUPPLE_RT {
    return p.rateSample(device - shift, live) + double(shift);
}
std::uint32_t eventOffset(const Plan& p, bool live, std::int64_t pos, std::uint32_t frames,
                          std::int64_t shift, std::int64_t event) SUPPLE_RT {
    std::uint32_t lo = 0, hi = frames;
    while (lo < hi) {
        const auto mid = lo + (hi - lo) / 2;
        if (mappedAt(p, live, pos + mid, shift) < double(event))
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

// Emit timeline events at their first device boundary. Unwrapped phase
// permits a compensated instrument to cross a loop before the output does.
void rateEvents(Plan& p, bool live, std::span<const TimedEvent> events, Stage& stage,
                std::int64_t pos, std::uint32_t frames, std::int64_t shift, bool& fresh) SUPPLE_RT {
    auto& clock = *p.timelines[live ? 1 : 0];
    auto& held = stage.pendingVoices;
    held.clear();
    for (const auto& voice : stage.voices)
        if (!voice.live && voice.sourceId >= 0 && held.size() < held.capacity())
            held.push_back(voice);
    auto emit = [&](host::Event event) {
        if (stage.blockEvents.size() == stage.blockEvents.capacity()) {
            ++stage.voiceDropped;
            return;
        }
        stage.blockEvents.push_back(event);
        if (event.kind == host::Event::Kind::NoteOn) {
            if (held.size() < held.capacity()) {
                HeldVoice voice;
                voice.sourceId = event.noteId;
                voice.port = event.port;
                voice.channel = event.channel;
                voice.key = event.key;
                held.push_back(voice);
            }
        } else if (event.kind == host::Event::Kind::NoteOff ||
                   event.kind == host::Event::Kind::NoteChoke) {
            std::erase_if(held,
                          [&](const HeldVoice& voice) { return voice.sourceId == event.noteId; });
        }
    };
    for (std::uint32_t i = 0; i < frames; ++i) {
        const double here = clock.phase(pos + i - shift);
        double before = clock.phase(pos + i - 1 - shift);
        // After a locate the window is inclusive at its start (not
        // nextafter(here, -inf): at the song's start that is a subnormal,
        // which the audio threads' DAZ reads as zero, so a note at sample 0
        // fell outside the window; ADR-0025). A chain running ahead (shift
        // < 0, a compensated take) starts it at the locate itself: its notes
        // between there and its look-ahead are due, and play at once, late.
        const bool inclusive = fresh;
        if (fresh) {
            before = shift < 0 ? std::min(here, clock.phase(pos + i)) : here;
            fresh = false;
        }
        const auto firstCycle = clock.cycle(before), lastCycle = clock.cycle(here);
        for (auto cycle = firstCycle; cycle <= lastCycle; ++cycle) {
            if (cycle != firstCycle) {
                // Compiled source ids are resolved to running ids by prepareNoteIds.
                while (!held.empty()) {
                    const auto voice = held.back();
                    held.pop_back();
                    host::Event off;
                    off.kind = host::Event::Kind::NoteOff;
                    off.time = i;
                    off.noteId = voice.sourceId;
                    off.port = voice.port;
                    off.channel = voice.channel;
                    off.key = voice.key;
                    if (stage.blockEvents.size() < stage.blockEvents.capacity())
                        stage.blockEvents.push_back(off);
                    else
                        ++stage.voiceDropped;
                }
            }
            const double offset = double(cycle) * (clock.looping() ? clock.cycleLength() : 0.);
            const double lower = before + double(shift) - offset;
            const double upper = here + double(shift) - offset;
            auto event = inclusive && cycle == firstCycle
                             ? std::lower_bound(events.begin(), events.end(), lower,
                                                [](const TimedEvent& e, double sample) {
                                                    return double(e.sample) < sample;
                                                })
                             : std::upper_bound(events.begin(), events.end(), lower,
                                                [](double sample, const TimedEvent& e) {
                                                    return sample < double(e.sample);
                                                });
            for (; event != events.end() && double(event->sample) <= upper; ++event) {
                const double original = double(event->sample - shift);
                if (clock.looping() &&
                    (original >= clock.loopEnd() || (cycle > 0 && original < clock.loopStart())))
                    continue;
                auto e = event->event;
                e.time = i;
                emit(e);
            }
        }
    }
}

// The unity path's notes for a take chain's instrument (`stage`) this
// block, input side at `shift`. A chain running ahead (shift < 0) reaches a
// loop's end that much early, at `wrap`: there it ends the timeline notes it
// holds and takes the loop start's notes, so they sound on time after the
// output wraps, as the playrate path's look-ahead does (rateEvents); the
// output's wrap then leaves them playing (locateTakes).
void unityTakeEvents(const Plan& p, bool live, TakeChain& tc, Stage& stage, std::int64_t shift,
                     std::int64_t pos, std::uint32_t n, const LoopRange* loop) SUPPLE_RT {
    auto& target = stage.blockEvents;
    const std::int64_t length = loop ? loop->end - loop->start : 0;
    const bool looping = loop && loop->active() && shift < 0 && -shift < length && pos < loop->end;
    const std::int64_t wrap =
        looping ? loop->end + shift : std::numeric_limits<std::int64_t>::max();
    auto& held = stage.pendingVoices;  // scratch (prepareNoteIds refills it)
    held.clear();
    if (looping)
        for (const auto& voice : stage.voices)
            if (!voice.live && voice.sourceId >= 0 && held.size() < held.capacity())
                held.push_back(voice);
    const auto deliver = [&](host::Event e) {
        if (target.size() == target.capacity()) {  // never allocate here
            ++stage.voiceDropped;
            return;
        }
        target.push_back(e);
        if (!looping) return;
        if (e.kind == host::Event::Kind::NoteOn) {
            if (held.size() < held.capacity()) {
                HeldVoice voice;
                voice.sourceId = e.noteId;
                voice.port = e.port;
                voice.channel = e.channel;
                voice.key = e.key;
                held.push_back(voice);
            }
        } else if (e.kind == host::Event::Kind::NoteOff || e.kind == host::Event::Kind::NoteChoke) {
            std::erase_if(held, [&](const HeldVoice& v) { return v.sourceId == e.noteId; });
        }
    };
    const std::int64_t stop = std::min<std::int64_t>(pos + n, wrap);
    while (tc.nextEvent < tc.events.size() && tc.events[tc.nextEvent].sample < stop) {
        const TimedEvent& te = tc.events[tc.nextEvent++];
        host::Event e = te.event;
        e.time = eventOffset(p, live, pos, n, shift, te.sample);
        deliver(e);
    }
    if (!looping || pos + n <= wrap) return;
    const auto at = static_cast<std::uint32_t>(std::max<std::int64_t>(0, wrap - pos));
    if (tc.aheadFrom == std::numeric_limits<std::int64_t>::min()) {
        // The look-ahead wraps: what it holds ends there.
        for (const auto& voice : held) {
            if (target.size() == target.capacity()) {
                ++stage.voiceDropped;
                continue;
            }
            host::Event off;
            off.kind = host::Event::Kind::NoteOff;
            off.time = at;
            off.noteId = voice.sourceId;
            off.port = voice.port;
            off.channel = voice.channel;
            off.key = voice.key;
            target.push_back(off);
        }
        tc.aheadFrom = loop->start + shift;
        tc.aheadLoop = {loop->start, loop->end};
    }
    // The loop start's notes, taken `length` later than their own time.
    const std::int64_t upto = pos + n - length;
    auto it = std::lower_bound(tc.events.begin(), tc.events.end(), tc.aheadFrom,
                               [](const TimedEvent& e, std::int64_t x) { return e.sample < x; });
    for (; it != tc.events.end() && it->sample < upto; ++it) {
        host::Event e = it->event;
        e.time = static_cast<std::uint32_t>(std::max<std::int64_t>(at, it->sample + length - pos));
        if (target.size() == target.capacity()) {
            ++stage.voiceDropped;
            continue;
        }
        target.push_back(e);
    }
    tc.aheadFrom = std::max(tc.aheadFrom, upto);
}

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

// Strip meters read the post-pan signal before encoding. A master meters
// the decoded output, including its own items.
struct StripMeter {
    double peakL = 0, peakR = 0, sumL = 0, sumR = 0;
    void add(double l, double r) SUPPLE_RT {
        peakL = std::max(peakL, std::fabs(l));
        peakR = std::max(peakR, std::fabs(r));
        sumL += l * l;
        sumR += r * r;
    }
    void publish(Node& node) const SUPPLE_RT {
        node.meterPeak[0] = static_cast<float>(peakL);
        node.meterPeak[1] = static_cast<float>(peakR);
        node.meterSumSq[0] = static_cast<float>(sumL);
        node.meterSumSq[1] = static_cast<float>(sumR);
    }
};

void stripFader(Node& node, std::int64_t pos, std::uint32_t n, std::uint32_t smooth,
                bool postItems) SUPPLE_RT {
    const bool volumeCurve = node.volumeCurve(), panCurve = node.panCurve();
    const bool automated = volumeCurve || node.vcas.automated() || panCurve ||
                           node.extraPanCurve() || !node.mixMods.empty();
    const auto update = [&](std::uint32_t i) {
        const auto at = pos + i;
        double db = volumeCurve ? node.autoVolume.at(at) : node.volumeDb;
        // Modulation adds after automation; the sum stays in range (M-i).
        if (node.modVolume >= 0 && db > model::kSilenceDb)
            db = std::clamp(db + node.modOffset(node.modVolume, i), model::kSilenceDb, kMixMaxDb);
        PanSettings panSettings = node.panSettings;
        panSettings.pan = panCurve ? node.autoPan.at(at) : node.pan;
        if (node.modPan >= 0)
            panSettings.pan =
                std::clamp(panSettings.pan + node.modOffset(node.modPan, i), -100., 100.);
        if (node.autoWidth.active() && !node.holdWidth) panSettings.width = node.autoWidth.at(at);
        if (node.modWidth >= 0)
            panSettings.width =
                std::clamp(panSettings.width + node.modOffset(node.modWidth, i), -100., 100.);
        if (node.autoPanLeft.active() && !node.holdPanLeft)
            panSettings.left = node.autoPanLeft.at(at);
        if (node.autoPanRight.active() && !node.holdPanRight)
            panSettings.right = node.autoPanRight.at(at);
        if (node.autoPanBoost.active() && !node.holdPanBoost)
            panSettings.law.boost = node.autoPanBoost.at(at) >= .5;
        const PanMatrix& panTarget = node.panCache.at(panSettings);
        bool ownMuted = node.autoMute.active() ? node.autoMute.at(at) >= .5 : node.mute;
        node.vcas.evaluate(at, db, ownMuted);
        if (!node.vcas.empty()) db = std::min(db, model::kFaderCeilingDb);
        const bool muted = node.soloSilenced || ownMuted;
        const double g = volumeCurve || node.modVolume >= 0 || !node.vcas.empty()
                             ? stripGain(node.master, db)
                             : node.staticGain;
        node.fader.set(g, panTarget, muted, automated, smooth);
        if (node.postKeyed) node.keyFader.set(g, panTarget, ownMuted, automated, smooth);
    };

    StripMeter meter;
    const bool metered = node.meterSlot != 0xffff;
    const auto render = [&](std::uint32_t first, std::uint32_t end,
                            const FaderControl::Level& level) {
        for (auto i = first; i < end; ++i) {
            if (!node.vcas.empty()) node.auxPostGain[i] = static_cast<float>(level.gain);
            const float l = node.sum.l[i], r = node.sum.r[i];
            if (node.master) {
                // A balance (pan mode, 0 dB law): one gain per side. Items on
                // the master are already mixed, so only the mute ramps them.
                const auto balance = [&](Stereo& out, const FaderControl::Level& f) {
                    out.l[i] = l * static_cast<float>(f.gain * f.pan.ll);
                    out.r[i] = r * static_cast<float>(f.gain * f.pan.rr);
                    if (postItems) {
                        if (&out == &node.post) {
                            node.mix.l[i] = out.l[i];
                            node.mix.r[i] = out.r[i];
                        }
                        out.l[i] += node.items.l[i] * static_cast<float>(f.gate);
                        out.r[i] += node.items.r[i] * static_cast<float>(f.gate);
                    }
                };
                balance(node.post, level);
                if (node.postKeyed) balance(node.postKey, node.keyFader.next());
                if (metered) meter.add(double(node.post.l[i]), double(node.post.r[i]));
            } else {
                double pl, pr;
                applyPan(level.pan, l, r, pl, pr);
                node.post.l[i] = static_cast<float>(pl);
                node.post.r[i] = static_cast<float>(pr);
                if (metered) meter.add(pl * level.gain, pr * level.gain);
                if (node.postKeyed) {
                    const auto key = node.keyFader.next();
                    applyPan(key.pan, l, r, pl, pr);
                    node.keyEncoder.sample(static_cast<float>(pl), static_cast<float>(pr),
                                           node.postKey.l[i], node.postKey.r[i], key.gain);
                }
            }
        }
        if (!node.master)
            node.encoder.process(node.post.l.data() + first, node.post.r.data() + first,
                                 end - first, level.gain);
    };
    // A mute curve changes the gate without disabling smoothing of the gain.
    node.fader.run(n, automated || node.autoMute.active() || !node.vcas.empty(), update, render);
    if (metered) meter.publish(node);
}

void sendFader(Node& node, Edge& e, std::int64_t pos, std::uint32_t n,
               std::uint32_t smooth) SUPPLE_RT {
    const Stereo& input = e.tap == model::Tap::PreFx ? node.preFx : node.preFader;
    const bool post = e.tap == model::Tap::PostFader;
    const bool volumeCurve = e.volumeCurve(), panCurve = e.panCurve();
    const bool stripVolumeCurve = e.stripVolumeCurve(), stripPanCurve = e.stripPanCurve();
    const bool automated = volumeCurve || panCurve || e.modVolume >= 0 ||
                           (post && (stripVolumeCurve || e.vcas.automated())) ||
                           (e.followPan && stripPanCurve) || e.extraPanCurve();
    const auto update = [&](std::uint32_t i) {
        const auto at = pos + i;
        double sourceDb = stripVolumeCurve ? e.stripVolume.at(at) : node.volumeDb;
        bool sourceMute = e.stripMute.active() ? e.stripMute.at(at) >= .5 : node.mute;
        if (post) {
            e.vcas.evaluate(at, sourceDb, sourceMute);
            // A post-fader send starts from the member's applied level;
            // attenuation cannot recover gain beyond the member's ceiling.
            if (!e.vcas.empty()) sourceDb = std::min(sourceDb, model::kFaderCeilingDb);
        }
        double routeDb = volumeCurve ? e.autoVolume.at(at) : e.volumeDb;
        if (e.modVolume >= 0 && routeDb > model::kSilenceDb)
            routeDb =
                std::clamp(routeDb + node.modOffset(e.modVolume, i), model::kSilenceDb, kMixMaxDb);
        const double sourcePan = stripPanCurve ? e.stripPan.at(at) : node.pan;
        const double pan = panCurve ? e.autoPan.at(at) : e.followPan ? sourcePan : e.pan;
        const bool muted = node.soloSilenced || (post && sourceMute) ||
                           (e.autoMute.active() ? e.autoMute.at(at) >= .5 : e.muted);
        // -inf plus a send boost remains -inf.
        const double db = (routeDb <= model::kSilenceDb || (post && sourceDb <= model::kSilenceDb))
                              ? model::kSilenceDb
                              : routeDb + (post ? sourceDb : 0);
        const double g =
            volumeCurve || e.modVolume >= 0 || (post && (stripVolumeCurve || !e.vcas.empty()))
                ? db <= model::kSilenceDb ? 0.0 : console9::faderGain(db)
                : e.staticGain;
        // A following send takes the strip's mode, positions and law (ADR-0066).
        const PanMatrix& panTarget = e.panCache.at(e.panSettings(pan, at));
        e.fader.set(g, panTarget, muted, automated, smooth);
    };
    const auto render = [&](std::uint32_t first, std::uint32_t end,
                            const FaderControl::Level& level) {
        // A rack input is a linear tap with route controls and no console.
        const double scale = e.rackIn >= 0 ? std::clamp(level.gain, 0., 4.) : 1.;
        for (auto i = first; i < end; ++i) {
            float l = input.l[i], r = input.r[i];
            if (e.mono) l = r = .5f * (l + r);
            if (e.invert) {
                l = -l;
                r = -r;
            }
            double pl, pr;
            applyPan(level.pan, l, r, pl, pr);
            e.encoded.l[i] = static_cast<float>(pl * scale);
            e.encoded.r[i] = static_cast<float>(pr * scale);
        }
        if (e.rackIn < 0)
            e.encoder.process(e.encoded.l.data() + first, e.encoded.r.data() + first, end - first,
                              level.gain);
    };
    e.fader.run(
        n, automated || e.autoMute.active() || (post && (e.stripMute.active() || !e.vcas.empty())),
        update, render);
    // The channel map moves the encoded channels, after the pan.
    if (e.mapped)
        for (std::uint32_t i = 0; i < n; ++i) e.applyMap(e.encoded.l[i], e.encoded.r[i]);
}
}  // namespace

void rackTimelineEvents(Plan& p, Node& node, NotesFeed& feed, std::int64_t pos,
                        std::uint32_t frames) SUPPLE_RT {
    auto& stage = feed.midiStage;
    stage.blockEvents.clear();
    // While a launch holds its source track, the clip's notes (S3).
    if (feed.follows && feed.launch.kind != LaunchState::Kind::Arrangement)
        feedRateMidi(p, node, feed, pos, frames);
    else
        rateEvents(p, node.live, feed.events, stage, pos, frames, node.timelineShift,
                   feed.rateFresh);
    for (const auto& event : stage.blockEvents) {
        if (event.kind == host::Event::Kind::NoteOn &&
            stage.voices.size() < stage.voices.capacity()) {
            HeldVoice voice;
            voice.sourceId = event.noteId;
            voice.channel = event.channel;
            voice.key = event.key;
            stage.voices.push_back(voice);
        } else if (event.kind == host::Event::Kind::NoteOff ||
                   event.kind == host::Event::Kind::NoteChoke) {
            std::erase_if(stage.voices, [&](const auto& v) { return v.sourceId == event.noteId; });
        }
    }
}

// A node's mixer targets (ADR-0096, M-i): at each grid point of the
// absolute 32-frame grid the interval's end becomes the route values read
// there (delivered one interval early), and each frame's offset is linear
// between the interval's start and end. A rack the other executor still owns
// holds: the end stays.
void fillMixMods(Plan& p, Node& node, std::int64_t pos, std::uint32_t n,
                 std::int64_t origin) SUPPLE_RT {
    if (node.mixMods.empty()) return;
    const auto phase = static_cast<std::uint32_t>(
        ((pos % kAutomationStep + origin % kAutomationStep) % kAutomationStep + kAutomationStep) %
        kAutomationStep);
    for (Node::MixMod& mm : node.mixMods)
        for (std::uint32_t i = 0; i < n; ++i) {
            const std::uint32_t k = (phase + i) % kAutomationStep;
            if (k == 0) {
                bool held = false;
                double sum = 0.0;
                for (const std::uint32_t mi : mm.routes) {
                    const ModEdge& me = p.modEdges[mi];
                    held = held || p.nodes[me.from].rack->modStale;
                    if (me.enabled) sum += me.values[i] * me.depth;
                }
                mm.prev = mm.next;
                if (!held) mm.next = sum;
            }
            mm.offsets[i] = mm.prev + (mm.next - mm.prev) * double(k) / double(kAutomationStep);
        }
    for (const Node::MixMod& mm : node.mixMods)
        if (mm.telemetry >= 0 && n > 0)
            p.modOffsets[static_cast<std::size_t>(mm.telemetry)].store(mm.offsets[n - 1],
                                                                       std::memory_order_relaxed);
}

// One block of every node, in order. Returns false on a plugin error.
bool processNode(Plan& p, std::size_t index, std::int64_t pos, std::uint32_t n,
                 const host::Transport& transport, const void* self,
                 const LoopRange* loop) SUPPLE_RT {
    // ADR-0025: FTZ/DAZ for the whole node, on whichever thread runs it; the
    // thread's own MXCSR is back when the node returns.
    dsp::DenormalGuard denormals;
    Node& node = p.nodes[index];
    // 0. Modulation routes in: this block's source values, delayed, every
    // block (a key edge's delay keeps time the same way); then the mixer
    // targets' offsets. A rack is a target too: its sends' levels.
    for (std::size_t mi : node.modIn) {
        ModEdge& me = p.modEdges[mi];
        if (me.values.empty()) continue;  // inert
        const RackNode& rack = *p.nodes[me.from].rack;
        const auto& source = rack.modValues[static_cast<std::size_t>(
            me.modOut * rack::host::kModOutInputs + me.input)];
        me.delay.process(source.data(), me.values.data(), n);
    }
    fillMixMods(p, node, pos, n, time::samplesAt(p.startSeconds, p.rate));
    if (node.rack) return processRack(p, node, pos, n, transport, self);
    forEachStage(node, [](Stage& st) {
        st.outEvents.clear();
        st.sourceIds.clear();
        st.releases = 0;
        st.processed = false;
    });
    // 1. Sum the inputs (fixed order), each through its compensation delay.
    node.sum.clear(n);
    for (std::size_t ei : node.in)
        if (p.edges[ei].stage < 0 && !p.edges[ei].auxOnly && !p.edges[ei].rackSend)
            addEdge(p, p.edges[ei], node.sum, pos, n);
    // Monitored device input enters with the inputs (spec §1.1); auto
    // monitoring plays the timeline instead while playing without recording.
    // Device state belongs to the callback; renderer-only nodes have no
    // monitored inputs and must not read it concurrently with liveRender().
    const bool hearInput = (!node.monitorInputs.empty() || node.midiIn.has_value()) &&
                           (!node.tapeAuto || !transport.playing || p.deviceRecording);
    const auto deviceChannel = [&](const std::vector<int>& inputs, std::size_t k) -> const float* {
        const int c = inputs[std::min(k, inputs.size() - 1)];
        return c >= 0 && static_cast<std::uint32_t>(c) < p.deviceInChannels ? p.deviceIn[c]
                                                                            : nullptr;
    };
    // Input FX: the armed record input through the input chain, every block
    // (recorded whether or not it is heard; ADR-0014).
    const bool rackFx = node.recordRack && !node.inputChain.empty();
    const bool inputFx = rackFx || (!node.recordInputs.empty() && p.deviceIn);
    if (inputFx) {
        if (rackFx)
            node.inputBuf.copyFrom(node.sum, n);
        else
            for (int c = 0; c < 2; ++c) {
                const float* x = deviceChannel(node.recordInputs, static_cast<std::size_t>(c));
                float* y = c == 0 ? node.inputBuf.l.data() : node.inputBuf.r.data();
                if (x)
                    std::copy_n(x, n, y);
                else
                    std::fill_n(y, n, 0.0f);
            }
        for (Stage& st : node.inputChain) {
            st.blockEvents.clear();
            automateStage(st, pos, n, time::samplesAt(p.startSeconds, p.rate), &p, nullptr,
                          &node.midiSortScratch);
            modulateStage(p, st, pos, n, time::samplesAt(p.startSeconds, p.rate), self,
                          &node.midiSortScratch);
            enterGroup(node.inputChain, st, node.inputBuf, n);
            if (runStage(p, st, node.inputBuf, n, transport, pos, self) == StageRun::Failed)
                return false;
            leaveGroup(node.inputChain, st, node.inputBuf, n);
        }
        if (rackFx) node.sum.copyFrom(node.inputBuf, n);
    } else {
        skipModulation(node.inputChain);
    }
    if (hearInput && !node.monitorInputs.empty() && p.deviceIn) {
        const float* l = inputFx ? node.inputBuf.l.data() : deviceChannel(node.monitorInputs, 0);
        const float* r = inputFx ? node.inputBuf.r.data() : deviceChannel(node.monitorInputs, 1);
        if (l)
            for (std::uint32_t i = 0; i < n; ++i) node.sum.l[i] += l[i];
        if (r)
            for (std::uint32_t i = 0; i < n; ++i) node.sum.r[i] += r[i];
    }
    if (node.decodeInput) node.decoder.process(node.sum.l.data(), node.sum.r.data(), n);
    // Rack sends (ADR-0075): never encoded, so added after the decode, each
    // through its compensation delay.
    for (std::size_t ei : node.in)
        if (p.edges[ei].rackSend) addEdge(p, p.edges[ei], node.sum, pos, n);
    // Auxiliary links (ADR-0020), linear, after the decode.
    for (auto& a : node.aux) std::fill_n(a.begin(), n, 0.0f);
    for (std::size_t ei : node.in) {
        Edge& e = p.edges[ei];
        if (e.stage >= 0 || e.auxLinks.empty() || (p.split && e.frontier)) continue;
        Node& src = p.nodes[e.from];
        const bool post = e.tap == model::Tap::PostFader;
        const double routeGain = e.muted ? 0.0 : dbToGain(e.volumeDb);
        for (Edge::AuxLink& link : e.auxLinks) {
            const float* from = nullptr;
            double g = routeGain * (e.invert ? -1.0 : 1.0);
            if (link.from >= 2) {
                from = src.aux[static_cast<std::size_t>(link.from - 2)].data();
            } else {
                const Stereo& tap = e.tap == model::Tap::PreFx ? src.preFx : src.preFader;
                from = link.from == 0 ? tap.l.data() : tap.r.data();
                if (post && src.vcas.empty())
                    g *= src.mute || src.soloSilenced ? 0.0 : dbToGain(src.volumeDb);
            }
            std::copy_n(from, n, e.auxTmp.begin());
            if (post && link.from < 2 && !src.vcas.empty())
                for (std::uint32_t i = 0; i < n; ++i) e.auxTmp[i] *= src.auxPostGain[i];
            link.delay.process(e.auxTmp.data(), n);
            float* to = node.channel(link.to);
            const auto gain = static_cast<float>(g);
            for (std::uint32_t i = 0; i < n; ++i) to[i] += e.auxTmp[i] * gain;
        }
    }
    node.preFx.copyFrom(node.sum, n);
    // Audio items play after the pre-FX tap, before the chain (not when
    // stopped); a master's into its own buffer, joined after its plain stage
    // (ADR-0057).
    const bool postItems = node.postItems && node.hasItems();
    if (postItems) node.items.clear(n);
    Stereo& itemsInto = postItems ? node.items : node.sum;
    // The clip launcher (ADR-0097): its audio, and how much of the
    // arrangement plays (null: all of it).
    if (transport.playing)
        launchAudio(p, node, itemsInto, pos, n);
    else
        node.arrangementGain = nullptr;
    if (const float* g = node.arrangementGain) {
        node.launchBuf.clear(n);
        bool any = false;
        for (std::uint32_t i = 0; i < n && !any; ++i) any = g[i] != 0.0f;
        // Silent while a launched clip holds the track, a stretch
        // converter still runs every quantum, its output unused: skipped
        // quanta would leave its history behind the song, and it refuses to
        // jump when the arrangement returns (S3 step D). Those playRateClip
        // runs: the clip's own, and the previous plan's while it is read,
        // until the switch and through its crossfade (after a switch to
        // tape, round 142 H1).
        const auto converts = [&](const Clip& c) {
            const RateClipState* s = p.rateEnabled ? c.rateState.get() : nullptr;
            return s &&
                   (s->preserve || (s->previous && s->previous->preserve &&
                                    pos - c.deviceShift < p.rateSwitchDevice + p.smoothFrames));
        };
        for (Clip& c : node.clips)
            if ((any || converts(c)) && transport.playing && c.takeChain < 0)
                playClip(p, c, node.launchBuf, pos, n, 0, node.live);
        if (any)
            for (std::uint32_t i = 0; i < n; ++i) {
                itemsInto.l[i] += node.launchBuf.l[i] * g[i];
                itemsInto.r[i] += node.launchBuf.r[i] * g[i];
            }
    } else {
        for (Clip& c : node.clips)
            if (transport.playing && c.takeChain < 0)
                playClip(p, c, itemsInto, pos, n, 0, node.live);
    }
    // Takes with chains or envelopes: through their chains, into the sum.
    for (TakeChain& tc : node.takeChains)
        if (!processTake(p, node, tc, pos, n, transport, self, loop)) return false;
    // A recording master's items are silent in the punch range (ADR-0057).
    if (postItems && node.silentTo > node.silentFrom)
        for (std::uint32_t i = 0; i < n; ++i) {
            const double at =
                mappedAt(p, node.live, pos + i, node.itemShift) - double(node.itemShift);
            if (at >= double(node.silentFrom) && at < double(node.silentTo))
                node.items.l[i] = node.items.r[i] = 0.0f;
        }
    // 2. Route this block's events to the note target. Notes still held at
    // a loop wrap end first, at the start of the block after it.
    for (Stage& st : node.chain) st.blockEvents.clear();
    // The MIDI bus (ADR-0068): which note-output plug-ins run, and the
    // releases of what no longer reaches a stage.
    const bool preFxTarget = beginMidiBus(node, self);
    const bool endDevice = node.releaseLive;
    node.releaseLive = false;
    if (node.releaseHeld) {
        node.midiReleaseTimeline = true;
        node.releaseHeld = false;
        if (node.noteTarget >= 0) {
            const bool routeChanged = std::all_of(node.liveHeld.begin(), node.liveHeld.end(),
                                                  [](auto count) { return count == 0; });
            releaseVoices(node.chain[static_cast<std::size_t>(node.noteTarget)], routeChanged,
                          false, 0, endDevice);
        }
        node.held.fill(0);
    } else if (node.noteTarget >= 0) {
        releaseVoices(node.chain[static_cast<std::size_t>(node.noteTarget)], true, true,
                      static_cast<std::int64_t>(mappedAt(p, node.live, pos, node.timelineShift)),
                      endDevice);
    }
    beginTrackMidi(node, transport.playing, hearInput && !endDevice);
    // While a clip holds the track, its timeline notes pass unplayed.
    const bool arrangementMidi = node.launch.now.kind == LaunchState::Kind::Arrangement;
    if (p.rateEnabled && transport.playing) {
        if (arrangementMidi)
            rateEvents(p, node.live, node.events, node.midiStage, pos, n, node.timelineShift,
                       node.rateEventFresh);
        else
            rateLaunchMidi(p, node, pos, n);  // the clip's, by the rate timeline (S3)
    }
    while (!p.rateEnabled && transport.playing && node.nextEvent < node.events.size() &&
           double(node.events[node.nextEvent].sample) <
               mappedAt(p, node.live, pos + n, node.timelineShift)) {
        const TimedEvent& te = node.events[node.nextEvent++];
        if (!arrangementMidi) continue;
        host::Event e = te.event;
        e.time = eventOffset(p, node.live, pos, n, node.timelineShift, te.sample);
        auto& target = node.midiStage.blockEvents;
        if (target.size() < target.capacity()) target.push_back(e);  // never allocate here
    }
    if (transport.playing && !p.rateEnabled) launchMidi(p, node, pos, n);
    // Live MIDI from the device (ADR-0016), playing or not, after timeline MIDI
    // at the same frame; not counted as held (a loop wrap does not cut what
    // the performer holds).
    if (hearInput && node.midiIn && !p.deviceMidi.empty()) {
        auto& target = node.midiStage.blockEvents;
        const std::size_t before = target.size();
        for (const MidiInputEvent& ev : p.deviceMidi) {
            if (ev.frame < p.deviceMidiOffset) continue;
            if (ev.frame >= p.deviceMidiOffset + n || target.size() >= target.capacity()) break;
            std::uint8_t m[3];
            if (!routeMidi(ev, node.midiIn->ports, node.midiIn->fromChannel, node.midiIn->toChannel,
                           m))
                continue;
            const std::uint8_t msgSize = channelMidiSize(m[0]);
            if (msgSize == 0 || m[1] >= 0x80 || (msgSize > 2 && m[2] >= 0x80)) continue;
            host::Event e;
            e.time = ev.frame - p.deviceMidiOffset;
            e.channel = static_cast<std::int16_t>(m[0] & 0x0f);
            const int kind = m[0] & 0xf0;
            if (kind == 0x90 && m[2] > 0) {
                e.kind = host::Event::Kind::NoteOn;
                e.key = static_cast<std::int16_t>(m[1]);
                e.velocity = m[2] / 127.0;
            } else if (kind == 0x80 || kind == 0x90) {
                e.kind = host::Event::Kind::NoteOff;
                e.key = static_cast<std::int16_t>(m[1]);
                e.velocity = m[2] / 127.0;
            } else {
                e.kind = host::Event::Kind::Midi;
                e.midi[0] = m[0];
                e.midi[1] = m[1];
                e.midi[2] = msgSize > 2 ? m[2] : 0;
            }
            target.push_back(e);
        }
        if (target.size() > before) sortEventsByTime(target, &node.midiSortScratch);
    }
    addRackMidi(p, node, pos, n, transport.playing);
    finishTrackMidi(node);
    fillMidiBus(node);
    if (node.noteTarget >= 0 && preFxTarget) {
        // The pre-FX stream plays the note target under its own ids: item
        // notes' compiled ids, keys by tuple, routed notes past kRoutedNoteBase.
        auto& target = node.chain[static_cast<std::size_t>(node.noteTarget)];
        if (!stageQuarantined(target))
            for (std::size_t i = 0; i < node.midiPreFx.size(); ++i) {
                const auto id = node.midiInstrument[i];
                if (id == -2 || id == kNotTargetNote) continue;  // a take's own
                auto event = node.midiPreFx[i];
                event.noteId = id;
                if (target.blockEvents.size() < target.blockEvents.capacity())
                    target.blockEvents.push_back(event);
                else
                    ++target.voiceDropped;
            }
    }
    // 2b. Plugin parameter automation (automateStage), then modulation.
    for (Stage& st : node.chain) {
        automateStage(st, pos, n, time::samplesAt(p.startSeconds, p.rate), &p, nullptr,
                      &node.midiSortScratch);
        modulateStage(p, st, pos, n, time::samplesAt(p.startSeconds, p.rate), self,
                      &node.midiSortScratch);
    }
    // 3. The FX chain, in place on `sum`; the MIDI bus through it.
    for (Stage& st : node.chain) {
        feedMidiBus(node, st, static_cast<std::size_t>(&st - node.chain.data()));
        // Its key first, every block (the key edges' delay lines and
        // automation keep time even while the stage is bypassed).
        if (st.keyed) {
            const int stageIndex = static_cast<int>(&st - node.chain.data());
            st.key.clear(n);
            for (std::size_t ei : node.in)
                if (p.edges[ei].stage == stageIndex) addEdge(p, p.edges[ei], st.key, pos, n);
            // Key pins: track channels into the detector (a key on 3/4).
            if (!st.keyPins.empty()) {
                const float* kl = node.channel(st.keyPins[0]);
                const float* kr = node.channel(st.keyPins[st.keyPins.size() > 1 ? 1 : 0]);
                for (std::uint32_t i = 0; i < n; ++i) {
                    st.key.l[i] += kl[i];
                    st.key.r[i] += kr[i];
                }
            }
            if (st.keyChannels == 1)
                for (std::uint32_t i = 0; i < n; ++i)
                    st.key.l[i] = 0.5f * (st.key.l[i] + st.key.r[i]);
        }
        if (st.chanDelay.empty()) {
            enterGroup(node.chain, st, node.sum, n);
            if (runStage(p, st, node.sum, n, transport, pos, self) == StageRun::Failed)
                return false;
            leaveGroup(node.chain, st, node.sum, n);
        } else if (!runPinned(p, node, st, n, transport, pos, self)) {
            return false;
        }
        stageMidiBus(node, st);
    }
    finishMidiBus(node);
    for (std::size_t k = 0; k < node.chain.size(); ++k) {
        Stage& st = node.chain[k];
        if (static_cast<int>(k) == node.noteTarget)
            trackVoices(st, &node.held, &node.liveHeld);
        else if (st.instance && st.instance->acceptsNotes())
            trackVoices(st, nullptr);  // the bus's other listeners (ADR-0068)
    }
    // 3b. Polarity and mono (ADR-0022), on the main pair after the chain:
    // before the fader and the console encode, as the pre-fader taps hear it.
    if (node.frozenAudio) {
        const auto origin = time::samplesAt(p.startSeconds, p.rate);
        for (std::uint32_t i = 0; i < n; ++i) {
            const auto frame = origin + pos + i - node.timelineShift - node.latChain;
            for (std::size_t c = 0; c < node.frozenAudio->channels.size(); ++c)
                node.channel(static_cast<int>(c))[i] =
                    transport.playing && frame >= 0 &&
                            std::uint64_t(frame) < node.frozenAudio->frames()
                        ? node.frozenAudio->channels[c][static_cast<std::size_t>(frame)]
                        : 0.f;
        }
        if (transport.playing) retiringIntoPrint(p, node, pos, n);  // after a freeze (ADR-0097)
    } else {
        node.utility.set(node.phaseInvert, node.mono, p.smoothFrames);
        if (!node.utility.transparent())
            node.utility.process(node.sum.l.data(), node.sum.r.data(), n);
    }
    node.preFader.copyFrom(node.sum, n);
    stripFader(node, pos, n, p.smoothFrames, postItems);
    // Independent encoders run at the source, before PDC and frontier publication.
    for (std::size_t ei : node.out) sendFader(node, p.edges[ei], pos, n, p.smoothFrames);
    if (p.rateEnabled)
        for (const auto& clip : node.clips)
            if (clip.rateState->failed ||
                (clip.rateState->previous && clip.rateState->previous->failed))
                return false;
    return true;
}

bool processBlock(Plan& p, std::int64_t pos, std::uint32_t n, bool playing,
                  const LoopRange* loop) SUPPLE_RT {
    prepareRateWindow(p, pos, n, NodeClass::All, loop);
    syncMix(p, NodeClass::All);
    host::Transport transport = transportAt(p, pos, loop);
    transport.playing = playing;
    for (std::size_t i = 0; i < p.nodes.size(); ++i)
        if (!processNode(p, i, pos, n, transport, nullptr, loop)) return false;
    return true;
}

namespace {
struct BlockRun {
    Plan* plan;
    std::int64_t pos;
    std::uint32_t frames;
    const host::Transport* transport;
    const std::vector<std::size_t>* nodes = nullptr;  // task -> node; null: identity
    const void* self = nullptr;
    const LoopRange* loop = nullptr;
    std::atomic<bool> ok{true};
};
void runNode(void* ctx, std::uint32_t task) SUPPLE_RT {
    auto* b = static_cast<BlockRun*>(ctx);
    const std::size_t index = b->nodes ? (*b->nodes)[task] : task;
    if (!processNode(*b->plan, index, b->pos, b->frames, *b->transport, b->self, b->loop))
        b->ok.store(false, std::memory_order_relaxed);
}
}  // namespace

bool processCallbackBlock(LiveWorkers* workers, Plan& p, std::int64_t pos, std::uint32_t n,
                          bool playing, bool split, const void* self,
                          const LoopRange* loop) SUPPLE_RT {
    prepareRateWindow(p, pos, n, split ? NodeClass::Live : NodeClass::All, loop);
    syncMix(p, split ? NodeClass::Live : NodeClass::All);
    host::Transport transport = transportAt(p, pos, loop, split);
    transport.playing = playing;
    BlockRun run{&p, pos, n, &transport, split ? &p.liveNodes : nullptr, self, loop};
    TaskGraph& graph = split ? *p.liveGraph : *p.graph;
    if (workers)
        workers->run(graph, &runNode, &run);
    else
        for (std::uint32_t i = 0; i < graph.size(); ++i) runNode(&run, i);
    return run.ok.load(std::memory_order_relaxed);
}

bool processRendererBlock(Workers* workers, Plan& p, std::int64_t pos, std::uint32_t n,
                          const void* self, const LoopRange* loop, bool playing) {
    prepareRateWindow(p, pos, n, NodeClass::Rendered, loop);
    syncMix(p, NodeClass::Rendered);
    host::Transport transport = transportAt(p, pos, loop);
    transport.playing = playing;
    if (!workers || workers->helpers() == 0) {
        bool ok = true;
        for (std::size_t i : p.rendererNodes)
            ok = processNode(p, i, pos, n, transport, self, loop) && ok;
        return ok;
    }
    BlockRun run{&p, pos, n, &transport, &p.rendererNodes, self, loop};
    workers->run(*p.rendererGraph, &runNode, &run);
    return run.ok.load(std::memory_order_relaxed);
}

bool processBlockOn(Workers& workers, Plan& p, std::int64_t pos, std::uint32_t n,
                    const LoopRange* loop) {
    prepareRateWindow(p, pos, n, NodeClass::All, loop);
    syncMix(p, NodeClass::All);
    const host::Transport transport = transportAt(p, pos, loop);
    BlockRun run{&p, pos, n, &transport, nullptr, nullptr, loop};
    workers.run(*p.graph, &runNode, &run);
    return run.ok.load(std::memory_order_relaxed);
}

}  // namespace supple::engine::detail
